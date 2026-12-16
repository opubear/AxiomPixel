#include "../Support/TestAccess.h"
#include "../Support/SimulatedWorld.h"
#include "PixelSmokeApplication.h"
#include "Engine.h"
#include "HAL/Platform/PlatformInterface.h"
#include "HAL/Shader/ShaderLibrary.h"
#include "HAL/Vulkan/VulkanRasterResources.h"
#include "InputManager.h"
#include "Runtime/Gameplay/Application/PixelGame.h"
#include "Runtime/Gameplay/Application/PixelRuntime.h"
#include "Runtime/Gameplay/FormulaBridge/ProcessExample.h"
#include "Dev/Debug/Garden/GardenAidProgram.h"
#include "Dev/Debug/LLM/FakeModel.h"
#include "Asset/Loaders/AssetLoader.h"
#include "Runtime/Render/Assets/ArtAssets.h"
#include "Runtime/Render/BackgroundView.h"
#include "Runtime/Render/CalendarLighting.h"
#include "Runtime/Render/Lighting/LightingCache.h"
#include "Runtime/Render/PixelRender.h"
#include "SystemEnum.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <fstream>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>

namespace pixel::testing {
struct SceneRenderAccess {
    static void MeasureScene(PixelRender &policy) { policy.MeasureScene = true; }
    static std::array<double, 2> Times(PixelRender &policy) {
        const auto result = policy.RHI.ReadTimestamp(policy.SceneTime);
        return {policy.SceneCpuUs, result.Status == RHITimestampStatus::Ready ? result.Nanoseconds / 1000.0 : -1.0};
    }
    static const RHITexture &Lightmap(const PixelRender &policy, uint32_t slot) {
        return *policy.Resources.Frames.at(slot).Lights->Texture;
    }
};
} // namespace pixel::testing

namespace {
using World = pixel::testing::SimulatedWorld;
void Require(bool value, const char *message) {
    if (!value)
        throw std::runtime_error(message);
}

class ScopedEnvironmentVariable {
  public:
    ScopedEnvironmentVariable(const char *name, const char *value) : Name(name) {
        if (const auto *previous = std::getenv(name)) Previous = previous;
        if (!Assign(value)) throw std::runtime_error("could not set fixture environment: " + Name);
    }
    ~ScopedEnvironmentVariable() {
        if (!Assign(Previous ? Previous->c_str() : nullptr)) std::terminate();
    }
    ScopedEnvironmentVariable(const ScopedEnvironmentVariable &) = delete;
    ScopedEnvironmentVariable &operator=(const ScopedEnvironmentVariable &) = delete;

  private:
    bool Assign(const char *value) const {
#if defined(_WIN32)
        return _putenv_s(Name.c_str(), value ? value : "") == 0;
#else
        return (value ? setenv(Name.c_str(), value, 1) : unsetenv(Name.c_str())) == 0;
#endif
    }
    std::string Name;
    std::optional<std::string> Previous;
};

GridTextureCatalog Textures() {
    GridTextureCatalog catalog{2, 2, 4, {}};
    constexpr std::array<uint8_t, 64> pixels{
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255,
        255, 255, 0, 255, 0, 255, 255, 255, 255, 0, 255, 255, 0, 0, 0, 255,
        128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128};
    catalog.Pixels.resize(pixels.size());
    std::memcpy(catalog.Pixels.data(), pixels.data(), pixels.size());
    return catalog;
}
std::vector<uint8_t> ReadColor(const RHITexture &texture) {
    const auto &image = dynamic_cast<const VulkanImageResource &>(texture);
    Require(image.State == RHITextureState::FragmentSampledRead, "readback source not in sampled state");
    const size_t size = size_t(image.Desc.Width) * image.Desc.Height * 4;
    auto buffer = std::make_shared<vkGPUBuffer>();
    vkBufferCreator::CreateBuffer(*buffer, size, vk::BufferUsageFlagBits::eTransferDst,
                                  vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    VulkanCommandBuffer::RecordSingleTimeCommand([&](VulkanCommandBuffer &command) {
        vk::ImageMemoryBarrier barrier{};
        barrier.image = *image.Image;
        barrier.subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.oldLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        barrier.newLayout = vk::ImageLayout::eTransferSrcOptimal;
        barrier.srcAccessMask = vk::AccessFlagBits::eShaderRead;
        barrier.dstAccessMask = vk::AccessFlagBits::eTransferRead;
        command.commandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eFragmentShader, vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, barrier);
        vk::BufferImageCopy copy{};
        copy.imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        copy.imageExtent = vk::Extent3D{image.Desc.Width, image.Desc.Height, 1};
        command.commandBuffer.copyImageToBuffer(*image.Image, vk::ImageLayout::eTransferSrcOptimal, buffer->Buffer, copy);
        std::swap(barrier.oldLayout, barrier.newLayout);
        std::swap(barrier.srcAccessMask, barrier.dstAccessMask);
        command.commandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eFragmentShader, {}, {}, {}, barrier);
        vk::MemoryBarrier host{vk::AccessFlagBits::eTransferWrite, vk::AccessFlagBits::eHostRead};
        command.commandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eHost, {}, host, {}, {});
    },
                                                 buffer);
    std::vector<uint8_t> bytes(size);
    std::memcpy(bytes.data(), buffer->Map(size), size);
    buffer->Unmap();
    return bytes;
}
float Linear(uint8_t value) {
    const float v = float(value) / 255;
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}
void VerifyColor(WorldGridFrameView frame, const RHITexture &texture, const GridTextureCatalog &catalog = Textures()) {
    const auto actual = ReadColor(texture);
    const auto extent = texture.Desc;
    // Dense deterministic samples include every texel phase and viewport edges.
    for (uint32_t y = 0; y < extent.Height; ++y) {
        for (uint32_t x = 0; x < extent.Width; ++x) {
            const bool nearCharacter = frame.Character && x + 2 >= frame.Character->Bounds[0] && x <= frame.Character->Bounds[0] + frame.Character->Bounds[2] + 2
                                       && y + 2 >= frame.Character->Bounds[1] && y <= frame.Character->Bounds[1] + frame.Character->Bounds[3] + 2;
            if (!nearCharacter && x > 32 && y > 32 && x + 1 != extent.Width && y + 1 != extent.Height && (x * 13 + y * 7) % 97 != 0)
                continue;
            const auto localOrigin = LocalGridPixelOrigin(frame);
            const double qx = double(localOrigin[0]) + x + .5;
            const double qy = double(localOrigin[1]) + y + .5;
            auto expected = frame.View.Background;
            expected[3] = 0;
            const auto cw = frame.View.CellSizePixels[0], ch = frame.View.CellSizePixels[1];
            if (qx >= 0 && qy >= 0 && qx < int64_t(frame.Width) * cw && qy < int64_t(frame.Height) * ch) {
                const int64_t cx = int64_t(std::floor(qx / cw)), cy = int64_t(std::floor(qy / ch));
                const auto id = frame.Cells[size_t(cy) * frame.Width + size_t(cx)];
                if (id == Grid2D::MissingCell) {
                    const float shade = ((cx / 4 + cy / 4) & 1) ? .22f : .30f;
                    expected = {shade, shade, shade, 0};
                } else if (frame.DisplayMode == GridDisplayMode::ForceField) {
                    for (size_t c = 0; c < 3; ++c)
                        expected[c] = float((id >> (8 * c)) & 255) / 255;
                    expected[3] = 1;
                } else if (id) {
                    const auto phase = [&](int64_t cell) { return (cell % catalog.CellsPerTile + catalog.CellsPerTile) % catalog.CellsPerTile; };
                    const double fx = qx / cw - cx, fy = qy / ch - cy;
                    const double u = (double((cx % catalog.CellsPerTile + phase(frame.CellOrigin[0])) % catalog.CellsPerTile) + fx) / catalog.CellsPerTile;
                    double v = (double((cy % catalog.CellsPerTile + phase(frame.CellOrigin[1])) % catalog.CellsPerTile) + fy) / catalog.CellsPerTile;
                    if (id & Grid2D::SurfaceCellFlag)
                        v = (double((id & Grid2D::SurfaceStripMask) >> Grid2D::SurfaceStripShift) + fy) / 8;
                    const size_t tx = std::min<size_t>(catalog.Width - 1, size_t(u * catalog.Width));
                    const size_t ty = std::min<size_t>(catalog.Height - 1, size_t(v * catalog.Height));
                    const size_t texel = (((id & Grid2D::MaterialLayerMask) * catalog.Height + ty) * catalog.Width + tx) * 4;
                    const float alpha = float(std::to_integer<uint8_t>(catalog.Pixels[texel + 3])) / 255;
                    for (size_t c = 0; c < 3; ++c)
                        expected[c] = Linear(std::to_integer<uint8_t>(catalog.Pixels[texel + c])) * alpha + expected[c] * (1 - alpha);
                    expected[3] = alpha;
                }
            }
            if (frame.DisplayMode == GridDisplayMode::Materials) {
                // Mining creates pickups in the frozen scene before the actors are composited.
                for (const auto &draw : frame.ItemDraws) {
                    const auto &g = draw.CenterRadius;
                    const auto edge = std::max(std::abs(float(x) + .5f - g[0]) / g[2], std::abs(float(y) + .5f - g[1]) / g[3]);
                    if (edge > 1) continue;
                    expected = draw.Color;
                    if (draw.Block && edge > .74f)
                        for (size_t c = 0; c < 3; ++c) expected[c] = expected[c] * .5f + .12f;
                }
                for (const auto &draw : frame.ActorDraws) {
                    const auto &g = draw.CenterRadius;
                    if (std::abs(x + .5 - g[0]) <= g[2] && std::abs(y + .5 - g[1]) <= g[3]) expected = draw.Color;
                }
            }
            if (frame.Character) {
                const auto &sprite = *frame.Character;
                const auto &bounds = sprite.Bounds;
                const double left = bounds[0], top = bounds[1], right = left + bounds[2], bottom = top + bounds[3];
                const double split = top + bounds[3] / 4.0;
                const double horizontal = std::max(0.0, std::min(double(x + 1), right) - std::max(double(x), left));
                const double head = horizontal * std::max(0.0, std::min(double(y + 1), split) - std::max(double(y), top));
                const double body = horizontal * std::max(0.0, std::min(double(y + 1), bottom) - std::max(double(y), split));
                for (size_t c = 0; c < 3; ++c)
                    expected[c] = float(expected[c] * (1 - head - body) + sprite.HeadColor[c] * head + sprite.BodyColor[c] * body);
                expected[3] = float(expected[3] * (1 - head - body) + head + body);
            }
            for (size_t c = 0; c < 4; ++c) {
                const int want = int(std::lround(expected[c] * 255));
                const int got = actual[(size_t(y) * extent.Width + x) * 4 + c];
                if (std::abs(want - got) > 2)
                    throw std::runtime_error("pixel mismatch x=" + std::to_string(x) + " y=" + std::to_string(y) + " channel=" + std::to_string(c) + " expected=" + std::to_string(want) + " actual=" + std::to_string(got));
            }
        }
    }
}
// The oracle remains a complete independent finite-world fixture. Only its
// visible region is projected into the render-owned atlas for comparison.
std::vector<uint32_t> ExpectedRegion(std::span<const uint32_t> cells, WorldGridFrameView published) {
    std::vector<uint32_t> result(size_t(published.Width) * published.Height, Grid2D::MissingCell);
    for (uint32_t y = 0; y < published.Height; ++y)
        for (uint32_t x = 0; x < published.Width; ++x) {
            const auto wx = published.CellOrigin[0] + x, wy = published.CellOrigin[1] + y;
            if (wx >= 0 && wy >= 0 && wx < Grid2D::Width && wy < Grid2D::Height)
                result[size_t(y) * published.Width + x] = cells[size_t(wy) * Grid2D::Width + size_t(wx)];
        }
    return result;
}
void CheckPublishedRegion(WorldGridFrameView published, std::span<const uint32_t> expected, int tolerance = 0) {
    const auto region = ExpectedRegion(expected, published);
    Require(region.size() == published.Cells.size(), "published region has incomplete storage");
    for (size_t i = 0; i < region.size(); ++i) {
        if (region[i] == Grid2D::MissingCell || published.Cells[i] == Grid2D::MissingCell) {
            Require(region[i] == published.Cells[i], "published missing-region mask differs from finite-world bounds");
            continue;
        }
        for (size_t channel = 0; channel < 3; ++channel)
            if (std::abs(int((region[i] >> (channel * 8)) & 255) - int((published.Cells[i] >> (channel * 8)) & 255)) > tolerance)
                throw std::runtime_error("published region differs from the independent world fixture at (" +
                    std::to_string(published.CellOrigin[0] + int64_t(i % published.Width)) + "," +
                    std::to_string(published.CellOrigin[1] + int64_t(i / published.Width)) + "): expected=" +
                    std::to_string(region[i]) + " actual=" + std::to_string(published.Cells[i]));
    }
}
void VerifyPublishedColor(WorldGridFrameView oracle, WorldGridFrameView published, const RHITexture &texture,
                          const GridTextureCatalog &catalog = Textures(), bool includeActors = false) {
    const auto cells = ExpectedRegion(oracle.Cells, published);
    oracle.Cells = cells;
    oracle.Width = published.Width;
    oracle.Height = published.Height;
    oracle.CellOrigin = published.CellOrigin;
    // Actor appearance has its own GPU/CPU checks; account for its opaque parts
    // when comparing the independently simulated terrain and controlled player.
    if (includeActors) oracle.ActorDraws = published.ActorDraws;
    VerifyColor(oracle, texture, catalog);
}
uint32_t PublishedCell(WorldGridFrameView frame, int64_t x, int64_t y) {
    Require(x >= frame.CellOrigin[0] && y >= frame.CellOrigin[1] && x - frame.CellOrigin[0] < frame.Width && y - frame.CellOrigin[1] < frame.Height,
            "fixture cell is outside the published region");
    return frame.Cells[size_t(y - frame.CellOrigin[1]) * frame.Width + size_t(x - frame.CellOrigin[0])];
}
std::vector<pixel::CellState> CopyWorldCells(const pixel::World &world) {
    const auto state = world.ReadState();
    std::vector<pixel::CellState> result(state.CellCount());
    for (size_t i = 0; i < result.size(); ++i)
        result[i] = state.AtIndex(i);
    return result;
}
RHIFrameToken Draw(Axiom &app) {
    auto &engine = *app.Engine;
    auto &session = static_cast<PixelGame &>(*app.GetGame()).GetSession();
    pixel::testing::SessionAccess::FinishQueuedChanges(session);
    for (int attempt = 0; attempt < 100; ++attempt) {
        engine.GetPlatform()->PollEvents();
        if (!app.FrameBegin()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        const auto token = engine.GetFrameState().Token;
        engine.GetInput()->Dispatch();
        app.Tick(pixel::testing::SessionAccess::HasQueuedChanges(session) ? 1.f / 60 : 0);
        app.FrameEnd();
        return token;
    }
    throw std::runtime_error("no drawable 2D frame");
}

void ParallelGameplayGpu() {
    auto game = std::make_unique<PixelGame>(false);
    auto *input = game.get();
    input->GetPresentation().WindVisual.Mode = WindVisualMode::Off;
    PixelRender *policy = nullptr;
    PixelSmokeApplication app(std::move(game), {.EnableDebugUI = true});
    app.Engine->SetRender({.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
                              auto result = std::make_unique<PixelRender>(rhi, pixel::GamePresentation::MakeTextures(), input->CreateFramePublisher());
                              policy = result.get();
                              return result;
                          },
                          .Enable3DScene = false});
    app.Initialize();
    app.Begin();
    auto &session = input->GetSession();
    session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{false});
    input->OnKeyEvent(Key::KEY_D, 0, ButtonAction::ACTION_PRESS, Mod{});
    for (unsigned index = 0; index < 24; ++index) {
        std::optional<pixel::api::ActionReceipt> command;
        if (index == 4) {
            command = session.Execute(pixel::NativeCaller::Driver, pixel::api::MineRegion{{520, 512}});
            Require(command->Queued() && session.GetWorld().GetCell(520, 512).Type != pixel::CellTypeId::Air,
                    "GPU world command bypassed simulation admission");
        }
        if (index == 8)
            glfwSetWindowSize(app.Engine->GetPlatform()->GetWindows(), 640, 480);
        if (index == 12 || index == 16)
            session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{index == 12});
        if (index == 20)
            input->OnKeyEvent(Key::KEY_R, 0, ButtonAction::ACTION_PRESS, Mod{});
        bool ready = false;
        for (unsigned attempt = 0; attempt < 100 && !ready; ++attempt) {
            PlatformInterface::PollEvents();
            ready = app.FrameBegin();
        }
        Require(ready, "parallel smoke could not acquire a frame after resize");
        const auto token = app.Engine->GetFrameState().Token;
        const auto stamp = input->GetPresentation().PublishedGameplay()->Stamp;
        const auto frozen = policy->PublishedFrame();
        const std::vector<uint32_t> cells(frozen.Cells.begin(), frozen.Cells.end());
        app.Engine->GetInput()->Dispatch();
        const bool paused = session.IsPaused();
        app.Tick(1.0f / 60);
        if (command)
            Require(session.FindAction(command->Key)->Applied()
                        && session.FindAction(command->Key)->ResolvedAt == session.CurrentCommit(),
                    "GPU world command did not resolve at the completed simulation frame");
        Require(input->GetPresentation().PublishedGameplay()->Stamp == stamp
                    && std::equal(cells.begin(), cells.end(), policy->PublishedFrame().Cells.begin()),
                "parallel game update changed the frame being rendered");
        Require(paused ? session.CurrentCommit().Tick == stamp.Tick : session.CurrentCommit().Tick > stamp.Tick,
                "parallel update did not preserve running/paused game semantics");
        app.FrameEnd();
        app.Engine->WaitIdle();
        VerifyColor(frozen, policy->SceneColor(token.Slot), pixel::GamePresentation::MakeTextures());
    }
    app.RequestClose();
    Require(app.ProcessCloseRequest(), "parallel game did not accept close at the joined boundary");
    app.Shutdown();
    std::cout << "Parallel Pixel GPU passed: previous-frame pixels, game advance, pause/resume, resize, reset and shutdown\n";
}
double PostChannel(double color, size_t channel, const PostProcessParameters &parameters) {
    const double graded = color * parameters.Values[channel];
    if (parameters.Values[PostProcessParameters::TonemappingBypass] > .5f)
        return std::clamp(graded, 0.0, 1.0);
    const double x = std::clamp(graded, 0.0, 16.0);
    return std::clamp(x * (2.51 * x + .03) / (x * (2.43 * x + .59) + .14), 0.0, 1.0);
}

struct LightmapPostCheck {
    const RHITexture &Texture;
    WorldGridFrameView Frame;
};

void VerifyPostShader(GameEngine &engine, const RHITexture &source,
                      PostProcessParameters tint = {{.5f, .25f, .75f, 1}}, const LightmapPostCheck *lighting = nullptr) {
    auto &rhi = *engine.GetRHI();
    const auto extent = rhi.GetPresentationExtent();
    auto target = rhi.CreateTexture({extent.Width, extent.Height, 1, RHITextureFormat::RGBA8UNorm, false, true});
    auto sampler = rhi.CreateNearestSampler();
    const std::array expected{DescriptorRequirement{0, 0, ShaderDescriptorType::SAMPLED_IMAGE, 1}, DescriptorRequirement{0, 1, ShaderDescriptorType::SAMPLER, 1}};
    auto colorBindings = expected;
    if (lighting) colorBindings[1] = DescriptorRequirement{0, 1, ShaderDescriptorType::SAMPLED_IMAGE, 1};
    const uint32_t bytes = lighting ? 48 : 64;
    const auto *shader = lighting ? "Pixel2DLightPostProcess.fs" : "Pixel2DPostProcess.fs";
    auto pipeline = rhi.CreateRasterPipeline({GetShaderInfo("Pixel2DFullscreen.vs"), GetShaderInfo(shader), colorBindings, target.get(), bytes});
    auto presentPipeline = rhi.CreateRasterPipeline({GetShaderInfo("Pixel2DFullscreen.vs"), GetShaderInfo("Pixel2DPostProcess.fs"), expected, nullptr, 64});
    auto pool = rhi.CreateImageDescriptorPool(2, 3, 2);
    const std::array bindings{RHIImageBinding{0, &source}, lighting ? RHIImageBinding{1, &lighting->Texture} : RHIImageBinding{1, nullptr, sampler.get()}};
    const std::array presentBindings{RHIImageBinding{0, target.get()}, RHIImageBinding{1, nullptr, sampler.get()}};
    auto set = rhi.CreateImageDescriptorSet(*pool, *pipeline, bindings);
    auto presentSet = rhi.CreateImageDescriptorSet(*pool, *presentPipeline, presentBindings);
    const std::array<float, 8> vertices{-1, -1, 1, -1, 1, 1, -1, 1};
    const std::array<uint32_t, 6> indices{0, 1, 2, 2, 3, 0};
    std::unique_ptr<RHIBuffer> vb(rhi.CreateVertexBuffer(8, sizeof(vertices), vertices.data()));
    std::unique_ptr<RHIBuffer> ib(rhi.CreateIndexBuffer(4, sizeof(indices), indices.data()));
    const auto begin = rhi.NewFrame();
    Require(begin.Ready, "post test frame unavailable");
    auto draw = [&](RHICommandList &cmd, const RHIPipeline &p, const RHIDescriptorSet &s, const void *params, uint32_t size) {
        cmd.SetViewport({0, 0, float(extent.Width), float(extent.Height), 0, 1});
        cmd.SetScissor({0, 0, extent.Width, extent.Height});
        cmd.BindVertexBuffer(*vb);
        cmd.BindIndexBuffer(*ib);
        cmd.BindPipeline(p);
        cmd.BindDescriptorSet(p, s, 0);
        cmd.PushConstants(p, RHIShaderStage::Fragment, 0, size, params);
        cmd.DrawIndexed(6);
        cmd.EndPass();
    };
    std::array<float, 12> lightParams{};
    if (lighting) {
        const auto &frame = lighting->Frame;
        const auto origin = LocalGridPixelOrigin(frame);
        const auto &local = frame.Lights.Tint;
        lightParams = {tint.Values[0], tint.Values[1], tint.Values[2], 1, local[0], local[1], local[2], 1,
            origin[0], origin[1], float(frame.Lights.SamplesPerCell) / frame.View.CellSizePixels[0],
            255.f / pixel::render::LightUnit};
    }
    // Run the actual post shader against a readable attachment, then present it.
    // This is a shader verification frame, not a third pass added to the policy.
    try {
        rhi.RecordFrame([&](RHICommandList &cmd) {
            cmd.TransitionTexture(*target, RHITextureState::ColorAttachment);
            cmd.BeginColorPass(*target);
            draw(cmd, *pipeline, *set, lighting ? static_cast<const void *>(lightParams.data()) : &tint, bytes);
            cmd.TransitionTexture(*target, RHITextureState::FragmentSampledRead);
            cmd.BeginPresentPass();
            PostProcessParameters copy;
            copy.Values[PostProcessParameters::TonemappingBypass] = 1;
            draw(cmd, *presentPipeline, *presentSet, &copy, 64);
        });
        rhi.Present(begin.Token);
        rhi.EndFrame(begin.Token);
        rhi.WaitIdle();
    } catch (...) {
        rhi.AbortFrame();
        throw;
    }
    const auto before = ReadColor(source), after = ReadColor(*target);
    for (size_t pixel = 0; pixel < before.size() / 4; ++pixel) {
        auto multiplier = tint;
        if (lighting) {
            const auto &light = lighting->Frame.Lights;
            const auto &texture = lighting->Texture.Desc;
            const double x = (lightParams[8] + double(pixel % extent.Width) + .5) * lightParams[10];
            const double y = (lightParams[9] + double(pixel / extent.Width) + .5) * lightParams[10];
            if (x >= 0 && y >= 0 && x < texture.Width && y < texture.Height) {
                const auto texel = light.Texels[size_t(y) * texture.Width + size_t(x)];
                for (size_t c = 0; c < 3; ++c)
                    multiplier.Values[c] += (before[pixel * 4 + 3] / 255.f) * texel[c] * light.Tint[c] / pixel::render::LightUnit;
            }
        }
        for (size_t c = 0; c < 3; ++c) {
            const int expected = int(std::lround(255 * PostChannel(before[pixel * 4 + c] / 255.0, c, multiplier)));
            Require(std::abs(int(after[pixel * 4 + c]) - expected) <= 1,
                    "post-process tonemapping, tint order or linear sampling incorrect");
        }
        Require(after[pixel * 4 + 3] == 255, "post-process output must be opaque");
    }
}

void LightingGpu() {
    pixel::World world(128, 128);
    const pixel::WorldRect bounds{0, 0, 128, 128};
    world.SetMaterial({10, 10}, pixel::CellTypeId::LitTorch);
    world.FillRegion({0, 12, 40, 1}, {pixel::CellTypeId::Stone});
    world.FillRegion({13, 0, 1, 12}, {pixel::CellTypeId::Stone});
    pixel::render::LightingCache lights;
    PixelRender *policy = nullptr;
    bool field = false;
    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto render = std::make_unique<PixelRender>(rhi, Textures(), [&](WorldGridFrame &frame) {
            frame.View.CellSizePixels = {8, 8};
            frame.View.Background = {.25f, .22f, .2f, 1};
            frame.Post.Values = {.2f, .31f, .38f, 1};
            if (field) {
                BuildForceFieldFrame(world, frame);
            } else {
                BuildWorldGridFrame(world.GetMap().View(bounds), {{uint32_t(pixel::CellTypeId::Stone), 3}}, frame);
                frame.Character = CharacterDraw{{56, 68, 12, 24}, {.5f, .5f, .5f, 1}, {.25f, .25f, .25f, 1}};
                lights.Build(world.GetMap().View(bounds), bounds, {}, frame.Lights);
            }
        });
        policy = render.get();
        return render;
    };
    PixelSmokeApplication app(std::make_unique<PixelGame>(false));
    app.Engine->SetRender(std::move(setup));
    app.Initialize(); app.Begin();
    const auto verify = [&] {
        const auto token = Draw(app);
        app.Engine->WaitIdle();
        const auto frame = policy->PublishedFrame();
        const auto &mask = pixel::testing::SceneRenderAccess::Lightmap(*policy, token.Slot);
        const auto lit = [&](size_t x, size_t y) {
            const auto samples = frame.Lights.SamplesPerCell;
            return frame.Lights.Texels[y * samples * mask.Desc.Width + x * samples][0];
        };
        Require(lit(12, 12) > 0 && lit(15, 12) == 0, "light map failed to shade across the one-cell wall");
        const LightmapPostCheck check{mask, frame};
        VerifyPostShader(*app.Engine, policy->SceneColor(token.Slot), frame.Post, &check);
        return token;
    };
    const auto token = verify();
    const auto scene = ReadColor(policy->SceneColor(token.Slot));
    const auto width = policy->SceneColor(token.Slot).Desc.Width;
    Require(scene[(80 * width + 64) * 4 + 3] == 255 && scene[(80 * width + 72) * 4 + 3] == 0,
            "character or parallax background lost its light coverage");
    world.SetMaterial({13, 10}, pixel::CellTypeId::Air);
    const auto opened = Draw(app);
    app.Engine->WaitIdle();
    const auto openedFrame = policy->PublishedFrame();
    const auto &openedMask = pixel::testing::SceneRenderAccess::Lightmap(*policy, opened.Slot);
    const LightmapPostCheck check{openedMask, openedFrame};
    VerifyPostShader(*app.Engine, policy->SceneColor(opened.Slot), openedFrame.Post, &check);
    field = true;
    Draw(app);
    Require(!policy->PublishedFrame().Lights.SamplesPerCell, "force-field frame attempted local light composition");
    app.Shutdown();
    std::cout << "Lighting GPU passed: real lightmap upload, colour composition, foreground coverage and F1 bypass\n";
}

void TonemappingGpu() {
    PixelRender *policy = nullptr;
    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto render = std::make_unique<PixelRender>(rhi, Textures(), [](WorldGridFrame &frame) {
            frame.SetRegion({0, 0}, 256, 256);
            frame.View.CellSizePixels = {4, 4};
            frame.View.OriginPixels = {};
            frame.View.WorldOriginCells = {};
            // Packed diagnostic pixels provide an exact linear RGB8 ramp as shader input.
            frame.DisplayMode = GridDisplayMode::ForceField;
            for (uint32_t y = 0; y < 256; ++y)
                for (uint32_t x = 0; x < 256; ++x)
                    frame.Cells()[size_t(y) * 256 + x] = x | (((x + 85) % 256) << 8) | (((x + 170) % 256) << 16);
        });
        policy = render.get();
        return render;
    };
    PixelSmokeApplication app(std::make_unique<PixelGame>(false));
    app.Engine->SetRender(std::move(setup));
    app.Initialize(); app.Begin();
    for (const auto multiplier : {std::array<float, 4>{1, 1, 1, 1}, {4, 2, .5f, 1}, {-1, .25f, 64, 1}}) {
        const auto token = Draw(app);
        app.Engine->WaitIdle();
        PostProcessParameters parameters;
        std::copy(multiplier.begin(), multiplier.end(), parameters.Values.begin());
        VerifyPostShader(*app.Engine, policy->SceneColor(token.Slot), parameters);
        parameters.Values[PostProcessParameters::TonemappingBypass] = 1;
        VerifyPostShader(*app.Engine, policy->SceneColor(token.Slot), parameters);
    }
    app.Shutdown();
    std::cout << "Tonemapping GPU passed: RGB8 ramp, ACES curve, tint order, highlights, negative clamp, diagnostic bypass and opaque output\n";
}
void WindVisualizationGpu() {
    auto game = std::make_unique<PixelGame>(false);
    WindVisualSettings settings;
    settings.Mode = WindVisualMode::ShortTrails;
    float time = .125f;
    float velocity = 90;
    float sky = .18f;
    bool textured = false, character = false, opposing = false;
    GridDisplayMode display = GridDisplayMode::Materials;
    GridView2D view;
    view.CellSizePixels = {8, 8};
    view.OriginPixels = {64 * 8, 64 * 8};
    view.WorldOriginCells = {};
    PixelRender *policy = nullptr;
    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto render = std::make_unique<PixelRender>(rhi, Textures(), [&](WorldGridFrame &frame) {
            frame.SetRegion({0, 0}, Grid2D::Width, Grid2D::Height);
            frame.View = view;
            frame.View.Background = {sky, sky, sky, 1};
            frame.Wind = settings;
            frame.WindTimeSeconds = time;
            frame.HasWind = true; // Exercise shader calm handling as well as CPU early-out.
            frame.DisplayMode = display;
            frame.Character = character ? std::optional{CharacterDraw{{80, 80, 32, 64}, {1, .5f, .25f, 1}, {0, 1, .5f, 1}}} : std::nullopt;
            for (uint32_t y = 0; y < Grid2D::Height; ++y)
                for (uint32_t x = 0; x < Grid2D::Width; ++x) {
                    const size_t i = size_t(y) * Grid2D::Width + x;
                    // A fixed opaque square and calm lower band validate masks.
                    const bool solid = x >= 84 && x < 92 && y >= 84 && y < 92;
                    frame.Cells()[i] = display == GridDisplayMode::ForceField ? 0x8080FF : (solid ? 1 : (textured ? 1 + (x / 2 + y / 2) % 2 : 0));
                    const float localVelocity = opposing && x < 100 ? -velocity : velocity;
                    frame.WindCells()[i] = solid ? WindSolidTexel : PackWindVelocity(y >= 116 ? 0 : localVelocity, 0);
                }
        });
        policy = render.get();
        return render;
    };
    PixelSmokeApplication app(std::move(game));
    app.Engine->SetRender(std::move(setup));
    auto &engine = *app.Engine;
    app.Initialize(); app.Begin();
    auto capture = [&] {
        const auto token = Draw(app);
        engine.GetRHI()->WaitIdle();
        return std::pair{ReadColor(policy->WorldColor(token.Slot)), ReadColor(policy->SceneColor(token.Slot))};
    };
    auto changedPixels = [](const auto &a, const auto &b) {
        size_t changed = 0;
        for (size_t i = 0; i < a.size(); i += 4)
            if (std::abs(int(a[i]) - int(b[i])) + std::abs(int(a[i + 1]) - int(b[i + 1])) + std::abs(int(a[i + 2]) - int(b[i + 2])) > 3) ++changed;
        return changed;
    };
    const auto extent = engine.GetRHI()->GetPresentationExtent();
    auto save = [&](const char *name, const std::vector<uint8_t> &rgba) {
        const char *directory = std::getenv("PIXEL_WIND_CAPTURE_DIR");
        if (!directory) return;
        std::filesystem::create_directories(directory);
        std::ofstream file(std::filesystem::path(directory) / name, std::ios::binary);
        file << "P6\n" << extent.Width << ' ' << extent.Height << "\n255\n";
        // Readback is linear RGBA8; encode sRGB for a faithful display preview.
        for (size_t i = 0; i < rgba.size(); i += 4)
            for (size_t c = 0; c < 3; ++c) {
                const float linear = rgba[i + c] / 255.f;
                const auto srgb = uint8_t(std::lround(255 * (linear <= .0031308f ? 12.92f * linear : 1.055f * std::pow(linear, 1.f / 2.4f) - .055f)));
                file.put(char(srgb));
            }
    };
    for (auto mode : {WindVisualMode::ShortTrails, WindVisualMode::AirRefraction}) {
        settings.Mode = mode;
        settings.RefractionPixels = 12;
        for (float background : {.04f, .5f, .95f}) {
            sky = background;
            auto [world, scene] = capture();
            Require(changedPixels(world, scene) > 500, "wind invisible on a flat dark/grey/bright background");
            for (uint32_t y = 0; y < extent.Height; ++y)
                for (uint32_t x = 0; x < extent.Width; ++x) {
                    const bool solid = x >= 160 && x < 224 && y >= 160 && y < 224;
                    const bool calm = y >= 424; // Includes a one-cell guard beyond the boundary.
                    if (!solid) {
                        const size_t i = (size_t(y) * extent.Width + x) * 4;
                        Require(std::abs(int(scene[i]) - int(scene[i + 1])) <= 1 && std::abs(int(scene[i + 1]) - int(scene[i + 2])) <= 1,
                                "refraction bilinear footprint pulled coloured solid into neutral air");
                    }
                    if (solid || calm)
                        for (size_t c = 0; c < 4; ++c)
                            Require(scene[(size_t(y) * extent.Width + x) * 4 + c] == world[(size_t(y) * extent.Width + x) * 4 + c], "wind alters solid or calm pixels");
                }
            if (background == .04f) save(mode == WindVisualMode::ShortTrails ? "trails.ppm" : "refraction.ppm", scene);
        }
        sky = .18f;
        time = .125f;
        auto first = capture().second;
        time += 1.f / 120;
        auto next = capture().second;
        Require(changedPixels(first, next) > 100, "wind animation is static");
        // A uniform +X field must transport the pattern to the right.
        auto error = [&](int shift) {
            uint64_t total = 0;
            for (uint32_t y = 24; y < std::min(144u, extent.Height); ++y)
                for (uint32_t x = 24; x < std::min(600u, extent.Width - 24); ++x) {
                    const size_t a = (size_t(y) * extent.Width + x) * 4;
                    const size_t b = (size_t(y) * extent.Width + x + shift) * 4;
                    total += uint64_t(std::abs(int(first[a]) - int(next[b])));
                }
            return total;
        };
        Require(error(1) < error(-1), "wind moves against positive X velocity");
        Require(capture().second == next, "unchanged time is not deterministic across frame slots");
        velocity = 0;
        auto calm = capture();
        Require(calm.first == calm.second, "zero wind produces an effect");
        velocity = -90;
        first = capture().second;
        time += 1.f / 120;
        next = capture().second;
        Require(error(-1) < error(1), "negative wind moves in the wrong direction");
        settings.MotionScale = .02f;
        for (float speed : {10.f, 90.f}) {
            velocity = speed;
            time = .5f;
            first = capture().second;
            time += .125f;
            next = capture().second;
            Require(error(1) < error(-1), "slow flow reverses during phase crossfade");
        }
        settings.MotionScale = 0;
        first = capture().second;
        time += .5f;
        Require(capture().second == first, "zero motion scale animates wind");
        settings.MotionScale = .2f;
        velocity = 90;
    }
    settings.Mode = WindVisualMode::AirRefraction;
    textured = true;
    settings.RefractionPixels = 0;
    auto noDisplacement = capture().second;
    settings.RefractionPixels = 8;
    auto refracted = capture().second;
    Require(changedPixels(noDisplacement, refracted) > 500, "refraction never displaces scene colour");
    textured = false;
    character = true;
    auto composed = capture().second;
    for (const auto point : {std::array{90u, 88u, 255u, 128u, 64u}, std::array{90u, 120u, 0u, 255u, 128u}})
        for (size_t c = 0; c < 3; ++c)
            Require(std::abs(int(composed[(size_t(point[1]) * extent.Width + point[0]) * 4 + c]) - int(point[c + 2])) <= 1, "wind distorts the foreground character");
    character = false;
    settings.Mode = WindVisualMode::Off;
    auto off = capture(); Require(off.first == off.second, "Off differs from original scene");
    settings.Mode = WindVisualMode::AirRefraction;
    settings.Opacity = 0;
    off = capture(); Require(off.first == off.second, "zero opacity differs from original scene");
    settings.Opacity = .3f;
    display = GridDisplayMode::ForceField;
    off = capture(); Require(off.first == off.second, "F1 is affected by wind appearance");
    display = GridDisplayMode::Materials;
    view.OriginPixels = {-100000, -100000};
    view.WorldOriginCells = {};
    off = capture(); Require(off.first == off.second, "wind appears outside world bounds");
    // Nonzero nearest texels can cancel exactly at the backtrace endpoint:
    // visual speed = 36/23, age = 23/24, travel = 1.5 cells to x=100.
    opposing = true;
    velocity = 90;
    sky = .18f;
    view.CellSizePixels = {1, 1};
    view.OriginPixels = {64, 64};
    view.WorldOriginCells = {};
    settings.MotionScale = .02f;
    settings.Opacity = 1;
    time = 115.f / 120;
    for (auto mode : {WindVisualMode::ShortTrails, WindVisualMode::AirRefraction}) {
        settings.Mode = mode;
        const auto [world, scene] = capture();
        for (uint32_t y = 0; y < extent.Height; ++y)
            for (uint32_t x : {34u, 37u})
                for (size_t c = 0; c < 3; ++c) {
                    const size_t i = (size_t(y) * extent.Width + x) * 4 + c;
                    // The other phase contributes less than one RGB8 level.
                    Require(std::abs(int(scene[i]) - int(world[i])) <= 1,
                            "opposing wind creates a streak at a calm backtrace endpoint");
                }
    }
    app.Shutdown();
    std::cout << "Wind GPU visualization passed: modes, signed motion, flat backgrounds, actual refraction, calm/solid/outside masks, opposing-wind endpoints, characters, Off/F1 and frame slots\n";
}
void Lifecycle(int iteration) {
    auto game = std::make_unique<PixelGame>(false);
    auto *input = game.get();
    input->GetPresentation().WindVisual.Mode = WindVisualMode::Off;
    input->SetControlMode(PixelGame::ControlMode::DebugCamera);
    pixel::testing::SessionAccess::Actors(input->GetSession()).Clear();
    pixel::testing::SessionAccess::World(input->GetSession()).GenerateTerrain(512); // Texture-only lifecycle fixture has no character.
    PixelRender *policy = nullptr;
    uint64_t publications = 0;
    // Independent fixture oracle: never derive expected pixels from the renderer's
    // converted output. Gameplay types intentionally differ from texture layers.
    std::vector<uint32_t> expectedCells(Grid2D::CellCount);
    for (uint32_t y = 0; y < Grid2D::Height; ++y)
        for (uint32_t x = 0; x < Grid2D::Width; ++x) {
            expectedCells[size_t(y) * Grid2D::Width + x] = 1 + (x / 4 + y / 4) % 3;
            pixel::testing::SessionAccess::World(input->GetSession()).SetCell(x, y, {static_cast<pixel::CellTypeId>(10 * expectedCells[size_t(y) * Grid2D::Width + x])});
        }
    const auto initialContents = CopyWorldCells(pixel::testing::SessionAccess::World(input->GetSession()));
    WorldGridFrameView expected{expectedCells, input->GetView(), input->GetPresentation().Post};
    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto publish = input->CreateFramePublisher();
        auto result = std::make_unique<PixelRender>(rhi, Textures(), [&, publish = std::move(publish)](WorldGridFrame &frame) {
            ++publications;
            publish(frame);
        });
        policy = result.get();
        return result;
    };
    PixelSmokeApplication app(std::move(game));
    // Application configuration loads the production JSON appearances. Install
    // this fixture's independent mapping with its matching test texture catalog.
    input->GetPresentation().Appearances = {{10, 1}, {20, 2}, {30, 3}};
    app.Engine->SetRender(std::move(setup));
    auto &engine = *app.Engine;
    app.Initialize();
    app.Begin();
    expected.View = input->GetView();
    Require(publications == 0, "world published before first Ready frame");
    auto first = Draw(app);
    Require(publications == 1, "first frame did not publish initialized world");
    CheckPublishedRegion(policy->PublishedFrame(), expectedCells);
    Require(CopyWorldCells(pixel::testing::SessionAccess::World(input->GetSession())) == initialContents, "snapshot publication changed gameplay storage contents");
    engine.GetRHI()->WaitIdle();
    VerifyPublishedColor(expected, policy->PublishedFrame(), policy->SceneColor(first.Slot));
    Require(!engine.GetScene() && !app.GetDebugUI(), "2D initialized 3D scene or UI");
    {
        auto view = input->GetView();
        view.Background = {.1f, .2f, .3f, 1};
        input->SetView(view);
    }
    const int32_t pagePixels = Grid2D::PageHeight * 16;
    const std::array<int32_t, 9> origins{0, 8, -8, pagePixels - 8, 2 * pagePixels - 8, 3 * pagePixels - 8, 4 * pagePixels - 8, 0, 0};
    for (size_t i = 0; i < origins.size(); ++i) {
        for (uint32_t y = 0; y < Grid2D::Height; ++y)
            for (uint32_t x = 0; x < Grid2D::Width; ++x) {
                const auto layer = uint32_t((y + x + i) % 4);
                expectedCells[size_t(y) * Grid2D::Width + x] = layer;
                pixel::testing::SessionAccess::World(input->GetSession()).SetCell(x, y, {static_cast<pixel::CellTypeId>(10 * layer)});
            }
        {
            auto view = input->GetView();
            view.OriginPixels = {i == 2 ? -8 : 0, origins[i]};
            input->SetView(view);
        }
        {
            auto view = input->GetView();
            view.CellSizePixels = i == 7 ? std::array<float, 2>{32, 32} : std::array<float, 2>{16, 16};
            input->SetView(view);
        }
        expected.View = input->GetView();
        expected.Post = input->GetPresentation().Post;
        const auto beforePublish = publications;
        auto token = Draw(app);
        Require(publications == beforePublish + 1, "Ready frame did not publish exactly once");
        const auto published = policy->PublishedFrame();
        CheckPublishedRegion(published, expectedCells);
        engine.GetRHI()->WaitIdle();
        VerifyPublishedColor(expected, policy->PublishedFrame(), policy->SceneColor(token.Slot));
        if (i == 8) {
            const auto beforePost = publications;
            const auto beforeSubmit = policy->SubmittedFrames();
            const auto beforeStorage = CopyWorldCells(pixel::testing::SessionAccess::World(input->GetSession()));
            VerifyPostShader(engine, policy->SceneColor(token.Slot));
            Require(publications == beforePost && policy->SubmittedFrames() == beforeSubmit && CopyWorldCells(pixel::testing::SessionAccess::World(input->GetSession())) == beforeStorage, "shader-only frame advanced gameplay publication");
        }
    }
    // A change after FrameBegin cannot affect this frame's uploaded snapshot.
    {
        auto view = input->GetView();
        view.OriginPixels = {0, 0};
        view.WorldOriginCells = {};
        input->SetView(view);
    }
    pixel::testing::SessionAccess::World(input->GetSession()).Fill({pixel::CellTypeId::Dirt});
    std::fill(expectedCells.begin(), expectedCells.end(), 1);
    expected.View = input->GetView();
    expected.Post = input->GetPresentation().Post;
    RHIFrameBeginResult delayed;
    for (int attempt = 0; attempt < 100 && !delayed.Ready; ++attempt) {
        engine.GetPlatform()->PollEvents();
        app.FrameBegin();
        delayed = engine.GetFrameState();
        if (!delayed.Ready)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    Require(delayed.Ready, "no frame for snapshot isolation test");
    auto movedView = input->GetView();
    movedView.OriginPixels[0] += 32;
    input->SetView(movedView);
    Require(policy->PublishedFrame().View.OriginPixels == expected.View.OriginPixels,
            "same-frame camera movement leaked into published view");
    pixel::testing::SessionAccess::World(input->GetSession()).SetCell(0, 0, {static_cast<pixel::CellTypeId>(20)});
    engine.GetInput()->Dispatch();
    app.Tick(0);
    app.FrameEnd();
    Require(PublishedCell(policy->PublishedFrame(), 0, 0) == 1, "same-frame gameplay edit leaked into Render");
    engine.GetRHI()->WaitIdle();
    VerifyPublishedColor(expected, policy->PublishedFrame(), policy->SceneColor(delayed.Token.Slot));
    input->SetView(expected.View);
    expectedCells[0] = 2; // The edit after publication becomes visible only now.
    const auto next = Draw(app);
    Require(PublishedCell(policy->PublishedFrame(), 0, 0) == 2 && PublishedCell(policy->PublishedFrame(), 1, 0) == 1, "next frame lost new or persistent gameplay state");
    engine.GetRHI()->WaitIdle();
    VerifyPublishedColor(expected, policy->PublishedFrame(), policy->SceneColor(next.Slot));
    const auto frames = policy->SubmittedFrames();
    Require(policy->UploadedWorldBytes() > 0 && policy->UploadedWorldBytes() <= frames * Grid2D::UploadBytes, "regional upload accounting incorrect");
    const auto generation = engine.GetRHI()->GetSwapchainGeneration();
    const auto cameraBeforeResize = input->GetCamera().GetWorldPosition().RelativeCellsTo({});
    glfwSetWindowSize(engine.GetPlatform()->GetWindows(), 640, 480);
    RHIFrameToken token{};
    for (int attempt = 0; attempt < 100; ++attempt) {
        token = Draw(app);
        if (engine.GetRHI()->GetSwapchainGeneration() > generation)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    Require(engine.GetRHI()->GetSwapchainGeneration() > generation, "resize did not recreate the swapchain");
    Require(input->GetCamera().GetWorldPosition().RelativeCellsTo({}) == cameraBeforeResize, "resize changed camera world centre");
    int width = 0, height = 0;
    engine.GetPlatform()->GetFramebufferSize(width, height);
    Require(policy->SceneColor(token.Slot).Desc.Width == uint32_t(width) && policy->SceneColor(token.Slot).Desc.Height == uint32_t(height), "resize color extent stale");
    engine.GetRHI()->WaitIdle();
    expected.View = input->GetView();
    VerifyPublishedColor(expected, policy->PublishedFrame(), policy->SceneColor(token.Slot));

    engine.GetPlatform()->OnKeyButtonCallback(GLFW_KEY_SPACE, 0, GLFW_PRESS, 0);
    engine.GetInput()->Dispatch();
    Require(input->GetPresentation().Post.Values[1] == 0.35f, "input without ImGui failed");
    engine.GetPlatform()->OnKeyButtonCallback(GLFW_KEY_SPACE, 0, GLFW_RELEASE, 0);
    engine.GetInput()->Dispatch();
    const auto beforeMinimize = policy->SubmittedFrames();
    const auto beforeSkipPublications = publications;
    const auto beforeSkipStorage = CopyWorldCells(pixel::testing::SessionAccess::World(input->GetSession()));
    glfwIconifyWindow(engine.GetPlatform()->GetWindows());
    for (int attempt = 0; attempt < 50 && !engine.GetPlatform()->IsWindowMinimized(); ++attempt) {
        engine.GetPlatform()->PollEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (engine.GetPlatform()->IsWindowMinimized()) {
        Require(!app.FrameBegin(), "minimized frame should be skipped");
        Require(policy->SubmittedFrames() == beforeMinimize && publications == beforeSkipPublications && CopyWorldCells(pixel::testing::SessionAccess::World(input->GetSession())) == beforeSkipStorage, "minimized frame published/uploaded/submitted");
    } else {
        std::cout << "Minimize check skipped: window manager did not report iconification\n";
    }
    pixel::testing::SessionAccess::World(input->GetSession()).Fill({static_cast<pixel::CellTypeId>(20)});
    std::fill(expectedCells.begin(), expectedCells.end(), 2);
    expected.View = input->GetView();
    expected.Post = input->GetPresentation().Post;
    glfwRestoreWindow(engine.GetPlatform()->GetWindows());
    token = Draw(app);
    engine.GetRHI()->WaitIdle();
    VerifyPublishedColor(expected, policy->PublishedFrame(), policy->SceneColor(token.Slot));
    CheckPublishedRegion(policy->PublishedFrame(), expectedCells);
    const auto beforeEnd = publications;
    app.Shutdown();
    Require(publications == beforeEnd, "shutdown invoked gameplay publisher");

    std::cout << "Pixel2D GPU lifecycle " << iteration << " passed: grid pages, full textures, alpha, zoom/crop, post tint, resize/minimize, no-UI input\n";
}
void VerifyDefaultWorldField(const pixel::World &world) {
    const auto state = world.ReadState();
    Require(world.GetWindStrategyKind() == pixel::WindStrategyKind::Empty, "default world must use empty wind");
    size_t stableAirCells = 0;
    for (uint32_t y = 0; y < state.Height; ++y)
        for (uint32_t x = 0; x < state.Width; ++x) {
            const auto cell = state.AtLocal(x, y);
            const auto force = cell.Force;
            // User-facing height increases upward from the bottom of the world.
            const uint32_t height = state.Height - 1 - y;
            Require(cell.Type == (height < 512 ? pixel::CellTypes::Dirt : pixel::CellTypes::Empty), "terrain boundary does not match height above the world bottom");
            Require(force == pixel::ForceDirection{0, 1}, "wind changed the base gravity field");
            if (height < 600) {
                Require(world.WindDiagnostics().GetCoarse().Sample(float(x) + 0.5f, float(y) + 0.5f) == pixel::WindVelocity{}, "wind leaked below height 600");
                if (height >= 512)
                    ++stableAirCells;
            }
        }
    Require(world.SampleWind(512.5f, 423.5f) == pixel::WindVelocity{}, "default empty wind is not calm");
    Require(stableAirCells == size_t(600 - 512) * state.Width, "default world does not have 88 stable sky rows");
}
std::optional<CharacterDraw> ExpectedCharacter(const PixelGame &game) {
    if (!game.GetSession().GetPlayer() || game.GetPresentation().DisplayMode != GridDisplayMode::Materials)
        return std::nullopt;
    const auto &player = *game.GetSession().GetPlayer();
    int width, height;
    GAxiom->Engine->GetPlatform()->GetFramebufferSize(width, height);
    const auto reference = player.GetWorldPosition().Cell();
    const auto centre = game.GetCamera().GetWorldPosition().RelativeCellsTo(reference);
    const auto position = player.GetWorldPosition().RelativeCellsTo(reference);
    const auto scale = game.GetView().CellSizePixels;
    CharacterDraw expected;
    expected.Bounds = {float((position[0] - centre[0]) * scale[0] + width / 2.0),
                       float((position[1] - centre[1]) * scale[1] + height / 2.0),
                       float(pixel::Body::WidthCells * scale[0]), float(pixel::Body::HeightCells * scale[1])};
    expected.HeadColor = {Linear(255), Linear(212), Linear(140), 1};
    expected.BodyColor = {Linear(40), Linear(210), Linear(180), 1};
    return expected;
}
void TrainingDummyGpu() {
    auto game = std::make_unique<PixelGame>(false);
    auto *input = game.get();
    input->GetPresentation().WindVisual.Mode = WindVisualMode::Off;
    PixelRender *policy = nullptr;
    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto result = std::make_unique<PixelRender>(rhi, pixel::GamePresentation::MakeTextures(), input->CreateFramePublisher());
        policy = result.get();
        return result;
    };
    PixelSmokeApplication app(std::move(game));
    app.Engine->SetRender(std::move(setup));
    app.Initialize(); app.Begin();
    for (int frameIndex = 0; frameIndex < 4; ++frameIndex) {
        const auto token = Draw(app);
        app.Engine->GetRHI()->WaitIdle();
        const auto frame = policy->PublishedFrame();
        Require(frame.ActorDraws.size() == 5, "default training dummy missing from GPU frame");
        const auto &scene = policy->SceneColor(token.Slot);
        const auto pixels = ReadColor(scene);
        for (size_t part = 0; part < frame.ActorDraws.size(); ++part) {
            const auto &draw = frame.ActorDraws[part];
            // The torso covers the middle of the crossbar; sample its left end.
            const auto x = uint32_t(draw.CenterRadius[0] - (part == 1 ? draw.CenterRadius[2] * .75f : 0));
            const auto y = uint32_t(draw.CenterRadius[1]);
            Require(x < scene.Desc.Width && y < scene.Desc.Height, "training dummy is outside the initial viewport");
            const auto offset = (size_t(y) * scene.Desc.Width + x) * 4;
            for (size_t channel = 0; channel < 3; ++channel)
                Require(std::abs(int(pixels[offset + channel]) - int(std::lround(draw.Color[channel] * 255))) <= 1,
                        "training dummy wooden parts were not composited on GPU");
        }
        if (frameIndex == 0) {
            if (const auto *path = std::getenv("PIXEL_DUMMY_CAPTURE")) {
                std::ofstream file(path, std::ios::binary);
                file << "P6\n" << scene.Desc.Width << ' ' << scene.Desc.Height << "\n255\n";
                for (size_t i = 0; i < pixels.size(); i += 4)
                    for (size_t channel = 0; channel < 3; ++channel) {
                        const float value = pixels[i + channel] / 255.f;
                        file.put(char(std::lround(255 * (value <= .0031308f ? value * 12.92f
                            : 1.055f * std::pow(value, 1.f / 2.4f) - .055f))));
                    }
            }
        }
        input->GetPresentation().ToggleFieldView();
        Draw(app);
        Require(policy->PublishedFrame().ActorDraws.empty(), "training dummy leaked into F1");
        input->GetPresentation().ToggleFieldView();
    }
    app.Shutdown();
    std::cout << "Training dummy GPU passed: five wooden parts, initial viewport, frame slots and F1\n";
}

void FormulaGameplayGpu() {
    auto game = std::make_unique<PixelGame>(false);
    auto *input = game.get();
    input->GetPresentation().WindVisual.Mode = WindVisualMode::Off;
    PixelRender *policy = nullptr;
    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto result = std::make_unique<PixelRender>(rhi, pixel::GamePresentation::MakeTextures(), input->CreateFramePublisher());
        policy = result.get();
        return result;
    };
    PixelSmokeApplication app(std::move(game));
    app.Engine->SetRender(std::move(setup));
    app.Initialize();
    app.Begin();
    auto &runtime = input->GetSession().GetFormulaRuntime();
    const auto triple = std::get<pixel::formula::process::ProgramArtifact>(pixel::formula::process::Compile("gpu-triple",
        "process 1; var n = 0; while n < 3 { emit bolt(10, speed(60), ticks(120)); n = n + 1; } wait ticks(120);"));
    Require(bool(input->GetSession().ApplyProcess(pixel::NativeCaller::Driver, triple)), "GPU process fixture rejected three bolts");
    Require(pixel::testing::SessionAccess::ExecuteAndStep(input->GetSession(), pixel::NativeCaller::Driver, pixel::api::ActivateProgram{input->GetSession().AppliedProgram(), {{600, 510}, {0, 0}}}).Applied(), "GPU fixture failed to launch");
    const auto verifyYellow = [&] {
        const auto token = Draw(app);
        app.Engine->GetRHI()->WaitIdle();
        const auto frame = policy->PublishedFrame();
        Require(frame.FormulaDraws.size() == 3, "GPU publication lost process projectiles");
        const auto &scene = policy->SceneColor(token.Slot);
        const auto pixels = ReadColor(scene);
        for (const auto &draw : frame.FormulaDraws) {
            const auto x = uint32_t(draw.CenterRadius[0]), y = uint32_t(draw.CenterRadius[1]);
            Require(x < scene.Desc.Width && y < scene.Desc.Height, "GPU sphere fixture is outside the viewport");
            const auto offset = (size_t(y) * scene.Desc.Width + x) * 4;
            Require(pixels[offset] == 255 && pixels[offset + 1] == 255 && pixels[offset + 2] == 0 && pixels[offset + 3] == 255,
                    "sphere centre was not opaque yellow after composition");
        }
    };
    for (int slot = 0; slot < 4; ++slot)
        verifyYellow();
    input->GetSession().Control(pixel::NativeCaller::Driver, pixel::api::StepSimulation{});
    input->Tick(1.f / 60);
    verifyYellow();
    input->GetPresentation().ToggleFieldView();
    Draw(app);
    Require(policy->PublishedFrame().FormulaDraws.empty() && runtime.Projectiles().size() == 3,
            "F1 must hide formula rendering without removing instances");
    input->GetPresentation().ToggleFieldView();
    verifyYellow();
    auto *platform = app.Engine->GetPlatform();
    const auto generation = app.Engine->GetRHI()->GetSwapchainGeneration();
    glfwSetWindowSize(platform->GetWindows(), 720, 540);
    for (int attempt = 0; attempt < 100 && app.Engine->GetRHI()->GetSwapchainGeneration() == generation; ++attempt) {
        Draw(app);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    Require(app.Engine->GetRHI()->GetSwapchainGeneration() > generation, "formula resize fixture never recreated targets");
    verifyYellow();
    Require(input->GetSession().Control(pixel::NativeCaller::Driver, pixel::api::ClearRunning{}).Succeeded(), "GPU formula clear failed");
    Draw(app);
    Require(policy->PublishedFrame().FormulaDraws.empty(), "cleared GPU formula snapshot retained a sphere");
    auto &session = input->GetSession();
    Require(bool(session.ApplyProcess(pixel::NativeCaller::Driver, pixel::CarrierExample())), "process GPU apply failed");
    Require(pixel::testing::SessionAccess::ExecuteAndStep(session, pixel::NativeCaller::Driver, pixel::api::ActivateProgram{session.AppliedProgram(), {{600, 500}, {0, 0}}}).Applied(),
            "process GPU player activation failed");
    for (const auto kind : {pixel::ProcessCarrierKind::NaturalSource, pixel::ProcessCarrierKind::FixedFixture}) {
        pixel::ProcessCarrier carrier;
        carrier.Kind = kind;
        carrier.Origin = pixel::WorldPosition::FromCells(kind == pixel::ProcessCarrierKind::NaturalSource ? 518.5 : 520.5, 506.5);
        carrier.Scope = session.GetWorld().GetSimulationBounds();
        Require(session.StartProcessFixture(pixel::NativeCaller::Driver, carrier).Succeeded(), "process GPU fixture failed");
    }
    verifyYellow();
    session.Control(pixel::NativeCaller::Driver, pixel::api::StepSimulation{});
    input->Tick(1.f / 60);
    verifyYellow();
    input->GetPresentation().ToggleFieldView();
    Draw(app);
    Require(policy->PublishedFrame().FormulaDraws.empty() && runtime.Projectiles().size() == 3, "F1 lost process instances");
    input->GetPresentation().ToggleFieldView();
    session.Control(pixel::NativeCaller::Driver, pixel::api::ClearRunning{});
    Draw(app);
    Require(policy->PublishedFrame().FormulaDraws.empty(), "process GPU clear retained a sphere");
    auto &inventory = pixel::testing::SessionAccess::Inventory(session);
    const std::array cost{pixel::items::ItemAmount{pixel::items::ItemId::Stone, 4},
                          pixel::items::ItemAmount{pixel::items::ItemId::CopperOre, 2},
                          pixel::items::ItemAmount{pixel::items::ItemId::Coal, 1}};
    Require(inventory.Add(inventory.Reference(session.PlayerInventory()), cost) == pixel::items::Result::Applied,
            "device GPU fixture stock failed");
    Require(pixel::testing::SessionAccess::ExecuteAndStep(session, pixel::NativeCaller::Input, pixel::api::PlaceDevice{{520, 508}}).Applied(), "device GPU placement failed");
    const auto deviceId = session.GetDevices().Snapshot().front().Ref.Id;
    const auto currentDevice = [&] { return session.GetDevices().Find(deviceId)->Value; };
    const auto verifyDevice = [&] {
        const auto token = Draw(app);
        app.Engine->GetRHI()->WaitIdle();
        const auto frame = policy->PublishedFrame();
        Require(frame.DeviceDraws.size() == 1, "GPU publication lost device");
        const auto &draw = frame.DeviceDraws.front();
        const auto &gameplay = input->GetPresentation().PublishedGameplay();
        Require(gameplay && gameplay->Stamp == session.CurrentCommit() && gameplay->Devices.size() == 1 &&
                gameplay->Devices.front().Ref.Id == draw.DeviceId && gameplay->Devices.front().State == currentDevice().State,
                "GPU body/port and gameplay panel did not share the committed device");
        const auto &scene = policy->SceneColor(token.Slot);
        const auto pixels = ReadColor(scene);
        const auto check = [&](const auto &bounds, const auto &color) {
            const auto x = uint32_t(bounds[0]), y = uint32_t(bounds[1]);
            Require(x < scene.Desc.Width && y < scene.Desc.Height, "GPU device fixture outside viewport");
            for (size_t c = 0; c < 4; ++c)
                Require(std::abs(int(pixels[(size_t(y) * scene.Desc.Width + x) * 4 + c]) - int(std::lround(color[c] * 255))) <= 1,
                        "GPU device body or output color mismatch");
        };
        check(draw.CenterRadius, draw.Color);
        check(draw.OutputCenterRadius, draw.OutputColor);
    };
    for (int slot = 0; slot < 4; ++slot) verifyDevice();
    Require(pixel::testing::SessionAccess::ExecuteAndStep(session, pixel::NativeCaller::Input, pixel::api::SupplyDevice{currentDevice().Ref}).Applied(), "GPU fuel failed");
    auto &fieldWorld = pixel::testing::SessionAccess::World(session);
    fieldWorld.DisableWind();
    fieldWorld.FillBaseForceRegion({502, 490, 36, 36}, {0, 0});
    input->GetPresentation().ToggleFieldView();
    const auto captureField = [&](const char *name, bool active) {
        const auto token = Draw(app);
        app.Engine->GetRHI()->WaitIdle();
        const auto frame = policy->PublishedFrame();
        Require(frame.DisplayMode == GridDisplayMode::ForceField && frame.DeviceDraws.empty(), "F1 field projection invalid");
        const auto &gameplay = input->GetPresentation().PublishedGameplay();
        Require(gameplay && gameplay->Stamp == session.CurrentCommit() && gameplay->FieldSources.size() == (active ? 1 : 0),
                "GPU force field and source observation were published from different commits");
        if (active) {
            const auto &source = gameplay->FieldSources.front();
            Require(source.Contributing && !source.Suspended && source.DeviceId == deviceId &&
                    source.OwnerInstance == gameplay->Devices.front().InstanceId && source.RadiusCells == 16 &&
                    source.AccelerationCellsPerSecondSquared == std::array<double, 2>{3600, 0},
                    "GPU field source lost radius, acceleration or device ownership");
        }
        Require(fieldWorld.GetForce(522, 505).X == (active ? 3600 : 0), "actual local acceleration disagrees with device state");
        for (uint32_t y = 0; y < frame.Height; ++y)
            for (uint32_t x = 0; x < frame.Width; ++x) {
                const auto cx = frame.CellOrigin[0] + x, cy = frame.CellOrigin[1] + y;
                if (!fieldWorld.TryGetCell(cx, cy)) continue;
                const auto color = FieldDirectionColor(fieldWorld.GetFieldVelocity(cx, cy));
                uint32_t packed = 0;
                for (size_t c = 0; c < 3; ++c) packed |= uint32_t(std::lround(color[c] * 255)) << (8 * c);
                Require(frame.Cells[size_t(y) * frame.Width + x] == packed, "F1 retained stale source contribution");
            }
        const auto &scene = policy->SceneColor(token.Slot);
        VerifyColor(frame, scene);
        if (const char *directory = std::getenv("PIXEL_FIELD_CAPTURE_DIR")) {
            std::filesystem::create_directories(directory);
            std::ofstream image(std::filesystem::path(directory) / name, std::ios::binary);
            image << "P6\n" << scene.Desc.Width << ' ' << scene.Desc.Height << "\n255\n";
            const auto rgba = ReadColor(scene);
            for (size_t i = 0; i < rgba.size(); i += 4)
                for (size_t c = 0; c < 3; ++c) {
                    const float linear = rgba[i + c] / 255.f;
                    image.put(char(uint8_t(std::lround(255 * (linear <= .0031308f ? 12.92f * linear
                        : 1.055f * std::pow(linear, 1.f / 2.4f) - .055f)))));
                }
        }
    };
    captureField("field-before.ppm", false);
    input->GetPresentation().ToggleFieldView();
    Require(pixel::testing::SessionAccess::ExecuteAndStep(session, pixel::NativeCaller::Input, pixel::api::SetDeviceEnabled{currentDevice().Ref, true}).Applied(),
            "GPU device enable failed");
    session.BeginFrame();
    session.Control(pixel::NativeCaller::Driver, pixel::api::StepSimulation{});
    input->Tick(1.f / 60);
    Require(currentDevice().State == pixel::DeviceState::Running, "GPU device did not start");
    verifyDevice();
    input->GetPresentation().ToggleFieldView();
    for (int slot = 0; slot < 4; ++slot) captureField("field-active.ppm", true);
    Require(session.GetDevices().Count() == 1, "F1 removed device state");
    Require(pixel::testing::SessionAccess::ExecuteAndStep(session, pixel::NativeCaller::Input, pixel::api::RemoveDevice{currentDevice().Ref}).Applied(), "GPU device removal failed");
    for (int slot = 0; slot < 4; ++slot) captureField("field-stopped.ppm", false);
    Require(session.GetFormulaRuntime().Stats().Roots == 0 && fieldWorld.GetEnvironment().GetFieldSources().Size() == 0,
            "GPU removal retained device runtime or field");
    app.Shutdown();
    std::cout << "Formula GPU passed: process triple bolt and three carriers, yellow readback, slots, step, F1, resize, device body/port and sustained field install/remove readback\n";
}

// Exercise the public controls through the production window and render setup.
// The harness may inspect the completed frame, but never writes session state.
void GardenPlayGpu() {
    const ScopedEnvironmentVariable profile("PIXEL_PLAYER_PROFILE", "normal");
    const ScopedEnvironmentVariable seed("PIXEL_WORLD_SEED", "42");
    const ScopedEnvironmentVariable window("PIXEL_SIMULATION_WINDOW", "256");
    auto player = std::make_unique<PixelGame>();
    auto *game = player.get();
    auto &session = game->GetSession();
    auto setup = CreatePixelRenderSetup(*game);
    auto production = setup.CreatePolicy;
    PixelRender *renderer = nullptr;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *scene) {
        auto policy = production(rhi, scene);
        renderer = dynamic_cast<PixelRender *>(policy.get());
        return policy;
    };
    PixelSmokeApplication app(std::move(player), {.EnableDebugUI = true});
    app.Engine->SetRender(std::move(setup));
    app.Initialize();
    app.Begin();
    auto &platform = *app.Engine->GetPlatform();
    const auto frames = [&](unsigned count, float duration = 1.f / 60) {
        for (unsigned i = 0; i < count; ++i) {
            platform.PollEvents();
            Require(app.FrameBegin(), "garden play window unavailable");
            app.Engine->GetInput()->Dispatch();
            app.Tick(duration);
            app.FrameEnd();
        }
    };
    const auto captureGuide = [&](const char *name) {
        const auto *directory = std::getenv("PIXEL_GARDEN_CAPTURE_DIR");
        if (!directory) return;
        std::filesystem::create_directories(directory);
        const auto &canvas = game->GetUI().Paint();
        const auto target = std::filesystem::path(directory) / name;
        std::ofstream output(target, std::ios::binary);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output << "P6\n" << pixel::ui::InventoryLayout::Width << ' ' << pixel::ui::InventoryLayout::Height << "\n255\n";
        for (size_t i = 0; i < canvas.Pixels.size(); i += 4)
            output.write(reinterpret_cast<const char *>(canvas.Pixels.data() + i), 3);
    };
    const auto key = [&](int code, bool down) {
        platform.OnKeyButtonCallback(code, 0, down ? GLFW_PRESS : GLFW_RELEASE, 0);
        frames(3);
    };
    const auto tap = [&](int code) { key(code, true); key(code, false); };
    const auto walk = [&](int64_t destination) {
        const auto x = [&] { return session.GetPlayer()->GetWorldPosition().Cell().X; };
        const bool right = x() < destination;
        const auto code = right ? GLFW_KEY_D : GLFW_KEY_A;
        key(code, true);
        for (unsigned i = 0; i < 420 && (right ? x() < destination : x() > destination); ++i) frames(1);
        key(code, false);
        Require(std::abs(x() - destination) < 4, "garden trail inaccessible on foot");
    };
    const auto click = [&](int64_t x, int64_t y, int button, int mods = 0) {
        const auto view = game->GetView();
        int w, h, fw, fh;
        glfwGetWindowSize(platform.GetWindows(), &w, &h);
        platform.GetFramebufferSize(fw, fh);
        const auto px = ((x - view.WorldOriginCells[0] + .5) * view.CellSizePixels[0] - view.OriginPixels[0]) * w / fw;
        const auto py = ((y - view.WorldOriginCells[1] + .5) * view.CellSizePixels[1] - view.OriginPixels[1]) * h / fh;
        Require(px >= 0 && px < w && py >= 0 && py < h, "garden target off screen");
        // Deliver the same ordered platform callbacks as GLFW. The button
        // snapshots this cursor event even when the OS declines a cursor warp.
        platform.OnCursorPosCallback(px, py);
        platform.OnButtonCallback(button, GLFW_PRESS, mods);
        frames(3);
        platform.OnButtonCallback(button, GLFW_RELEASE, mods);
        frames(3);
    };

    frames(4);
    auto &ui = game->GetUI();
    Require(ui.Read().Quantity == 8 && !session.IsPersistent() && session.GetSelectedWindStrategy() == pixel::WindStrategyKind::Empty,
            "ordinary temporary player must start with eight torches and empty wind");
    tap(GLFW_KEY_G);
    Require(ui.Read().GuideOpen && !ui.Read().GardenSurface, "native garden entry missing");
    tap(GLFW_KEY_ENTER);
    Require(ui.Read().GardenSurface.has_value(), "garden confirmation did not replace the world");
    const auto surface = *ui.Read().GardenSurface;
    // Zoom out through normal controls so that the deposit strip fits on screen.
    tap(GLFW_KEY_MINUS);
    walk(pixel::GardenCrystalX + 5);
    frames(30);
    Require(ui.HeldItem() && ui.HeldItem()->Item == pixel::items::ItemId::WoodenStick, "trail pickup missing");
    const auto stick = *ui.HeldItem();
    const auto initial = session.GetInventory().FindInstance(session.PlayerInventory(), stick)->FormulaVersion;
    click(pixel::GardenCrystalX, surface - 4, GLFW_MOUSE_BUTTON_RIGHT, GLFW_MOD_SHIFT);
    Require(session.GetInventory().FindInstance(session.PlayerInventory(), stick)->FormulaVersion == initial,
            "unobserved crystal granted a formula");
    click(pixel::GardenCrystalX, surface - 4, GLFW_MOUSE_BUTTON_RIGHT);
    Require(session.LastAction(pixel::NativeCaller::Input) && session.LastAction(pixel::NativeCaller::Input)->Applied(),
            "crystal observation did not commit");
    click(pixel::GardenCrystalX, surface - 4, GLFW_MOUSE_BUTTON_RIGHT, GLFW_MOD_SHIFT);
    Require(session.GetInventory().FindInstance(session.PlayerInventory(), stick)->FormulaVersion > initial,
            "observed crystal did not teach held stick");
    click(pixel::GardenCrystalX + 12, surface - 4, GLFW_MOUSE_BUTTON_LEFT);
    const auto *cast = session.LastAction(pixel::NativeCaller::Input);
    Require(cast && cast->Applied() && std::holds_alternative<pixel::api::ActivationResult>(cast->Result),
            "crystal push did not activate from the stick");
    std::cout << "Picked up trail stick, rejected unobserved copy, inspected crystal, copied and cast push.\n";

    walk(523);
    frames(35);
    // Render the admitted action while the simulation accumulator is still short of a step.
    platform.OnKeyButtonCallback(GLFW_KEY_E, 0, GLFW_PRESS, 0);
    frames(3, 0);
    Require(ui.Read().GuideReceipt == "Queued" && ui.Read().GuideOperation == "BUILD" && !ui.Read().Fuel,
            "admitted construction displayed a terminal result before the step");
    captureGuide("guide-queued.ppm");
    key(GLFW_KEY_E, false);
    const auto *refusal = session.LastAction(pixel::NativeCaller::Input);
    Require(refusal && refusal->Rejection == pixel::api::Reason::InsufficientItems, "unfunded emitter was not refused");
    const auto verifyLooseBlock = [&] {
        Require(renderer, "production drop renderer missing");
        const auto drawList = renderer->PublishedFrame().ItemDraws;
        const auto drop = std::ranges::find(drawList, true, &ItemDraw::Block);
        const auto &drops = session.GetDroppedItems();
        Require(std::ranges::count(drawList, true, &ItemDraw::Block) == 1
                && std::ranges::count_if(drops, &pixel::items::DroppedItem::IsResource) == 1,
                "one right click must produce one resource and draw one pickup block");
        Require(drops.back().Velocity[1] < 0, "mined block was not rising");
        app.Engine->GetRHI()->WaitIdle();
        const auto &scene = renderer->SceneColor(app.Engine->GetFrameState().Token.Slot);
        const auto x = uint32_t(drop->CenterRadius[0]), y = uint32_t(drop->CenterRadius[1]);
        Require(x < scene.Desc.Width && y < scene.Desc.Height, "mined block draw was outside the framebuffer");
        const auto pixels = ReadColor(scene);
        const auto offset = (size_t(y) * scene.Desc.Width + x) * 4;
        for (size_t channel = 0; channel < 3; ++channel)
            Require(std::abs(int(pixels[offset + channel]) - int(std::lround(drop->Color[channel] * 255))) <= 2,
                    "loose block color did not survive GPU composition");
    };
    for (int depth = 0; depth <= 2; ++depth)
        for (int64_t x = 516; x < 530; ++x) {
            click(x, surface + depth, GLFW_MOUSE_BUTTON_RIGHT);
            const auto *mined = session.LastAction(pixel::NativeCaller::Input);
            const auto dropped = mined && mined->Applied() ? std::get<pixel::api::MaterialResult>(mined->Result).Dropped : std::nullopt;
            Require(dropped && dropped->Quantity == 1,
                    "garden excavation did not release a resource drop");
            if (depth == 0 && x == 516)
                verifyLooseBlock();
        }
    walk(517);
    walk(528);
    tap(GLFW_KEY_TAB);
    Require(ui.IsExpanded() && !ui.Read().GuideOpen, "opening the inventory did not dismiss the guide");
    tap(GLFW_KEY_TAB);
    Require(!ui.IsExpanded() && !ui.Read().GuideOpen, "closing the inventory unexpectedly reopened the guide");
    tap(GLFW_KEY_E);
    Require(!session.GetDevices().Snapshot().empty(), "emitter was not built with the guide closed");
    tap(GLFW_KEY_G);
    click(pixel::GardenDeviceX, surface - 2, GLFW_MOUSE_BUTTON_RIGHT, GLFW_MOD_CONTROL);
    Require(ui.Read().Fuel == 8, "eight mined coal did not reach the emitter");
    click(pixel::GardenDeviceX, surface - 2, GLFW_MOUSE_BUTTON_RIGHT);
    for (unsigned i = 0; i < 210 && ui.Read().HomeGrowth < pixel::GardenMatureSteps; ++i) frames(1);
    frames(4);
    Require(ui.Read().HomeGrowth == pixel::GardenMatureSteps && ui.Read().Fuel < 8, "home bed did not bloom using coal");
    captureGuide("guide-bloom.ppm");
    Require(renderer, "production garden renderer missing");
    const auto frame = renderer->PublishedFrame();
    const auto bloom = std::find_if(frame.GardenDraws.begin(), frame.GardenDraws.end(), [](const auto &part) {
        return part.Object == GardenObject::HomePlant && part.Color[0] > .9f;
    });
    Require(bloom != frame.GardenDraws.end(), "ripe flower missing from the native render frame");
    app.Engine->GetRHI()->WaitIdle();
    const auto &scene = renderer->SceneColor(app.Engine->GetFrameState().Token.Slot);
    const auto image = ReadColor(scene);
    const auto bx = uint32_t(bloom->CenterRadius[0]), by = uint32_t(bloom->CenterRadius[1]);
    Require(bx < scene.Desc.Width && by < scene.Desc.Height && image[(size_t(by) * scene.Desc.Width + bx) * 4] > 240,
            "home bloom missing from GPU readback");
    std::cout << "Mined 4 stone, 2 copper, 8 coal. Built, supplied and ran emitter. Home growth " << ui.Read().HomeGrowth
              << "/180, fuel " << ui.Read().Fuel << ". Native bloom readback at " << bx << ',' << by << ". Temporary progress ends on exit.\n";
    app.Shutdown();
}

void ForceGardenGameplayGpu(bool aid = false) {
    // This fixture measures the rendered effect of guaranteed aid. The normal
    // PseudoLLM may legitimately choose NoAction and is covered separately.
    std::unique_ptr<pixel::llm::LLM> model;
    if (aid) model = std::make_unique<pixel::llm::FakeModel>();
    auto game = std::make_unique<PixelGame>(false, std::move(model));
    auto *input = game.get();
    input->SetControlMode(PixelGame::ControlMode::DebugCamera);
    input->GetPresentation().WindVisual.Mode = WindVisualMode::Off;
    PixelRender *policy = nullptr;
    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto result = std::make_unique<PixelRender>(rhi, pixel::GamePresentation::MakeTextures(), input->CreateFramePublisher());
        policy = result.get();
        return result;
    };
    PixelSmokeApplication app(std::move(game));
    app.Engine->SetRender(std::move(setup));
    app.Initialize();
    app.Begin();
    auto &session = input->GetSession();
    Require(session.Control(pixel::NativeCaller::Driver, pixel::api::CreateForceGarden{}).Succeeded(), "GPU garden creation failed");
    Draw(app);
    const auto surface = input->GetPresentation().PublishedGameplay()->Garden->State.SurfaceY;
    int width, height;
    app.Engine->GetPlatform()->GetFramebufferSize(width, height);
    auto view = input->GetView();
    const auto scale = uint32_t(std::max(1, std::min(width / 100, height / 40)));
    view.CellSizePixels = {float(scale), float(scale)};
    view.WorldOriginCells = {460, surface - 20};
    view.OriginPixels = {};
    input->SetView(view);
    const auto verifyGarden = [&](const char *name, bool mature) {
        const auto token = Draw(app);
        app.Engine->GetRHI()->WaitIdle();
        const auto frame = policy->PublishedFrame();
        const auto &gameplay = input->GetPresentation().PublishedGameplay();
        Require(gameplay && gameplay->Garden && gameplay->Stamp == session.CurrentCommit(),
                "garden geometry and UI were not published from the committed scene");
        Require(frame.GardenDraws.size() == (mature ? 11 : 9), "garden crystal or plant geometry is missing");
        const auto &scene = policy->SceneColor(token.Slot);
        const auto pixels = ReadColor(scene);
        for (const auto object : {GardenObject::Crystal, GardenObject::WildPlant, GardenObject::HomePlant}) {
            const auto part = std::find_if(frame.GardenDraws.rbegin(), frame.GardenDraws.rend(),
                [&](const auto &draw) { return draw.Object == object; });
            Require(part != frame.GardenDraws.rend(), "garden object has no visible geometry");
            const auto x = uint32_t(part->CenterRadius[0]), y = uint32_t(part->CenterRadius[1]);
            Require(x < scene.Desc.Width && y < scene.Desc.Height, "garden readback point is outside viewport");
            for (size_t c = 0; c < 4; ++c)
                Require(std::abs(int(pixels[(size_t(y) * scene.Desc.Width + x) * 4 + c]) - int(std::lround(part->Color[c] * 255))) <= 1,
                        "GPU garden geometry did not survive scene composition");
        }
        if (const char *directory = std::getenv("PIXEL_GARDEN_CAPTURE_DIR")) {
            std::filesystem::create_directories(directory);
            std::ofstream file(std::filesystem::path(directory) / name, std::ios::binary);
            file << "P6\n" << scene.Desc.Width << ' ' << scene.Desc.Height << "\n255\n";
            for (size_t i = 0; i < pixels.size(); i += 4)
                for (size_t c = 0; c < 3; ++c) {
                    const float linear = pixels[i + c] / 255.f;
                    file.put(char(uint8_t(std::lround(255 * (linear <= .0031308f ? 12.92f * linear
                        : 1.055f * std::pow(linear, 1.f / 2.4f) - .055f)))));
                }
        }
    };
    for (int slot = 0; slot < 4; ++slot) verifyGarden("garden-seedlings.ppm", false);
    pixel::testing::SessionAccess::GivePlayerItems(session, {{pixel::items::ItemId::Stone, 4},
        {pixel::items::ItemId::CopperOre, 2}, {pixel::items::ItemId::Coal, 8}});
    Require(pixel::testing::SessionAccess::ExecuteAndStep(session, pixel::NativeCaller::Driver, pixel::api::PlaceDevice{{pixel::GardenDeviceX, surface - 2}}).Applied(),
            "GPU garden emitter construction failed");
    auto device = session.GetDevices().Snapshot().front();
    if (aid) {
        Require(bool(session.ApplyProcess(pixel::NativeCaller::Driver, pixel::GardenAidProgram())), "GPU aid program apply failed");
        const pixel::api::Rect scope{{device.X - 16, device.Y - 16}, 34, 34};
        Require(input->GetWorldWill().Request({scope, {device.X, device.Y}, device.Ref.Id}).Status == pixel::will::RequestStatus::Accepted,
            "GPU home prayer rejected");
        Require(session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{false}).Succeeded(), "GPU aid resume failed");
        for (int attempt = 0; attempt < 100 && input->GetWorldWill().Results().empty(); ++attempt) {
            Draw(app);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        Require(!input->GetWorldWill().Results().empty() && input->GetWorldWill().Results().back().State == pixel::will::DecisionState::Applied,
            "GPU offline prayer did not apply");
        Require(session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{true}).Succeeded(), "GPU aid pause failed");
    } else {
        Require(pixel::testing::SessionAccess::ExecuteAndStep(session, pixel::NativeCaller::Driver, pixel::api::SupplyDevice{device.Ref, 8}).Applied(), "GPU garden coal supply failed");
        device = session.GetDevices().Snapshot().front();
        Require(pixel::testing::SessionAccess::ExecuteAndStep(session, pixel::NativeCaller::Driver, pixel::api::SetDeviceEnabled{device.Ref, true}).Applied(), "GPU garden enable failed");
    }
    for (uint32_t step = 0; step < pixel::GardenMatureSteps; ++step) {
        session.BeginFrame();
        Require(session.Control(pixel::NativeCaller::Driver, pixel::api::StepSimulation{}).Succeeded(), "GPU garden step rejected");
        session.Tick(1.f / 60, {});
    }
    for (int slot = 0; slot < 4; ++slot) verifyGarden("garden-mature.ppm", true);
    const auto matureState = input->GetPresentation().PublishedGameplay()->Garden->State;
    Require(matureState.WildGrowth == pixel::GardenMatureSteps && matureState.HomeGrowth == pixel::GardenMatureSteps,
            "GPU mature geometry did not reflect successful ecology steps");
    input->GetPresentation().ToggleFieldView();
    const auto fieldToken = Draw(app);
    app.Engine->GetRHI()->WaitIdle();
    Require(policy->PublishedFrame().GardenDraws.empty() &&
            input->GetPresentation().PublishedGameplay()->Garden->State == matureState,
            "F1 must hide garden geometry and preserve ecology");
    VerifyColor(policy->PublishedFrame(), policy->SceneColor(fieldToken.Slot));
    input->GetPresentation().ToggleFieldView();
    verifyGarden("garden-restored.ppm", true);
    app.Shutdown();
    std::cout << "Garden GPU passed: crystal/seedlings/mature blooms, " << (aid ? "offline aid without device fuel" : "real mining and fuel")
              << ", three object readbacks, frame slots and F1 isolation\n";
}

void BasicWorldGameplay() {
    auto game = std::make_unique<PixelGame>(false);
    auto *input = game.get();
    input->GetPresentation().WindVisual.Mode = WindVisualMode::Off;
    PixelRender *policy = nullptr;
    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto result = std::make_unique<PixelRender>(rhi, pixel::GamePresentation::MakeTextures(), input->CreateFramePublisher());
        policy = result.get();
        return result;
    };
    PixelSmokeApplication app(std::move(game));
    app.Engine->SetRender(std::move(setup));
    auto &engine = *app.Engine;
    app.Initialize();
    app.Begin();
    auto &world = pixel::testing::SessionAccess::World(input->GetSession());
    VerifyDefaultWorldField(world);
    const auto supplySoil = [&] {
        auto &session = input->GetSession();
        auto &inventory = pixel::testing::SessionAccess::Inventory(session);
        const std::array stock{pixel::items::ItemAmount{pixel::items::ItemId::Soil, 64}};
        Require(inventory.Add(inventory.Reference(session.PlayerInventory()), stock) == pixel::items::Result::Applied,
                "GPU click fixture could not supply soil");
    };
    supplySoil();
    Require(!input->GetSession().IsPaused(), "application must start with a running session");
    const auto initialWind = world.WindDiagnostics().GetCoarse().Sample(512.5f, 200.5f);
    std::vector<uint32_t> expectedCells(Grid2D::CellCount);
    std::fill(expectedCells.begin() + 512 * Grid2D::Width, expectedCells.end(), 1);
    size_t gameplayFrame = 0;
    auto verify = [&] {
        ++gameplayFrame;
        const auto token = Draw(app);
        engine.GetRHI()->WaitIdle();
        CheckPublishedRegion(policy->PublishedFrame(), expectedCells);
        try {
            VerifyPublishedColor({expectedCells, input->GetView(), input->GetPresentation().Post}, policy->PublishedFrame(), policy->WorldColor(token.Slot), pixel::GamePresentation::MakeTextures());
            VerifyPublishedColor({expectedCells, input->GetView(), input->GetPresentation().Post, GridDisplayMode::Materials, ExpectedCharacter(*input)}, policy->PublishedFrame(),
                                 policy->SceneColor(token.Slot), pixel::GamePresentation::MakeTextures(), true);
        } catch (const std::runtime_error &error) {
            throw std::runtime_error("basic world readback frame " + std::to_string(gameplayFrame) + " " + error.what());
        }
    };
    verify(); // GPU readback includes the two solid-colour character rectangles.
    // Reproduce a queued click sampled before a resize: FrameBegin has already
    // refreshed the current viewport, but this event retains its own dimensions.
    auto &session = input->GetSession();
    int currentWidth, currentHeight;
    engine.GetPlatform()->GetFramebufferSize(currentWidth, currentHeight);
    constexpr pixel::api::Cell targetCell{512, 507};
    for (int delta : {-320, 320}) {
        MousePointerState pointer;
        pointer.FramebufferSize = {currentWidth + delta, currentHeight + delta};
        pointer.WindowSize = {pointer.FramebufferSize[0] / 2, pointer.FramebufferSize[1] / 2};
        const auto centre = input->GetCamera().GetWorldPosition().RelativeCellsTo({});
        const auto scale = input->GetView().CellSizePixels;
        const std::array<double, 2> target{targetCell.X + .5, targetCell.Y + .5};
        for (size_t axis = 0; axis < 2; ++axis) {
            const double oldOrigin = std::round(centre[axis] * scale[axis] - pointer.FramebufferSize[axis] / 2.0);
            pointer.Position[axis] = (target[axis] * scale[axis] - oldOrigin) * pointer.WindowSize[axis] / pointer.FramebufferSize[axis];
        }
        const auto usingCurrentView = PickGridCell(input->GetView(), pointer.Position, pointer.WindowSize, pointer.FramebufferSize);
        Require(usingCurrentView && *usingCurrentView != std::array{targetCell.X, targetCell.Y},
                "resize fixture must distinguish current and event viewports");
        Require(world.PlaceDirt(targetCell.X, targetCell.Y), "could not seed dirt at the event viewport target");
        input->OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_RIGHT, ButtonAction::ACTION_PRESS, 0, pointer);
        const auto *queued = session.LastAction(pixel::NativeCaller::Input);
        Require(queued && queued->Queued() && world.GetCell(targetCell.X, targetCell.Y).Type == pixel::CellTypes::Dirt,
                "queued mining changed terrain before simulation");
        const auto removalKey = queued->Key;
        pixel::testing::SessionAccess::FinishQueuedChanges(session);
        const auto removed = session.FindAction(removalKey);
        Require(removed && removed->Applied() && std::get<pixel::api::MaterialResult>(removed->Result).Target == targetCell,
                "queued click used current viewport instead of event viewport after resize");
        Require(world.GetCell(targetCell.X, targetCell.Y).Type == pixel::CellTypes::Empty,
                "queued removal after resize missed original cell");
        pointer.FramebufferSize = {-1, 0};
        input->OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_RIGHT, ButtonAction::ACTION_PRESS, 0, pointer);
        Require(session.LastAction(pixel::NativeCaller::Input)->Key == removalKey,
                "invalid framebuffer dimensions queued a mining action");
    }
    verify(); // No accidental edits at the displaced coordinates.

    const auto initialCamera = input->GetCamera().GetWorldPosition().RelativeCellsTo({});
    for (int quarterPixel = 1; quarterPixel <= 4; ++quarterPixel) {
        pixel::testing::SessionAccess::SetPlayerPosition(input->GetSession(), pixel::WorldPosition::FromCells(511 + quarterPixel / 64.f, 508 + quarterPixel / 64.f));
        verify(); // Each quarter-pixel shift must produce the expected edge coverage.
        const auto sprite = policy->PublishedFrame().Character;
        Require(sprite && std::abs(sprite->Bounds[0] - ExpectedCharacter(*input)->Bounds[0]) < 1e-6,
                "subpixel position was quantized during publication");
        Require(input->GetCamera().GetWorldPosition().RelativeCellsTo({}) == initialCamera, "render-only fixture changed camera");
    }
    const auto unscaledView = input->GetView();
    for (uint32_t scale : {1u, 8u, 32u}) {
        auto clipped = unscaledView;
        clipped.CellSizePixels = {float(scale), float(scale)};
        clipped.OriginPixels = {int32_t(511 * scale + 1), int32_t(508 * scale + 1)};
        clipped.WorldOriginCells = {};
        input->SetView(clipped);
        pixel::testing::SessionAccess::SetPlayerPosition(input->GetSession(), pixel::WorldPosition::FromCells(511.0625f, 508.0625f));
        verify(); // Fractional rectangle clipped by the viewport, including minimum zoom.
    }
    input->SetView(unscaledView);
    pixel::testing::SessionAccess::SetPlayerPosition(input->GetSession(), pixel::WorldPosition::FromCells(511, 508));

    Require(input->GetControlMode() == PixelGame::ControlMode::Standard, "default mode must control the character");
    input->GetSession().Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{false});
    const auto playerX = pixel::CentimetersToCells(input->GetSession().GetPlayer()->X);
    const auto camera = input->GetView().OriginPixels;
    input->OnKeyEvent(Key::KEY_D, 0, ButtonAction::ACTION_PRESS, Mod{});
    input->Tick(0.125f);
    Require(pixel::CentimetersToCells(input->GetSession().GetPlayer()->X) > playerX && input->GetView().OriginPixels[0] > camera[0], "standard mode must move and follow player");
    const double targetX = pixel::CentimetersToCells(input->GetSession().GetPlayer()->X) + pixel::Body::WidthCells / 2;
    Require(input->GetCamera().GetWorldPosition().RelativeCellsTo({})[0] < targetX, "camera must approach player gradually instead of snapping");
    Require(std::abs(input->GetCamera().GetWorldPosition().RelativeCellsTo({})[0] - (playerX + 1 + (targetX - playerX - 1) * (1 - std::exp(-1.0)))) < 1e-4,
            "camera must follow distance-proportional speed");
    input->OnKeyEvent(Key::KEY_F3, 0, ButtonAction::ACTION_PRESS, Mod{});
    const auto debugX = pixel::CentimetersToCells(input->GetSession().GetPlayer()->X);
    const auto debugCamera = input->GetView().OriginPixels;
    engine.GetPlatform()->OnKeyButtonCallback(GLFW_KEY_D, 0, GLFW_REPEAT, 0);
    engine.GetInput()->Dispatch();
    input->Tick(0.125f);
    Require(pixel::CentimetersToCells(input->GetSession().GetPlayer()->X) == debugX && input->GetView().OriginPixels == debugCamera, "switch must clear held input");
    input->OnKeyEvent(Key::KEY_D, 0, ButtonAction::ACTION_PRESS, Mod{});
    input->Tick(0.125f);
    Require(pixel::CentimetersToCells(input->GetSession().GetPlayer()->X) == debugX && input->GetView().OriginPixels[0] > debugCamera[0], "debug mode must move camera only");
    input->OnKeyEvent(Key::KEY_F3, 0, ButtonAction::ACTION_REPEAT, Mod{});
    Require(input->GetControlMode() == PixelGame::ControlMode::DebugCamera, "F3 repeat toggled mode");
    const auto beforeReturn = input->GetCamera().GetWorldPosition().RelativeCellsTo({});
    input->OnKeyEvent(Key::KEY_F3, 0, ButtonAction::ACTION_PRESS, Mod{});
    Require(input->GetCamera().GetWorldPosition().RelativeCellsTo({}) == beforeReturn, "return to standard must not snap camera");
    input->Tick(0.125f);
    Require(std::abs(input->GetCamera().GetWorldPosition().RelativeCellsTo({})[0] -
                     (beforeReturn[0] + (pixel::CentimetersToCells(input->GetSession().GetPlayer()->X) + 1 - beforeReturn[0]) * (1 - std::exp(-1.0)))) < 1e-4,
            "return from debug must smoothly approach player from current camera position");
    engine.GetPlatform()->OnKeyButtonCallback(GLFW_KEY_D, 0, GLFW_REPEAT, 0);
    engine.GetInput()->Dispatch();
    input->Tick(0.125f);
    Require(pixel::CentimetersToCells(input->GetSession().GetPlayer()->X) == debugX, "return to standard retained movement after repeat");
    // UI capture and focus loss use this same clear hook. A held key must not
    // become a new press when repeat events resume after the clear.
    for (const auto mode : {PixelGame::ControlMode::Standard, PixelGame::ControlMode::DebugCamera}) {
        input->SetControlMode(mode);
        for (const int key : {GLFW_KEY_W, GLFW_KEY_A, GLFW_KEY_S, GLFW_KEY_D}) {
            engine.GetPlatform()->OnKeyButtonCallback(key, 0, GLFW_PRESS, 0);
            engine.GetInput()->Dispatch();
            input->ClearInputState();
            const auto clearedX = pixel::CentimetersToCells(input->GetSession().GetPlayer()->X);
            const auto clearedCamera = input->GetView().OriginPixels;
            engine.GetPlatform()->OnKeyButtonCallback(key, 0, GLFW_REPEAT, 0);
            engine.GetInput()->Dispatch();
            input->Tick(0.125f);
            Require(pixel::CentimetersToCells(input->GetSession().GetPlayer()->X) == clearedX && (mode == PixelGame::ControlMode::Standard || input->GetView().OriginPixels == clearedCamera),
                    "repeat reactivated movement after input clear");
            engine.GetPlatform()->OnKeyButtonCallback(key, 0, GLFW_RELEASE, 0);
            engine.GetInput()->Dispatch();
        }
        const auto beforePressX = pixel::CentimetersToCells(input->GetSession().GetPlayer()->X);
        const auto beforePressCamera = input->GetView().OriginPixels;
        engine.GetPlatform()->OnKeyButtonCallback(GLFW_KEY_D, 0, GLFW_PRESS, 0);
        engine.GetPlatform()->OnKeyButtonCallback(GLFW_KEY_D, 0, GLFW_REPEAT, 0);
        engine.GetInput()->Dispatch();
        input->Tick(0.125f);
        Require(mode == PixelGame::ControlMode::Standard ? pixel::CentimetersToCells(input->GetSession().GetPlayer()->X) > beforePressX
                                                         : input->GetView().OriginPixels[0] > beforePressCamera[0],
                "fresh press followed by repeat must preserve movement");
        engine.GetPlatform()->OnKeyButtonCallback(GLFW_KEY_D, 0, GLFW_RELEASE, 0);
        engine.GetInput()->Dispatch();
        const auto releasedX = pixel::CentimetersToCells(input->GetSession().GetPlayer()->X);
        const auto releasedCamera = input->GetView().OriginPixels;
        input->Tick(0.125f);
        Require(pixel::CentimetersToCells(input->GetSession().GetPlayer()->X) == releasedX && (mode == PixelGame::ControlMode::Standard || input->GetView().OriginPixels == releasedCamera),
                "release must stop movement");
    }
    input->SetControlMode(PixelGame::ControlMode::Standard);
    input->OnKeyEvent(Key::KEY_SPACE, 0, ButtonAction::ACTION_PRESS, Mod{});
    input->Tick(1.f / 60);
    Require(pixel::CentimetersToCells(input->GetSession().GetPlayer()->Y) < 508, "standard Space must jump");
    verify();
    input->SetControlMode(PixelGame::ControlMode::DebugCamera);
    pixel::testing::SessionAccess::SetPlayerPosition(input->GetSession(), pixel::WorldPosition::FromCells(530, 508)); // Leave the legacy editing fixtures unobstructed.
    // Exercise the real default field: empty sky must not disturb the terrain.
    for (int i = 0; i < 5; ++i)
        input->Tick(1.f / 60);
    verify();
    // Explicitly enable coarse wind for the dynamic-wind GPU fixture.
    world.ConfigureWind(424);
    const auto originalView = input->GetView();
    {
        auto view = input->GetView();
        const auto scale = int32_t(view.CellSizePixels[0]);
        view.OriginPixels = {500 * scale, 190 * scale};
        view.WorldOriginCells = {};
        input->SetView(view);
    }
    const auto oldWind = world.WindDiagnostics().GetCoarse().Sample(512.5f, 200.5f);
    world.PlaceDirt(512, 200);
    input->Tick(1.f / 60);
    const uint32_t windRow = world.GetCell(513, 200).Type == pixel::CellTypes::Dirt ? 200 : 201;
    Require(world.GetCell(512, 200).Type == pixel::CellTypes::Empty && world.GetCell(513, windRow).Type == pixel::CellTypes::Dirt,
            "default wind did not move an upper-sky block to the right");
    Require(world.WindDiagnostics().GetCoarse().Sample(512.5f, 200.5f) != oldWind, "default wind did not evolve");
    expectedCells[windRow * Grid2D::Width + 513] = 1;
    verify();
    world.RemoveDirt(513, windRow);
    expectedCells[windRow * Grid2D::Width + 513] = 0;
    {
        auto view = input->GetView();
        view = originalView;
        input->SetView(view);
    }
    auto *platform = engine.GetPlatform();
    auto moveCursorToCell = [&](uint32_t x, uint32_t y) {
        int ww = 0, wh = 0, fw = 0, fh = 0;
        glfwGetWindowSize(platform->GetWindows(), &ww, &wh);
        platform->GetFramebufferSize(fw, fh);
        const double px = (x + .5) * input->GetView().CellSizePixels[0] - input->GetView().OriginPixels[0];
        const double py = (y + .5) * input->GetView().CellSizePixels[1] - input->GetView().OriginPixels[1];
        Require(px >= 0 && py >= 0 && px < fw && py < fh, "test clicked a non-visible cell");
        MovePixelSmokeCursor(*platform, px * ww / fw, py * wh / fh, "world");
    };
    auto queueClick = [&](uint32_t x, uint32_t y, int button) {
        moveCursorToCell(x, y);
        platform->OnButtonCallback(button, GLFW_PRESS, GLFW_MOD_SHIFT);
        platform->OnButtonCallback(button, GLFW_RELEASE, 0);
    };
    auto clickCell = [&](uint32_t x, uint32_t y, int button) {
        queueClick(x, y, button);
        engine.GetInput()->Dispatch();
        pixel::testing::SessionAccess::FinishQueuedChanges(input->GetSession());
    };
    // Multiple clicks and later cursor motion may arrive in one PollEvents batch.
    Require(world.PlaceDirt(512, 511) && world.PlaceDirt(516, 511) && world.PlaceDirt(520, 511),
            "could not seed the two batched mining targets and the later cursor target");
    expectedCells[511 * Grid2D::Width + 512] = expectedCells[511 * Grid2D::Width + 516] = expectedCells[511 * Grid2D::Width + 520] = 1;
    verify();
    queueClick(512, 511, GLFW_MOUSE_BUTTON_RIGHT);
    queueClick(516, 511, GLFW_MOUSE_BUTTON_RIGHT);
    moveCursorToCell(520, 511);
    engine.GetInput()->Dispatch();
    pixel::testing::SessionAccess::FinishQueuedChanges(input->GetSession());
    Require(world.GetCell(512, 511).Type == pixel::CellTypes::Empty && world.GetCell(516, 511).Type == pixel::CellTypes::Empty
                && world.GetCell(520, 511).Type == pixel::CellTypes::Dirt,
            "batched removals used the later cursor position");
    expectedCells[511 * Grid2D::Width + 512] = expectedCells[511 * Grid2D::Width + 516] = 0;
    verify();
    Require(world.RemoveDirt(520, 511), "the later cursor target did not survive the input batch");
    expectedCells[511 * Grid2D::Width + 520] = 0;
    // The scene-only render policy has no inventory publisher. Project the
    // same committed snapshot that production inventory rendering would use.
    const auto &gameplay = input->GetPresentation().PublishedGameplay();
    Require(gameplay.has_value(), "the block placement fixture is missing its committed gameplay snapshot");
    input->GetUI().Publish(&*gameplay, session.PlayerInventory(), nullptr);
    // Left click with a block places it beside the player on the aimed side.
    input->OnKeyEvent(Key::KEY_1, 0, ButtonAction::ACTION_PRESS, Mod{});
    Require(input->GetUI().HeldItem() == pixel::items::ItemRef{pixel::items::ItemId::Soil},
            "the block placement fixture must hold published soil");
    pixel::testing::SessionAccess::SetPlayerPosition(session, pixel::WorldPosition::FromCells(513, 506));
    clickCell(512, 508, GLFW_MOUSE_BUTTON_LEFT);
    const auto *placement = session.LastAction(pixel::NativeCaller::Input);
    Require(placement && placement->Applied()
                && std::get<pixel::api::MaterialResult>(placement->Result).Target == pixel::api::Cell{512, 508},
            "left click did not place the held soil beside the player");
    Require(world.GetCell(512, 509).Type == pixel::CellTypes::Dirt && world.GetCell(512, 507).Type == pixel::CellTypes::Empty,
            "queued held block did not fall one cell before presentation");
    pixel::testing::SessionAccess::SetPlayerPosition(session, pixel::WorldPosition::FromCells(530, 508));
    expectedCells[509 * Grid2D::Width + 512] = 1;
    verify();
    for (int i = 0; i < 5; ++i)
        input->Tick(1.f / 60);
    expectedCells[509 * Grid2D::Width + 512] = 0;
    expectedCells[511 * Grid2D::Width + 512] = 1;
    verify();
    clickCell(512, 512, GLFW_MOUSE_BUTTON_RIGHT);
    Require(input->GetSession().LastAction(pixel::NativeCaller::Input)->Applied(), "right click did not remove dirt");
    input->Tick(1.f / 60);
    expectedCells[511 * Grid2D::Width + 512] = 0;
    verify();
    // Zoom and pan, then verify the event-to-cell mapping on the actual HiDPI window.
    const auto cameraBeforeZoom = input->GetCamera().GetWorldPosition().RelativeCellsTo({});
    input->OnKeyEvent(Key::KEY_EQUAL, 0, ButtonAction::ACTION_PRESS, Mod{});
    Require(input->GetCamera().GetWorldPosition().RelativeCellsTo({}) == cameraBeforeZoom, "zoom changed camera world centre");
    {
        auto view = input->GetView();
        view.OriginPixels[0] += 16;
        input->SetView(view);
    }
    {
        auto view = input->GetView();
        view.OriginPixels[1] -= 16;
        input->SetView(view);
    }
    Require(world.PlaceDirt(514, 511), "could not seed the zoomed mining target");
    expectedCells[511 * Grid2D::Width + 514] = 1;
    verify();
    clickCell(514, 511, GLFW_MOUSE_BUTTON_RIGHT);
    const auto *zoomedMining = session.LastAction(pixel::NativeCaller::Input);
    Require(zoomedMining && zoomedMining->Applied()
                && std::get<pixel::api::MaterialResult>(zoomedMining->Result).Target == pixel::api::Cell{514, 511},
            "native click after zoom and pan missed the mining target");
    expectedCells[511 * Grid2D::Width + 514] = 0;
    verify();
    world.FillForceDirection({0, 0});
    world.AddWindImpulse(512, 200, 64, {0, -120});
    input->OnKeyEvent(Key::KEY_R, 0, ButtonAction::ACTION_PRESS, Mod{});
    Require(!input->GetSession().IsPaused(), "reset must start a running session");
    supplySoil();
    input->GetSession().Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{false});
    VerifyDefaultWorldField(world);
    Require(input->GetSession().GetPlayer() && pixel::CentimetersToCells(input->GetSession().GetPlayer()->X) == 511 && pixel::CentimetersToCells(input->GetSession().GetPlayer()->Y) == 508, "R must reset player");
    pixel::testing::SessionAccess::SetPlayerPosition(input->GetSession(), pixel::WorldPosition::FromCells(530, 508));
    Require(world.WindDiagnostics().GetCoarse().Sample(512.5f, 200.5f) == initialWind, "R reset retained wind time or impulse state");
    verify();
    // A block at height 599 must cross the entire stable sky band vertically.
    world.PlaceDirt(520, 424);
    for (int i = 0; i < 87; ++i)
        input->Tick(1.f / 60);
    expectedCells[511 * Grid2D::Width + 520] = 1;
    verify();
    input->Tick(1.f / 60);
    verify();
    world.RemoveDirt(520, 511);
    expectedCells[511 * Grid2D::Width + 520] = 0;
    // Follow a spatial field that turns right, then up, then holds still.
    world.SetForceDirection(512, 508, {1, 0});
    world.SetForceDirection(513, 508, {0, -1});
    world.SetForceDirection(513, 507, {0, 0});
    Require(world.PlaceDirt(512, 508), "could not seed the force-field path");
    input->Tick(1.f / 60);
    expectedCells[508 * Grid2D::Width + 513] = 1;
    verify();
    input->Tick(1.f / 60);
    expectedCells[508 * Grid2D::Width + 513] = 0;
    expectedCells[507 * Grid2D::Width + 513] = 1;
    verify();
    input->Tick(1.f / 60);
    verify();
    Require(world.GetCell(512, 508).Force == pixel::ForceDirection{1, 0} && world.GetCell(513, 508).Force == pixel::ForceDirection{0, -1}, "moving material changed the spatial field");
    clickCell(513, 507, GLFW_MOUSE_BUTTON_RIGHT);
    expectedCells[507 * Grid2D::Width + 513] = 0;
    verify();
    Require(world.GetCell(513, 507).Force == pixel::ForceDirection{0, 0}, "mouse removal cleared the force field");
    app.Shutdown();

    std::cout << "Basic world GPU gameplay passed: terrain, clicks, falling/stacking, HiDPI zoom/pan, reset, force-field turns and dynamic upper-sky wind\n";
}
std::vector<uint32_t> ExpectedFieldColors(const pixel::World &world) {
    // Independent oracle: use the base force and wind directly, not the
    // presentation converter or its shared simulation sampling helper.
    std::vector<uint32_t> colors(Grid2D::CellCount);
    for (uint32_t y = 0; y < Grid2D::Height; ++y)
        for (uint32_t x = 0; x < Grid2D::Width; ++x) {
            const auto base = world.GetCell(x, y).Force;
            const auto wind = world.WindDiagnostics().GetCoarse().Sample(float(x) + 0.5f, float(y) + 0.5f);
            const double vx = float(base.X) * 60 + wind.X, vy = float(base.Y) * 60 + wind.Y;
            const double length = std::sqrt(vx * vx + vy * vy);
            const auto r = uint32_t(std::lround(255 * (length == 0 ? 0.5 : (vx / length + 1) / 2)));
            const auto g = uint32_t(std::lround(255 * (length == 0 ? 0.5 : (vy / length + 1) / 2)));
            colors[size_t(y) * Grid2D::Width + x] = r | (g << 8) | (128 << 16);
        }
    return colors;
}

void ForceFieldDebugGameplay() {
    auto game = std::make_unique<PixelGame>(false);
    auto *input = game.get();
    input->GetPresentation().WindVisual.Mode = WindVisualMode::Off;
    PixelRender *policy = nullptr;
    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto result = std::make_unique<PixelRender>(rhi, pixel::GamePresentation::MakeTextures(), input->CreateFramePublisher());
        policy = result.get();
        return result;
    };
    PixelSmokeApplication app(std::move(game));
    app.Engine->SetRender(std::move(setup));
    auto &engine = *app.Engine;
    app.Initialize();
    app.Begin();
    auto &world = pixel::testing::SessionAccess::World(input->GetSession());
    world.DisableWind();
    constexpr std::array<pixel::ForceDirection, 9> directions{{{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {-1, -1}, {1, 1}, {-1, 1}, {1, -1}}};
    constexpr std::array<uint32_t, 9> colors{0x808080, 0x8080FF, 0x808000, 0x80FF80, 0x800080, 0x802525, 0x80DADA, 0x80DA25, 0x8025DA};
    std::vector<uint32_t> expected(Grid2D::CellCount);
    for (uint32_t y = 0; y < Grid2D::Height; ++y)
        for (uint32_t x = 0; x < Grid2D::Width; ++x) {
            const auto stripe = (x / 8) % directions.size();
            world.SetForceDirection(x, y, directions[stripe]);
            expected[size_t(y) * Grid2D::Width + x] = colors[stripe];
        }
    const auto initial = CopyWorldCells(world);
    auto press = [&](Key key) { input->OnKeyEvent(key, 0, ButtonAction::ACTION_PRESS, Mod{}); };
    input->OnKeyEvent(Key::KEY_F1, 0, ButtonAction::ACTION_REPEAT, Mod{});
    input->OnKeyEvent(Key::KEY_F1, 0, ButtonAction::ACTION_RELEASE, Mod{});
    Require(input->GetPresentation().DisplayMode == GridDisplayMode::Materials, "F1 repeat/release changed the display mode");
    press(Key::KEY_T);
    press(Key::KEY_F1);
    size_t debugFrame = 0;
    auto verifyField = [&](int tolerance = 0) {
        ++debugFrame;
        const auto token = Draw(app);
        engine.GetRHI()->WaitIdle();
        const auto frame = policy->PublishedFrame();
        Require(frame.DisplayMode == GridDisplayMode::ForceField && frame.Post.Values == PostProcessParameters{}.Values, "debug frame mode/tint is wrong");
        CheckPublishedRegion(frame, expected, tolerance);
        VerifyPublishedColor({expected, input->GetView(), {}, GridDisplayMode::ForceField}, policy->PublishedFrame(), policy->SceneColor(token.Slot));
        return token;
    };
    for (int page = 0; page < int(Grid2D::PageCount); ++page) {
        {
            auto view = input->GetView();
            view.OriginPixels = {-8, (page * int(Grid2D::PageHeight) - 2) * int32_t(view.CellSizePixels[1])};
            view.WorldOriginCells = {};
            input->SetView(view);
        }
        verifyField(); // Includes page seams, outside-world pixels, air and dirt.
    }
    press(Key::KEY_MINUS);
    verifyField();
    Require(initial == CopyWorldCells(world), "debug view changed simulation state");
    press(Key::KEY_F1);
    const auto materialToken = Draw(app);
    engine.GetRHI()->WaitIdle();
    Require(policy->PublishedFrame().DisplayMode == GridDisplayMode::Materials
                && policy->PublishedFrame().Post.Values == pixel::CalendarLighting(*input->GetPresentation().PublishedCalendar(), input->GetPresentation().Post).Values
                && input->GetPresentation().Post.Values[1] == 0.35f,
            "leaving debug view did not restore material mode and tint");
    for (size_t i = 0; i < expected.size(); ++i)
        expected[i] = initial[i].Type == pixel::CellTypes::Dirt ? 1 : 0;
    VerifyPublishedColor({expected, input->GetView(), input->GetPresentation().Post, GridDisplayMode::Materials, ExpectedCharacter(*input)}, policy->PublishedFrame(), policy->SceneColor(materialToken.Slot), pixel::GamePresentation::MakeTextures(), true);

    press(Key::KEY_F1);
    press(Key::KEY_R);
    world.ConfigureWind(424);
    input->GetSession().Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{false});
    Require(input->GetPresentation().DisplayMode == GridDisplayMode::ForceField, "world reset unexpectedly disabled debug view");
    {
        auto view = input->GetView();
        view.CellSizePixels = {1, 1};
        input->SetView(view);
    }
    {
        auto view = input->GetView();
        view.OriginPixels = {0, 0};
        view.WorldOriginCells = {};
        input->SetView(view);
    }
    expected = ExpectedFieldColors(world);
    // The independent double-precision oracle can differ by one RGB8 level
    // from the production float colour at rounding thresholds. Fixtures above
    // remain exact; this tolerance applies only to continuous simulated wind.
    verifyField(1);
    const auto beforeWind = expected;
    world.AddWindImpulse(512, 200, 100, {-120, -120});
    input->Tick(0.1f);
    expected = ExpectedFieldColors(world);
    Require(expected != beforeWind, "dynamic wind did not update field colours");
    for (size_t i = size_t(424) * Grid2D::Width; i < expected.size(); ++i)
        Require(expected[i] == 0x80FF80, "debug wind colour leaked into the gravity region");
    verifyField(1);
    // Compare a dirt patch against an otherwise identical empty-sky world.
    // This exercises actual gameplay coupling rather than a test-only impulse.
    press(Key::KEY_R);
    world.ConfigureWind(424);
    input->GetSession().Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{false});
    pixel::testing::SimulatedWorld clearSky(Grid2D::Width, Grid2D::Height);
    clearSky.GenerateTerrain(512);
    clearSky.ConfigureWind(424);
    for (uint32_t y = 160; y < 192; ++y)
        for (uint32_t x = 480; x < 544; ++x)
            world.PlaceDirt(x, y);
    for (int step = 0; step < 12; ++step) {
        input->Tick(1.f / 60);
        clearSky.Tick(1.f / 60);
    }
    float largestFeedback = 0;
    for (uint32_t y = 144; y < 224; ++y)
        for (uint32_t x = 448; x < 576; ++x) {
            const auto coupled = world.WindDiagnostics().GetCoarse().Sample(float(x) + 0.5f, float(y) + 0.5f);
            const auto reference = clearSky.WindDiagnostics().GetCoarse().Sample(float(x) + 0.5f, float(y) + 0.5f);
            largestFeedback = std::max(largestFeedback, std::abs(coupled.X - reference.X) + std::abs(coupled.Y - reference.Y));
        }
    Require(largestFeedback > 1, "actual dirt did not change the wind relative to an empty-sky control");
    expected = ExpectedFieldColors(world);
    Require(expected != ExpectedFieldColors(clearSky), "dirt feedback is absent from the F1 colour view");
    {
        auto view = input->GetView();
        view.OriginPixels = {448 * 8, 144 * 8};
        view.WorldOriginCells = {};
        input->SetView(view);
    }
    {
        auto view = input->GetView();
        view.CellSizePixels = {8, 8};
        input->SetView(view);
    }
    verifyField(1);
    press(Key::KEY_R);
    world.ConfigureWind(424);
    input->GetSession().Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{false});
    clearSky.GenerateTerrain(512);
    clearSky.ConfigureWind(424);
    // A narrow stack rising from the terrain reproduces the reported case at
    // production scale, including erosion under the default moving wind.
    for (uint32_t y = 344; y < 512; ++y)
        for (uint32_t x = 512; x < 516; ++x)
            world.PlaceDirt(x, y);
    for (int step = 0; step < 60; ++step) {
        input->Tick(1.f / 60);
        clearSky.Tick(1.f / 60);
    }
    // Open boundaries move the deflection peak relative to the old periodic
    // fixture. Preserve its angle requirement over the stack's local airflow,
    // then verify that the GPU actually displays the strongest CPU deflection.
    double largestAngle = 0;
    std::array<int64_t, 2> peak{};
    for (int64_t y = 312; y < 424; ++y) {
        for (int64_t x = 448; x < 576; ++x) {
            const auto coupled = world.GetFieldVelocity(x, y);
            const auto reference = clearSky.GetFieldVelocity(x, y);
            const double angle = std::abs(std::atan2(double(coupled.X) * reference.Y - double(coupled.Y) * reference.X,
                                                     double(coupled.X) * reference.X + double(coupled.Y) * reference.Y));
            if (angle > largestAngle) {
                largestAngle = angle;
                peak = {x, y};
            }
        }
    }
    Require(largestAngle > 0.1, "narrow dirt stack did not visibly deflect the default combined field");
    expected = ExpectedFieldColors(world);
    {
        auto view = input->GetView();
        view.OriginPixels = {448 * 8, 312 * 8};
        view.WorldOriginCells = {};
        view.CellSizePixels = {8, 8};
        input->SetView(view);
    }
    const auto narrowFrame = verifyField(1);
    const auto pixels = ReadColor(policy->WorldColor(narrowFrame.Slot));
    const auto published = policy->PublishedFrame();
    const auto framebuffer = policy->WorldColor(narrowFrame.Slot).Desc;
    std::array<int64_t, 2> pixel{};
    for (size_t axis = 0; axis < 2; ++axis)
        pixel[axis] = (peak[axis] - published.View.WorldOriginCells[axis]) * published.View.CellSizePixels[axis] - published.View.OriginPixels[axis] + published.View.CellSizePixels[axis] / 2;
    Require(pixel[0] >= 0 && pixel[1] >= 0 && pixel[0] < framebuffer.Width && pixel[1] < framebuffer.Height,
            "narrow-stack deflection peak was omitted from the GPU fixture");
    const auto expectedPeak = expected[size_t(peak[1]) * Grid2D::Width + size_t(peak[0])];
    for (size_t channel = 0; channel < 3; ++channel) {
        const int actual = pixels[(size_t(pixel[1]) * framebuffer.Width + size_t(pixel[0])) * 4 + channel];
        Require(std::abs(actual - int((expectedPeak >> (channel * 8)) & 255)) <= 2,
                "GPU F1 colour disagrees with the CPU narrow-stack deflection peak");
    }
    press(Key::KEY_R);
    world.ConfigureWind(424);
    input->GetSession().Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{false});
    clearSky.GenerateTerrain(512);
    clearSky.ConfigureWind(424);
    expected = ExpectedFieldColors(clearSky);
    verifyField(1);
    app.Shutdown();

    std::cout << "Force-field debug GPU view passed: signed/zero directions, pages, F1/tint, reset, dynamic wind, dirt patch and narrow stack\n";
}

void TerrainMaterialsGpu() {
    pixel::ArtAssetStore store(AssetLoader::LoadContentFile);
    pixel::GamePresentation presentation;
    const auto catalog = presentation.LoadTextures(store);
    pixel::testing::SimulatedWorld world(64, 128);
    constexpr std::array types{pixel::CellTypeId::Dirt, pixel::CellTypeId::GroundSoil,
        pixel::CellTypeId::GrassSoil, pixel::CellTypeId::Stone, pixel::CellTypeId::CoalOre,
        pixel::CellTypeId::CopperOre, pixel::CellTypeId::IronOre, pixel::CellTypeId::TungstenOre,
        pixel::CellTypeId::GoldOre, pixel::CellTypeId::Water, pixel::CellTypeId::Steam, pixel::CellTypeId::Fire, pixel::CellTypeId::Lava,
        pixel::CellTypeId::Sand, pixel::CellTypeId::Clay, pixel::CellTypeId::MossStone, pixel::CellTypeId::Sandstone,
        pixel::CellTypeId::Snow, pixel::CellTypeId::Ice, pixel::CellTypeId::Wood, pixel::CellTypeId::Leaves};
    for (uint32_t i = 0; i < types.size(); ++i)
        world.FillRegion({0, 2 + i * 4, 64, 3}, {types[i]});
    std::array<int64_t, 2> origin{};
    float scale = pixel::DefaultRenderPixelsPerLogicalPixel;
    PixelRender *policy = nullptr;
    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto render = std::make_unique<PixelRender>(rhi, catalog, [&](WorldGridFrame &frame) {
            BuildWorldGridFrame(world.ReadState(), presentation.Appearances, frame);
            const std::vector<uint32_t> cells(frame.Cells().begin(), frame.Cells().end());
            frame.SetRegion(origin, 64, 128);
            std::copy(cells.begin(), cells.end(), frame.Cells().begin());
            frame.View.WorldOriginCells = origin;
            frame.View.CellSizePixels = {float(scale), float(scale)};
            frame.View.Background = {.15f, .25f, .35f, 1};
        });
        policy = render.get();
        return render;
    };
    PixelSmokeApplication app(std::make_unique<PixelGame>(false));
    app.Engine->SetRender(std::move(setup));
    app.Initialize(); app.Begin();
    constexpr std::array scales{1.f, 2.f, 3.3f, 4.f, 5.5f, 8.f, 16.f};
    for (size_t i = 0; i < scales.size() * 2; ++i) {
        scale = scales[i % scales.size()];
        if (i == scales.size()) origin = {(int64_t{1} << 55) + 19, -(int64_t{1} << 55) - 7};
        const auto token = Draw(app);
        app.Engine->GetRHI()->WaitIdle();
        VerifyColor(policy->PublishedFrame(), policy->WorldColor(token.Slot), catalog);
    }
    app.Shutdown();
    std::cout << "Terrain GPU passed: 1/2/3.3/4/5.5/8/16 pixel scales, Content PNGs, all materials, water alpha/surface strips, frame slots and distant UV phases\n";
}

void ElementMotionGpu() {
    pixel::ArtAssetStore assets(AssetLoader::LoadContentFile);
    pixel::GamePresentation presentation;
    const auto catalog = presentation.LoadTextures(assets);
    World world(128, 128);
    world.FillRegion({0, 120, 128, 8}, {pixel::CellTypeId::Stone});
    world.FillRegion({2, 55, 2, 65}, {pixel::CellTypeId::Stone});
    world.FillRegion({40, 55, 2, 65}, {pixel::CellTypeId::Stone});
    world.FillRegion({16, 45, 20, 2}, {pixel::CellTypeId::Stone});
    world.FillRegion({48, 55, 25, 2}, {pixel::CellTypeId::Stone});
    PixelRender *policy = nullptr;
    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto render = std::make_unique<PixelRender>(rhi, catalog, [&](WorldGridFrame &frame) {
            BuildWorldGridFrame(world.ReadState(), presentation.Appearances, frame);
            frame.View.CellSizePixels = {4, 4};
            frame.View.Background = {.07f, .10f, .14f, 1};
        });
        policy = render.get();
        return render;
    };
    PixelSmokeApplication app(std::make_unique<PixelGame>(false));
    app.Engine->SetRender(std::move(setup));
    app.Initialize(); app.Begin();
    for (int step = 0; step < 144; ++step) {
        if (step % 3 == 0) {
            for (int x = -4; x <= 4; ++x) {
                world.TryPlaceMaterial({24 + x, 10}, pixel::CellTypeId::Water);
                world.TryPlaceMaterial({60 + x, 110}, pixel::CellTypeId::Steam);
                world.TryPlaceMaterial({96 + x, 110}, pixel::CellTypeId::Fire);
            }
        }
        Require(world.Tick(1.f / 60) == 1, "element smoke did not advance one fixed step");
        const auto token = Draw(app);
        if ((step + 1) % 24 != 0) continue;
        app.Engine->GetRHI()->WaitIdle();
        const auto &color = policy->WorldColor(token.Slot);
        VerifyColor(policy->PublishedFrame(), color, catalog);
        if (const auto *directory = std::getenv("PIXEL_ELEMENT_CAPTURE_DIR")) {
            std::filesystem::create_directories(directory);
            const auto pixels = ReadColor(color);
            const auto extent = color.Desc;
            const auto path = std::filesystem::path(directory) / ("elements-" + std::to_string(step + 1) + ".ppm");
            std::ofstream file(path, std::ios::binary);
            file << "P6\n" << extent.Width << ' ' << extent.Height << "\n255\n";
            for (size_t pixel = 0; pixel < size_t(extent.Width) * extent.Height; ++pixel)
                for (size_t channel = 0; channel < 3; ++channel) {
                    const float linear = pixels[pixel * 4 + channel] / 255.f;
                    file.put(char(uint8_t(std::lround(255 * (linear <= .0031308f ? 12.92f * linear
                        : 1.055f * std::pow(linear, 1.f / 2.4f) - .055f)))));
                }
        }
    }
    app.Shutdown();
    std::cout << "Element GPU motion passed: falling water, rising steam/fire, alpha and changing region uploads\n";
}

void CharacterAnimationGpu() {
    pixel::ArtAssetStore store(AssetLoader::LoadContentFile);
    const auto art = store.LoadCharacter();
    CharacterDraw draw{{40.25f, 30.5f, 320, 256}, {1, 1, 1, 1}, {1, 1, 1, 1}};
    draw.Sprite = {float(art->Layers.size()), 0, 0, 0};
    GridView2D view;
    view.Background = {.25f, .55f, .85f, 1};
    bool field = false;
    PixelRender *policy = nullptr;
    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto result = std::make_unique<PixelRender>(rhi, pixel::GamePresentation::MakeTextures(), [&](WorldGridFrame &frame) {
            // Cover the viewport in logical units at any configured pixel scale.
            const auto extent = rhi.GetPresentationExtent();
            const auto scale = view.CellSizePixels[0];
            frame.SetRegion({0, 0}, (extent.Width + scale - 1) / scale, (extent.Height + scale - 1) / scale);
            frame.View = view;
            frame.Character = draw;
            frame.DisplayMode = field ? GridDisplayMode::ForceField : GridDisplayMode::Materials;
            std::fill(frame.Cells().begin(), frame.Cells().end(), field ? 0x8080FF : 0);
        }, "Pixel2DPostProcess.fs", nullptr, art);
        policy = result.get();
        return result;
    };
    PixelSmokeApplication app(std::make_unique<PixelGame>(false));
    app.Engine->SetRender(std::move(setup));
    app.Initialize(); app.Begin();
    auto &rhi = *app.Engine->GetRHI();
    const auto capture = [&] {
        const auto token = Draw(app);
        rhi.WaitIdle();
        return ReadColor(policy->SceneColor(token.Slot));
    };
    size_t samples = 0;
    for (const auto &clip : art->Animations) {
        for (uint32_t index = 0; index < clip.FrameCount; ++index) {
            draw.FrameTexels = {float((clip.FirstFrame + index) * 80), float(clip.Row * 64), 80, 64};
            for (const auto mirror : {0.f, 1.f}) {
                draw.Sprite[1] = mirror;
                const auto pixels = capture();
                const auto extent = rhi.GetPresentationExtent();
                for (uint32_t y = 0; y < 64; ++y) {
                    for (uint32_t x = 0; x < 80; ++x) {
                        std::array<float, 3> expected{.25f, .55f, .85f};
                        const uint32_t tx = uint32_t(draw.FrameTexels[0]) + (mirror ? 79 - x : x);
                        const uint32_t ty = uint32_t(draw.FrameTexels[1]) + y;
                        for (const auto &layer : art->Layers) {
                            const auto *rgba = reinterpret_cast<const uint8_t *>(layer->Pixels.data()) + (ty * layer->Width + tx) * 4;
                            for (size_t c = 0; c < 3; ++c)
                                expected[c] = expected[c] * (1 - rgba[3] / 255.f) + Linear(rgba[c]) * rgba[3] / 255.f;
                        }
                        const size_t at = (size_t(32 + 4 * y) * extent.Width + 42 + 4 * x) * 4;
                        for (size_t c = 0; c < 3; ++c)
                            Require(std::abs(int(pixels[at + c]) - int(std::lround(expected[c] * 255))) <= 1,
                                    "character GPU differs from source PNG layers, frame or facing");
                        ++samples;
                    }
                }
                Require(capture() == pixels, "character changed across frame slots without a new animation frame");
            }
        }
    }
    field = true;
    const auto diagnostic = capture();
    for (size_t i = 0; i < diagnostic.size(); i += 4)
        Require(diagnostic[i] == 255 && diagnostic[i + 1] == 128 && diagnostic[i + 2] == 128,
                "character leaked into force-field diagnostic view");
    app.Shutdown();
    std::cout << "Character GPU passed: " << samples << " source PNG samples, all configured frames, layers, alpha, sRGB, mirroring, frame slots and F1\n";
}

void MonsterAnimationGpu() {
    pixel::ArtAssetStore store(AssetLoader::LoadContentFile);
    const auto art = store.LoadMonsters();
    std::vector<MonsterDraw> draws;
    bool field = false, checkLayers = false;
    GridView2D view;
    view.Background = {.25f, .55f, .85f, 1};
    PixelRender *policy = nullptr;
    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto result = std::make_unique<PixelRender>(rhi, pixel::GamePresentation::MakeTextures(), [&](WorldGridFrame &frame) {
            const auto extent = rhi.GetPresentationExtent();
            frame.SetRegion({0, 0}, uint32_t(std::ceil(extent.Width / view.CellSizePixels[0])),
                uint32_t(std::ceil(extent.Height / view.CellSizePixels[1])));
            frame.View = view;
            frame.MonsterDraws = draws;
            frame.GardenDraws.clear();
            frame.ActorDraws.clear();
            if (checkLayers) {
                frame.GardenDraws.push_back({{80, 80, 75, 70}, {0, 1, 0, 1}});
                frame.ActorDraws.push_back({{80, 80, 70, 5}, {1, 0, 0, 1}, 1});
            }
            frame.DisplayMode = field ? GridDisplayMode::ForceField : GridDisplayMode::Materials;
            std::fill(frame.Cells().begin(), frame.Cells().end(), field ? 0x8080FF : 0);
        }, "Pixel2DPostProcess.fs", nullptr, nullptr, pixel::render::CanvasOverlay::Publisher{}, art);
        policy = result.get();
        return result;
    };
    PixelSmokeApplication app(std::make_unique<PixelGame>(false));
    app.Engine->SetRender(std::move(setup));
    app.Initialize(); app.Begin();
    auto &rhi = *app.Engine->GetRHI();
    size_t samples = 0, partialSamples = 0;
    std::string sampleLabel;
    const auto verify = [&] {
        const auto token = Draw(app); rhi.WaitIdle();
        const auto pixels = ReadColor(policy->SceneColor(token.Slot));
        const auto extent = rhi.GetPresentationExtent();
        // Dense interior samples include transparent padding and fractional bounds.
        for (uint32_t y = 0; y < std::min(400u, extent.Height); y += 2) {
            for (uint32_t x = 0; x < std::min(440u, extent.Width); x += 2) {
                std::array<float, 3> expected{.25f, .55f, .85f};
                // Every offscreen target stores linear UNorm; model its rounding.
                for (auto &c : expected) c = std::round(c * 255) / 255;
                if (checkLayers && x >= 5 && x < 155 && y >= 10 && y < 150) expected = {0, 1, 0};
                for (const auto &draw : draws) {
                    const float u = (x + .5f - draw.Bounds[0]) / draw.Bounds[2];
                    const float v = (y + .5f - draw.Bounds[1]) / draw.Bounds[3];
                    if (u < 0 || u >= 1 || v < 0 || v >= 1) continue;
                    auto tx = uint32_t(std::floor(u * draw.FrameTexels[2]));
                    if (draw.FacingLeft) tx = draw.FrameTexels[2] - 1 - tx;
                    tx += draw.FrameTexels[0];
                    const auto ty = draw.FrameTexels[1] + uint32_t(std::floor(v * draw.FrameTexels[3]));
                    const auto *rgba = reinterpret_cast<const uint8_t *>(art->Atlas->Pixels.data()) + (size_t(ty) * art->Atlas->Width + tx) * 4;
                    partialSamples += rgba[3] != 0 && rgba[3] != 255;
                    for (size_t c = 0; c < 3; ++c)
                        expected[c] = std::round((expected[c] * (1 - rgba[3] / 255.f) + Linear(rgba[c]) * rgba[3] / 255.f) * 255) / 255;
                }
                if (checkLayers && x >= 10 && x < 150 && y >= 75 && y < 85) expected = {1, 0, 0};
                const auto at = (size_t(y) * extent.Width + x) * 4;
                for (size_t c = 0; c < 3; ++c)
                    if (std::abs(int(pixels[at+c]) - int(std::lround(expected[c] * 255))) > 2)
                        throw std::runtime_error("monster GPU " + sampleLabel + " pixel " + std::to_string(x) + "," + std::to_string(y)
                            + " channel " + std::to_string(c) + " actual " + std::to_string(pixels[at+c])
                            + " expected " + std::to_string(std::lround(expected[c] * 255)));
                ++samples;
            }
        }
        return pixels;
    };
    for (const auto &monster : art->Monsters) {
        for (const auto &[name, clip] : monster.Clips) {
            for (const auto frame : clip.Frames) {
                for (const bool left : {false, true}) {
                    sampleLabel = monster.Id + "/" + name + (left ? " left" : " right") + " texel " + std::to_string(frame[0]) + "," + std::to_string(frame[1]);
                    draws = {{{20.25f, 30.25f, float(frame[2] * 2), float(frame[3] * 2)}, frame, left, 1}};
                    verify();
                }
            }
        }
    }
    // Exercise consecutive overlapping sprites with different alpha and animation states.
    for (const auto *id : {"slime", "mushroom", "bat"}) {
        const auto &v = art->Require(id);
        const auto f = v.Clips.at(v.States.at("Hurt")).Frames.back();
        draws.push_back({{25.75f, 34.25f, float(f[2] * 2), float(f[3] * 2)}, f, true, uint64_t(draws.size() + 1)});
        verify();
    }
    const auto sampleDraw = draws.back();
    for (size_t count : {0u, 1u, 2u, 3u, 24u}) {
        draws.clear();
        for (size_t i = 0; i < count; ++i) {
            auto draw = sampleDraw;
            draw.Bounds[0] += float((i % 6) * 45);
            draw.Bounds[1] += float((i / 6) * 45);
            draws.push_back(draw);
        }
        verify();
        if (!std::getenv("PIXEL_MONSTER_BENCHMARK")) continue;
        pixel::testing::SceneRenderAccess::MeasureScene(*policy);
        for (int iteration = 0; iteration < 35; ++iteration) {
            Draw(app);
            rhi.WaitIdle();
            const auto times = pixel::testing::SceneRenderAccess::Times(*policy);
            const auto extent = rhi.GetPresentationExtent();
            if (iteration >= 5)
                std::cout << "monster_sample," << count << "," << extent.Width << "," << extent.Height
                          << "," << times[0] << "," << times[1] << "\n";
        }
    }
    Require(partialSamples > 0, "monster GPU checks missed translucent source pixels");
    checkLayers = true;
    const auto frozen = verify();
    Require(verify() == frozen, "monster atlas or scene changed between frame slots");
    field = true;
    const auto token = Draw(app); rhi.WaitIdle();
    const auto diagnostic = ReadColor(policy->SceneColor(token.Slot));
    for (size_t i = 0; i < diagnostic.size(); i += 4)
        Require(diagnostic[i] == 255 && diagnostic[i+1] == 128 && diagnostic[i+2] == 128, "monster leaked into F1");
    app.Shutdown();
    std::cout << "Monster GPU passed: " << samples << " PNG samples, " << partialSamples
        << " translucent samples, 54 clips, mirroring, overlap, frame slots and F1\n";
}

void MonsterGameplayGpu(bool regional = false) {
    auto game = [regional] {
        // Flat exercises all eight species. Natural exercises biome filtering.
        // Restore environment before starting the simulation worker.
        const ScopedEnvironmentVariable generator("PIXEL_WORLD_GENERATOR", regional ? "natural" : "flat");
        const ScopedEnvironmentVariable seed("PIXEL_WORLD_SEED", "42");
        const ScopedEnvironmentVariable window("PIXEL_SIMULATION_WINDOW", "512");
        const ScopedEnvironmentVariable budget("PIXEL_WORLD_BUDGET_MIB", "512");
        return std::make_unique<PixelGame>(pixel::SessionMode::Temporary);
    }();
    auto *input = game.get();
    input->GetPresentation().WindVisual.Mode = WindVisualMode::Off;
    const auto initialActors = input->GetSession().GetActors().Snapshot();
    const auto expectedMonsters = std::count_if(initialActors.begin(), initialActors.end(), [](const auto &actor) { return actor.Monster.has_value(); });
    Require(expectedMonsters > 0 && (regional || expectedMonsters == 8), "runtime new world omitted eligible monsters");
    PixelSmokeApplication app(std::move(game));
    PixelRender *policy = nullptr;
    auto setup = CreatePixelRenderSetup(*input);
    auto create = setup.CreatePolicy;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *scene) {
        auto result = create(rhi, scene); policy = dynamic_cast<PixelRender *>(result.get()); return result;
    };
    app.Engine->SetRender(std::move(setup));
    app.Initialize(); app.Begin();
    input->SetSceneScale(.4f);
    const auto capture = [&] {
        const auto token = Draw(app); app.Engine->GetRHI()->WaitIdle();
        return ReadColor(policy->SceneColor(token.Slot));
    };
    capture();
    Require(policy->PublishedFrame().MonsterDraws.size() == size_t(expectedMonsters), "runtime presentation omitted an eligible monster");
    if (regional) {
        const auto centre = input->GetCamera().GetWorldPosition().Cell();
        const auto biome = pixel::SampleWorldBiome(input->GetSession().GetGenerationSettings(), centre);
        const auto &weights = policy->PublishedFrame().BiomeWeights;
        Require(weights == std::array{biome.ForestWeight / 65536.f, biome.DesertWeight / 65536.f, biome.SnowWeight / 65536.f},
            "production frame selected a different biome from the camera region");
    }
    const auto initial = input->GetSession().GetActors().Snapshot();
    for (int i = 0; i < 90; ++i) input->Tick(1.f / 60);
    capture();
    bool moved = false;
    for (const auto &actor : input->GetSession().GetActors().Snapshot()) {
        if (!actor.Monster) continue;
        const auto previous = std::find_if(initial.begin(), initial.end(), [&](const auto &value) { return value.Id == actor.Id; });
        moved |= previous != initial.end() && (actor.Position.Chunk != previous->Position.Chunk || actor.Position.Local != previous->Position.Local);
    }
    Require(moved, "runtime monsters never advanced from their spawn positions");
    input->GetSession().Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{true});
    const auto frozen = capture();
    input->Tick(.2f);
    Require(capture() == frozen, "pause advanced live monster pixels");
    if (const auto *path = std::getenv("PIXEL_MONSTER_CAPTURE")) {
        const auto extent = app.Engine->GetRHI()->GetPresentationExtent();
        std::ofstream file(path, std::ios::binary);
        file << "P6\n" << extent.Width << ' ' << extent.Height << "\n255\n";
        for (size_t i = 0; i < frozen.size(); i += 4)
            for (size_t c = 0; c < 3; ++c) {
                const float value = frozen[i+c] / 255.f;
                file.put(char(std::lround(255 * (value <= .0031308f ? value * 12.92f : 1.055f * std::pow(value, 1.f / 2.4f) - .055f))));
            }
    }
    input->GetPresentation().ToggleFieldView(); capture();
    Require(policy->PublishedFrame().MonsterDraws.empty(), "runtime monsters leaked into force-field view");
    input->GetPresentation().ToggleFieldView(); capture();
    Require(!policy->PublishedFrame().MonsterDraws.empty(), "runtime monsters did not return after F1");
    app.Shutdown();
    std::cout << "Monster gameplay GPU passed: " << expectedMonsters << " eligible monsters, regional=" << regional << ", movement, pause and F1\n";
}

void VerifyCanvasComposite(GameEngine &engine, const RHITexture &scene, const pixel::ui::Canvas &canvas,
                              const char *captureName, PostProcessParameters tint = {{.35f, .35f, .35f, 1}},
                              pixel::render::CanvasOverlay::Layout layout = {pixel::ui::InventoryLayout::Width, pixel::ui::InventoryLayout::Height, pixel::ui::InventoryLayout::Placement}) {
    auto &rhi = *engine.GetRHI();
    const auto extent = rhi.GetPresentationExtent();
    const auto placement = layout.Placement({int(extent.Width), int(extent.Height)}, canvas.UIScale);
    const std::array<float, 4> bounds{placement.X, placement.Y, placement.Width, placement.Height};
    auto target = rhi.CreateTexture({extent.Width, extent.Height, 1, RHITextureFormat::RGBA8UNorm, false, true});
    auto texture = rhi.CreateTexture({uint32_t(layout.Width), uint32_t(layout.Height), 1, RHITextureFormat::RGBA8SRGB});
    auto upload = rhi.CreateUploadBuffer(canvas.Pixels.size());
    upload->Write(canvas.Pixels);
    auto sampler = rhi.CreateNearestSampler();
    const std::array postBindings{DescriptorRequirement{0, 0, ShaderDescriptorType::SAMPLED_IMAGE, 1},
                                 DescriptorRequirement{0, 1, ShaderDescriptorType::SAMPLER, 1}};
    const std::array uiBindings{DescriptorRequirement{0, 0, ShaderDescriptorType::SAMPLED_IMAGE, 1}};
    auto post = rhi.CreateRasterPipeline({GetShaderInfo("Pixel2DFullscreen.vs"), GetShaderInfo("Pixel2DPostProcess.fs"), postBindings, target.get(), 64});
    auto ui = rhi.CreateRasterPipeline({GetShaderInfo("Pixel2DFullscreen.vs"), GetShaderInfo("PixelInventoryUI.fs"), uiBindings, target.get(), 16});
    auto present = rhi.CreateRasterPipeline({GetShaderInfo("Pixel2DFullscreen.vs"), GetShaderInfo("Pixel2DPostProcess.fs"), postBindings, nullptr, 64});
    auto pool = rhi.CreateImageDescriptorPool(3, 3, 2);
    const std::array sceneImages{RHIImageBinding{0, &scene}, RHIImageBinding{1, nullptr, sampler.get()}};
    const std::array uiImages{RHIImageBinding{0, texture.get()}};
    const std::array presentImages{RHIImageBinding{0, target.get()}, RHIImageBinding{1, nullptr, sampler.get()}};
    auto postSet = rhi.CreateImageDescriptorSet(*pool, *post, sceneImages);
    auto uiSet = rhi.CreateImageDescriptorSet(*pool, *ui, uiImages);
    auto presentSet = rhi.CreateImageDescriptorSet(*pool, *present, presentImages);
    const std::array<float, 8> vertices{-1, -1, 1, -1, 1, 1, -1, 1};
    const std::array<uint32_t, 6> indices{0, 1, 2, 2, 3, 0};
    std::unique_ptr<RHIBuffer> vb(rhi.CreateVertexBuffer(8, sizeof(vertices), vertices.data()));
    std::unique_ptr<RHIBuffer> ib(rhi.CreateIndexBuffer(4, sizeof(indices), indices.data()));
    const auto source = ReadColor(scene);
    const auto begin = rhi.NewFrame();
    Require(begin.Ready, "inventory shader test frame unavailable");
    try {
        rhi.RecordFrame([&](RHICommandList &cmd) {
            cmd.TransitionTexture(*texture, RHITextureState::TransferDestination);
            cmd.CopyBufferToTexture(*upload, *texture);
            cmd.TransitionTexture(*texture, RHITextureState::FragmentSampledRead);
            cmd.TransitionTexture(*target, RHITextureState::ColorAttachment);
            cmd.BeginColorPass(*target);
            cmd.SetViewport({0, 0, float(extent.Width), float(extent.Height), 0, 1});
            cmd.SetScissor({0, 0, extent.Width, extent.Height});
            cmd.BindVertexBuffer(*vb); cmd.BindIndexBuffer(*ib);
            cmd.BindPipeline(*post); cmd.BindDescriptorSet(*post, *postSet, 0);
            cmd.PushConstants(*post, RHIShaderStage::Fragment, 0, sizeof(tint), &tint);
            cmd.DrawIndexed(6);
            cmd.SetViewport({placement.X, placement.Y, placement.Width, placement.Height, 0, 1});
            cmd.BindPipeline(*ui); cmd.BindDescriptorSet(*ui, *uiSet, 0);
            cmd.PushConstants(*ui, RHIShaderStage::Fragment, 0, sizeof(bounds), bounds.data());
            cmd.DrawIndexed(6);
            cmd.EndPass();
            cmd.TransitionTexture(*target, RHITextureState::FragmentSampledRead);
            cmd.BeginPresentPass();
            cmd.SetViewport({0, 0, float(extent.Width), float(extent.Height), 0, 1});
            cmd.BindPipeline(*present); cmd.BindDescriptorSet(*present, *presentSet, 0);
            PostProcessParameters normal;
            normal.Values[PostProcessParameters::TonemappingBypass] = 1;
            cmd.PushConstants(*present, RHIShaderStage::Fragment, 0, sizeof(normal), &normal);
            cmd.DrawIndexed(6); cmd.EndPass();
        });
        rhi.Present(begin.Token); rhi.EndFrame(begin.Token); rhi.WaitIdle();
    } catch (...) { rhi.AbortFrame(); throw; }
    const auto result = ReadColor(*target);
    for (uint32_t y = 0; y < extent.Height; ++y) {
        for (uint32_t x = 0; x < extent.Width; ++x) {
            const auto offset = (size_t(y) * extent.Width + x) * 4;
            const float u = (x + .5f - placement.X) / placement.Width;
            const float v = (y + .5f - placement.Y) / placement.Height;
            const bool inside = u >= 0 && v >= 0 && u < 1 && v < 1;
            const size_t tx = std::min<size_t>(layout.Width - 1, size_t(std::max(0.f, u * layout.Width + .0001f)));
            const size_t ty = std::min<size_t>(layout.Height - 1, size_t(std::max(0.f, v * layout.Height + .0001f)));
            const size_t texel = inside ? (ty * layout.Width + tx) * 4 : 0;
            const bool opaque = inside && std::to_integer<uint8_t>(canvas.Pixels[texel + 3]) != 0;
            for (size_t c = 0; c < 3; ++c) {
                const int expected = opaque ? int(std::lround(255 * Linear(std::to_integer<uint8_t>(canvas.Pixels[texel + c]))))
                                            : int(std::lround(255 * PostChannel(source[offset + c] / 255.0, c, tint)));
                if (std::abs(int(result[offset + c]) - expected) > 2)
                    throw std::runtime_error("native UI pixel mismatch x=" + std::to_string(x) + " y=" + std::to_string(y)
                        + " channel=" + std::to_string(c) + " expected=" + std::to_string(expected)
                        + " actual=" + std::to_string(result[offset + c]) + " texel=" + std::to_string(texel));
            }
        }
    }
    if (const char *directory = std::getenv("PIXEL_UI_CAPTURE_DIR")) {
        std::filesystem::create_directories(directory);
        std::ofstream output(std::filesystem::path(directory) / captureName, std::ios::binary);
        output << "P6\n" << extent.Width << ' ' << extent.Height << "\n255\n";
        for (size_t i = 0; i < result.size(); i += 4)
            for (size_t c = 0; c < 3; ++c) {
                const float linear = result[i + c] / 255.f;
                const float srgb = linear <= .0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.f / 2.4f) - .055f;
                output.put(char(std::lround(srgb * 255)));
            }
    }
}

void CalendarGameplayGpu() {
    ScopedEnvironmentVariable seed("PIXEL_WORLD_SEED", "42");
    auto game = std::make_unique<PixelGame>(pixel::SessionMode::Temporary);
    auto *input = game.get();
    auto &session = input->GetSession();
    session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{true});
    input->GetPresentation().WindVisual.Mode = WindVisualMode::Off;
    PixelRender *policy = nullptr;
    PixelSmokeApplication app(std::move(game));
    auto setup = CreatePixelRenderSetup(*input);
    auto create = setup.CreatePolicy;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *scene) {
        auto result = create(rhi, scene);
        policy = dynamic_cast<PixelRender *>(result.get());
        return result;
    };
    app.Engine->SetRender(std::move(setup));
    app.Initialize(); app.Begin();
    struct Sample { uint64_t Day; uint32_t Hour; const char *File; };
    constexpr std::array samples{
        Sample{0, 6, "spring-dawn.ppm"}, Sample{0, 12, "spring-noon.ppm"},
        Sample{0, 18, "spring-dusk.ppm"}, Sample{0, 0, "spring-night.ppm"},
        Sample{7, 12, "summer-noon.ppm"}, Sample{14, 12, "autumn-noon.ppm"}, Sample{21, 12, "winter-noon.ppm"}};
    for (const auto &sample : samples) {
        const pixel::WorldCalendarState state{sample.Day, sample.Hour * 3000, 1200, 7, 1};
        Require(session.Control(pixel::NativeCaller::Driver, pixel::api::SetWorldCalendar{state}).Succeeded(), "runtime calendar edit failed");
        auto token = Draw(app);
        for (int i = 0; i < 3; ++i) token = Draw(app);
        app.Engine->GetRHI()->WaitIdle();
        const auto &calendar = *input->GetPresentation().PublishedCalendar();
        const auto post = pixel::CalendarLighting(calendar, input->GetPresentation().Post);
        Require(calendar.Hour == sample.Hour && session.GetCalendar().State() == state
            && policy->PublishedFrame().Post.Values == post.Values, "runtime calendar publication disagrees with scene");
        Require(input->GetUI().Read().CalendarLabel.find(pixel::SeasonName(calendar.CurrentSeason)) == 0,
                "runtime calendar HUD missing");
        VerifyCanvasComposite(*app.Engine, policy->SceneColor(token.Slot), input->GetUI().Paint(), sample.File, post);
    }
    input->GetPresentation().ToggleFieldView();
    Draw(app);
    Require(policy->PublishedFrame().Post.Values == input->GetPresentation().Post.Values, "calendar tinted F1");
    app.Shutdown();
    std::cout << "Calendar GPU passed: dawn/noon/dusk/night, four seasons, production frames, HUD and postprocessing isolation\n";
}

void PlayerProfileStartup() {
    const ScopedEnvironmentVariable generator("PIXEL_WORLD_GENERATOR", "flat");
    const ScopedEnvironmentVariable window("PIXEL_SIMULATION_WINDOW", "256");
    const auto launch = [](const char *name) {
        const ScopedEnvironmentVariable selected("PIXEL_PLAYER_PROFILE", name);
        auto game = std::make_unique<PixelGame>();
        auto *player = game.get();
        PixelSmokeApplication app(std::move(game));
        app.Initialize();
        app.Begin();
        Draw(app);
        const auto view = player->GetUI().Read();
        app.Shutdown();
        return view;
    };
    using pixel::items::ItemId;
    const auto bytes = AssetLoader::LoadContentFile("PlayerProfiles.json");
    const auto defaultProfile = pixel::items::PlayerProfile::Parse({bytes.data(), bytes.size()});
    const auto fromManifest = launch(nullptr);
    uint32_t startingQuantity = 0;
    for (const auto &entry : defaultProfile.StartingInventory()) {
        const auto &bagSlot = fromManifest.BagSlots[entry.BagSlot];
        Require(bagSlot.Item == entry.Amount.Item && bagSlot.Quantity == entry.Amount.Quantity
            && (pixel::items::Definition(entry.Amount.Item).BlockMaterial || bagSlot.Instance != 0),
            "starting without a profile override did not grant the disk default's bag contents");
        if (entry.QuickSlot)
            Require(fromManifest.QuickSlots[*entry.QuickSlot] == bagSlot, "disk default's configured quick slot was lost");
        startingQuantity += entry.Amount.Quantity;
    }
    Require(fromManifest.Quantity == startingQuantity, "starting without a profile override granted extra inventory");
    const auto debug = launch("debug");
    Require(debug.Quantity == 1001 && debug.BagSlots[0].Item == ItemId::WoodenStick && debug.BagSlots[0].Instance
        && debug.BagSlots[1].Item == ItemId::Torch && debug.BagSlots[1].Quantity == 1000
        && debug.QuickSlots[0] == debug.BagSlots[0] && debug.QuickSlots[1] == debug.BagSlots[1],
        "debug launch did not place the starting items in bag and quick slots 1 and 2");
    const auto normal = launch("normal");
    Require(normal.Quantity == 8 && normal.BagSlots[14].Item == ItemId::Torch && normal.BagSlots[14].Quantity == 8
        && normal.QuickSlots[6] == normal.BagSlots[14] && !normal.QuickSlots[0].Item,
        "normal launch did not preserve the original starting supply and key 7");
}

void InventoryUIGpu() {
    PlayerProfileStartup();
    auto game = std::make_unique<PixelGame>(false);
    auto *input = game.get();
    auto &session = input->GetSession();
    pixel::testing::SessionAccess::World(session).DisableWind();
    auto &inventory = pixel::testing::SessionAccess::Inventory(session);
    const std::array resources{pixel::items::ItemAmount{pixel::items::ItemId::Soil, 137},
        pixel::items::ItemAmount{pixel::items::ItemId::Stone, 64}, pixel::items::ItemAmount{pixel::items::ItemId::Coal, 28},
        pixel::items::ItemAmount{pixel::items::ItemId::CopperOre, 12}, pixel::items::ItemAmount{pixel::items::ItemId::IronOre, 9},
        pixel::items::ItemAmount{pixel::items::ItemId::TungstenOre, 3}, pixel::items::ItemAmount{pixel::items::ItemId::GoldOre, 2}};
    Require(inventory.Add(inventory.Reference(session.PlayerInventory()), resources) == pixel::items::Result::Applied, "UI fixture stock failed");
    session.Tick(1.f / 60, {});
    PixelRender *policy = nullptr;
    PixelSmokeApplication app(std::move(game));
    auto setup = CreatePixelRenderSetup(*input);
    auto create = setup.CreatePolicy;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *scene) {
        auto result = create(rhi, scene);
        policy = dynamic_cast<PixelRender *>(result.get());
        return result;
    };
    app.Engine->SetRender(std::move(setup));
    app.Initialize(); app.Begin();
    auto token = Draw(app);
    app.Engine->GetRHI()->WaitIdle();
    Require(input->GetUI().Read().QuickSlots[0].Quantity == 137, "production UI lost committed stock");
    VerifyCanvasComposite(*app.Engine, policy->SceneColor(token.Slot), input->GetUI().Paint(), "inventory-closed.ppm");
    pixel::items::ItemRef heldStick;
    Require(inventory.CreateStick(inventory.Reference(session.PlayerInventory()), session.GetFormulaRuntime().ActiveProcess(), heldStick)
        == pixel::items::Result::Applied, "UI fixture stick failed");
    Require(session.DropWoodenStick(pixel::NativeCaller::Driver).Succeeded(), "UI fixture ground stick failed");
    for (int i = 0; i < 4; ++i) token = Draw(app);
    app.Engine->GetRHI()->WaitIdle();
    Require(input->GetUI().HeldItem() == heldStick, "production UI did not select the owned stick");
    VerifyCanvasComposite(*app.Engine, policy->SceneColor(token.Slot), input->GetUI().Paint(), "inventory-held-stick.ppm");
    input->OnKeyEvent(Key::KEY_TAB, 0, ButtonAction::ACTION_PRESS, Mod{});
    input->OnKeyEvent(Key::KEY_TAB, 0, ButtonAction::ACTION_REPEAT, Mod{});
    for (int i = 0; i < 4; ++i) token = Draw(app);
    app.Engine->GetRHI()->WaitIdle();
    Require(input->GetUI().IsExpanded(), "Tab did not expand inventory in production app");
    VerifyCanvasComposite(*app.Engine, policy->SceneColor(token.Slot), input->GetUI().Paint(), "inventory-open.ppm");
    for (float scale : {.5f, 1.5f, 4.f, 1.f}) {
        input->SetUIScale(scale);
        input->SetSceneScale(1.375f);
        for (int i = 0; i < 4; ++i) token = Draw(app);
        app.Engine->GetRHI()->WaitIdle();
        Require(input->GetUIScale() == scale && input->GetSceneScale() == 1.375f, "production scales interfered");
        VerifyCanvasComposite(*app.Engine, policy->SceneColor(token.Slot), input->GetUI().Paint(), "inventory-scaled.ppm");
    }
    input->OnKeyEvent(Key::KEY_ESCAPE, 0, ButtonAction::ACTION_PRESS, Mod{});
    Require(!input->GetUI().IsExpanded(), "Escape did not close production inventory");
    input->OnKeyEvent(Key::KEY_ESCAPE, 0, ButtonAction::ACTION_PRESS, Mod{});
    Require(input->IsGameMenuOpen(), "Escape did not open the native menu without ImGui");
    for (float scale : {.5f, 1.f, 1.5f, 4.f}) {
        input->SetUIScale(scale);
        for (int i = 0; i < 4; ++i) token = Draw(app);
        app.Engine->GetRHI()->WaitIdle();
        VerifyCanvasComposite(*app.Engine, policy->SceneColor(token.Slot), input->GetGameMenu().Paint(),
            "game-menu.ppm", {{.35f, .35f, .35f, 1}},
            {pixel::ui::GameMenuLayout::Width, pixel::ui::GameMenuLayout::Height, pixel::ui::GameMenuLayout::Placement});
    }
    const auto firstLanguage = input->GetGameMenu().Paint().Pixels;
    const auto extent = app.Engine->GetRHI()->GetPresentationExtent();
    const std::array size{int(extent.Width), int(extent.Height)};
    const auto bounds = pixel::ui::GameMenuLayout::Placement(size, input->GetUIScale());
    const auto button = pixel::ui::GameMenuLayout::LanguageButton();
    const MousePointerState click{{bounds.X + (button.X + button.Width / 2) * bounds.Width / pixel::ui::GameMenuLayout::Width,
                                  bounds.Y + (button.Y + button.Height / 2) * bounds.Height / pixel::ui::GameMenuLayout::Height}, size, size};
    input->OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, click);
    for (int i = 0; i < 4; ++i) token = Draw(app);
    app.Engine->GetRHI()->WaitIdle();
    Require(input->GetGameMenu().Paint().Pixels != firstLanguage, "language button did not repaint the native menu");
    VerifyCanvasComposite(*app.Engine, policy->SceneColor(token.Slot), input->GetGameMenu().Paint(),
        "game-menu-language.ppm", {{.35f, .35f, .35f, 1}},
        {pixel::ui::GameMenuLayout::Width, pixel::ui::GameMenuLayout::Height, pixel::ui::GameMenuLayout::Placement});
    input->OnKeyEvent(Key::KEY_ESCAPE, 0, ButtonAction::ACTION_PRESS, Mod{});
    Require(!input->IsGameMenuOpen(), "second Escape did not close the native menu");
    using FormulaLayout = pixel::ui::FormulaConfigLayout;
    auto *platform = app.Engine->GetPlatform();
    const auto key = [&](int code) {
        platform->OnKeyButtonCallback(code, 0, GLFW_PRESS, 0);
        platform->OnKeyButtonCallback(code, 0, GLFW_RELEASE, 0);
        token = Draw(app);
    };
    input->SetUIScale(1.5f);
    key(GLFW_KEY_C);
    auto &config = input->GetFormulaConfig();
    Require(config.IsOpen(), "C did not open the formula configuration without ImGui");
    key(GLFW_KEY_3);
    key(GLFW_KEY_RIGHT);
    key(GLFW_KEY_ENTER);
    const auto *stick = inventory.FindInstance(session.PlayerInventory(), heldStick);
    const pixel::FormulaConfiguration volley{pixel::FormulaPattern::Volley, {4, 30}};
    Require(stick && pixel::ReadFormulaConfiguration(*stick->Formula) == volley
            && session.GetFormulaRuntime().Stats().Roots == 0, "native configuration did not equip the volley without casting");
    for (int i = 0; i < 4; ++i) token = Draw(app);
    app.Engine->GetRHI()->WaitIdle();
    VerifyCanvasComposite(*app.Engine, policy->SceneColor(token.Slot), config.Paint(),
        "formula-config.ppm", {{.35f, .35f, .35f, 1}}, {FormulaLayout::Width, FormulaLayout::Height, FormulaLayout::Placement});
    key(GLFW_KEY_ESCAPE);
    Require(!config.IsOpen() && !input->IsGameMenuOpen(), "Escape did not close only formula configuration");
    Draw(app);
    app.Shutdown();
    std::cout << "Native inventory GPU passed: held stick, production publication, Tab/Escape, frame slots, pixel-exact canvas, transparency and post-tint isolation\n";
}

void CharacterGameplayGpu() {
    auto game = std::make_unique<PixelGame>(false);
    auto *input = game.get();
    input->GetPresentation().WindVisual.Mode = WindVisualMode::Off;
    PixelRender *policy = nullptr;
    PixelSmokeApplication app(std::move(game));
    auto setup = CreatePixelRenderSetup(*input);
    auto create = setup.CreatePolicy;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *scene) {
        auto result = create(rhi, scene);
        policy = dynamic_cast<PixelRender *>(result.get());
        return result;
    };
    app.Engine->SetRender(std::move(setup));
    app.Initialize(); app.Begin();
    const auto capture = [&] {
        const auto token = Draw(app);
        app.Engine->GetRHI()->WaitIdle();
        return ReadColor(policy->SceneColor(token.Slot));
    };
    capture();
    for (int i = 0; i < 60; ++i) input->Tick(1.f / 60);
    capture();
    Require(policy->PublishedFrame().Character && policy->PublishedFrame().Character->Sprite[0] == 5
            && policy->PublishedFrame().Character->Sprite[1] == 1,
            "production setup did not attach the configured character");
    const auto frozen = *policy->PublishedFrame().Character;
    capture();
    Require(policy->PublishedFrame().Character->FrameTexels == frozen.FrameTexels, "draw-only frame advanced animation");
    input->OnKeyEvent(Key::KEY_A, 0, ButtonAction::ACTION_PRESS, Mod{});
    input->Tick(.1f); capture();
    Require(policy->PublishedFrame().Character->FrameTexels[1] == 128 && policy->PublishedFrame().Character->Sprite[1] == 0,
            "game movement did not select left run");
    input->OnKeyEvent(Key::KEY_A, 0, ButtonAction::ACTION_RELEASE, Mod{});
    input->Tick(1.f / 60); capture();
    Require(policy->PublishedFrame().Character->FrameTexels[1] == 0 && policy->PublishedFrame().Character->Sprite[1] == 0,
            "game stop did not retain left idle");
    input->OnKeyEvent(Key::KEY_D, 0, ButtonAction::ACTION_PRESS, Mod{});
    input->Tick(.1f); capture();
    Require(policy->PublishedFrame().Character->FrameTexels[1] == 128 && policy->PublishedFrame().Character->Sprite[1] == 1,
            "game movement did not select right run");
    input->OnKeyEvent(Key::KEY_D, 0, ButtonAction::ACTION_RELEASE, Mod{});
    input->Tick(1.f / 60); capture();
    Require(policy->PublishedFrame().Character->FrameTexels[1] == 0 && policy->PublishedFrame().Character->Sprite[1] == 1,
            "game stop did not retain right idle");
    input->OnKeyEvent(Key::KEY_SPACE, 0, ButtonAction::ACTION_PRESS, Mod{});
    input->Tick(.05f); capture();
    Require(policy->PublishedFrame().Character->FrameTexels[1] == 192, "game jump did not select rising animation");
    input->OnKeyEvent(Key::KEY_SPACE, 0, ButtonAction::ACTION_RELEASE, Mod{});
    bool fell = false, landed = false;
    for (int i = 0; i < 60; ++i) {
        input->Tick(1.f / 60); capture();
        fell |= policy->PublishedFrame().Character->FrameTexels[1] == 256;
        landed |= fell && policy->PublishedFrame().Character->FrameTexels[1] == 0;
    }
    Require(fell && landed, "game airborne cycle did not reach fall and idle");
    input->GetSession().Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{true});
    const auto paused = capture();
    input->Tick(.2f);
    Require(capture() == paused, "paused game changed character pixels");
    if (const char *path = std::getenv("PIXEL_CHARACTER_CAPTURE")) {
        const auto extent = app.Engine->GetRHI()->GetPresentationExtent();
        std::ofstream file(path, std::ios::binary);
        file << "P6\n" << extent.Width << ' ' << extent.Height << "\n255\n";
        for (size_t i = 0; i < paused.size(); i += 4)
            for (size_t c = 0; c < 3; ++c) {
                const float linear = paused[i + c] / 255.f;
                file.put(char(uint8_t(std::lround(255 * (linear <= .0031308f ? 12.92f * linear
                    : 1.055f * std::pow(linear, 1.f / 2.4f) - .055f)))));
            }
    }
    input->GetPresentation().ToggleFieldView();
    capture();
    Require(!policy->PublishedFrame().Character, "production F1 retained character");
    app.Shutdown();
    std::cout << "Character gameplay passed: production setup, movement, facing, jump/fall/landing, pause and F1\n";
}

void ArtBackgroundGpu(bool exactMirrorEdge = false, std::array<float, 3> biomeWeights = {1, 0, 0}) {
    pixel::ArtAssetStore store(AssetLoader::LoadContentFile);
    auto assets = std::make_shared<pixel::BackgroundAssets>(*store.LoadBackground("ArtAssets.json"));
    GridView2D view;
    view.Background = {.25f, .55f, .85f, 1};
    bool field = false, terrain = false;
    PixelRender *policy = nullptr;

    RenderSetup setup;
    setup.Enable3DScene = false;
    setup.CreatePolicy = [&](DynamicRHI &rhi, IRenderSceneInterface *) {
        auto render = std::make_unique<PixelRender>(rhi, pixel::GamePresentation::MakeTextures(), [&](WorldGridFrame &frame) {
            const auto extent = rhi.GetPresentationExtent();
            const auto scale = view.CellSizePixels[0];
            const auto width = uint32_t(std::ceil(extent.Width / scale));
            const auto height = uint32_t(std::ceil(extent.Height / scale));
            frame.SetRegion({0, 0}, width, height);
            frame.View = view;
            frame.BiomeWeights = biomeWeights;
            frame.DisplayMode = field ? GridDisplayMode::ForceField : GridDisplayMode::Materials;
            const auto ground = uint32_t(extent.Height * .56f) / view.CellSizePixels[1];
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x)
                    frame.Cells()[size_t(y) * width + x] = field ? 0x8080FF : (terrain && y >= ground ? 1 : 0);
        }, "Pixel2DPostProcess.fs", assets);
        policy = render.get();
        return render;
    };

    auto game = std::make_unique<PixelGame>(false);
    auto *gamePointer = game.get();
    const auto cached = game->GetArtAssets().LoadBackground("ArtAssets.json");
    PixelSmokeApplication app(std::move(game));
    Require(gamePointer->GetArtAssets().LoadBackground("ArtAssets.json") == cached, "temporary render setup discarded the game asset cache");
    app.Engine->SetRender(std::move(setup));
    app.Initialize(); app.Begin();
    auto &rhi = *app.Engine->GetRHI();

    if (exactMirrorEdge) {
        const auto extent = rhi.GetPresentationExtent();
        // Change only test-owned presentation settings before first publication.
        // The RHI extent is valid now; the factory runs before window creation.
        const uint32_t edgeX = (extent.Width * 3 / 4 / 7) * 7 + 3;
        const float displayedWidth = 2.f * (edgeX - extent.Width / 2) + 1;
        assets->HeightFraction = displayedWidth * assets->Layers[0].Image->Height / assets->Layers[0].Image->Width / extent.Height;
        view.OriginPixels[0] = -int32_t(extent.Width / 2);
    }

    auto capture = [&] {
        const auto token = Draw(app);
        rhi.WaitIdle();
        return ReadColor(policy->WorldColor(token.Slot));
    };

    const auto first = capture();
    const auto extent = rhi.GetPresentationExtent();
    const auto &image = *assets->Layers.front().Image;
    const float height = extent.Height * assets->HeightFraction;
    const float width = height * image.Width / image.Height;
    const auto phases = pixel::BackgroundPhases(*assets, view, extent.Width);
    size_t verified = 0;
    for (uint32_t y = 3; y < extent.Height; y += 7) {
        for (uint32_t x = 3; x < extent.Width; x += 7) {
            std::array<float, 3> expected{.25f, .55f, .85f};
            bool boundary = false;
            for (size_t layer = 0; layer < assets->Layers.size(); ++layer) {
                float u = (x + .5f - extent.Width * .5f) / width + .5f + phases[layer];
                u = 1 - std::abs((u * .5f - std::floor(u * .5f)) * 2 - 1);
                const float v = std::clamp((y + .5f) / height, 0.f, 1.f);
                const float sx = std::clamp(u * image.Width, .5f, image.Width - .5f);
                const float sy = std::clamp(v * image.Height, .5f, image.Height - .5f);
                // Floating point differences at exact nearest-sample boundaries
                // can legitimately choose either adjacent source texel.
                boundary |= std::abs(sx - std::round(sx)) < .01f || std::abs(sy - std::round(sy)) < .01f;
                const auto tx = std::min(uint32_t(sx), image.Width - 1);
                const auto ty = std::min(uint32_t(sy), image.Height - 1);
                const auto &pixels = assets->Layers[layer].Image->Pixels;
                const size_t offset = (size_t(ty) * image.Width + tx) * 4;
                const float alpha = std::to_integer<uint8_t>(pixels[offset + 3]) / 255.f;
                for (size_t c = 0; c < 3; ++c)
                    expected[c] = Linear(std::to_integer<uint8_t>(pixels[offset + c])) * alpha + expected[c] * (1 - alpha);
            }
            for (auto &channel : expected) channel *= biomeWeights[0];
            for (size_t biome = 0; biome < 2; ++biome) {
                if (biomeWeights[biome + 1] == 0) continue;
                const auto &layer = assets->BiomeImages[biome];
                const float phase = pixel::BackgroundPhase(layer, view, extent.Width);
                float u = (x + .5f - extent.Width * .5f) / width + .5f + phase;
                u = 1 - std::abs((u * .5f - std::floor(u * .5f)) * 2 - 1);
                const float sx = std::clamp(u * image.Width, .5f, image.Width - .5f);
                const float sy = std::clamp((y + .5f) / height * image.Height, .5f, image.Height - .5f);
                boundary |= std::abs(sx - std::round(sx)) < .01f || std::abs(sy - std::round(sy)) < .01f;
                const size_t offset = (size_t(uint32_t(sy)) * image.Width + uint32_t(sx)) * 4;
                const auto &pixels = layer.Image->Pixels;
                const float alpha = std::to_integer<uint8_t>(pixels[offset + 3]) / 255.f;
                for (size_t c = 0; c < 3; ++c)
                    expected[c] += biomeWeights[biome + 1] * (Linear(std::to_integer<uint8_t>(pixels[offset + c])) * alpha + view.Background[c] * (1 - alpha));
            }
            // The first capture contains only air; terrain is checked below.
            if (boundary) continue;
            for (size_t c = 0; c < 3; ++c)
                Require(std::abs(int(first[(size_t(y) * extent.Width + x) * 4 + c]) - int(std::lround(expected[c] * 255))) <= 2,
                        "art GPU pixels differ from decoded PNG / straight-alpha sRGB oracle");
            ++verified;
        }
    }
    Require(verified > 1000, "insufficient art GPU coverage");

    terrain = true;
    const auto terrainScene = capture();
    for (uint32_t y = extent.Height * 3 / 4; y < extent.Height; y += 13)
        for (uint32_t x = uint32_t(std::max(0, -view.OriginPixels[0])); x < extent.Width; x += 13)
            for (size_t c = 0; c < 3; ++c) {
                const std::array<uint8_t, 3> soil{151, 104, 65};
                Require(std::abs(int(terrainScene[(size_t(y) * extent.Width + x) * 4 + c]) - int(std::lround(Linear(soil[c]) * 255))) <= 1,
                        "terrain did not occlude art background");
            }

    if (const char *path = std::getenv("PIXEL_ART_CAPTURE"); path && !exactMirrorEdge) {
        std::ofstream file(path, std::ios::binary);
        file << "P6\n" << extent.Width << ' ' << extent.Height << "\n255\n";
        for (size_t i = 0; i < terrainScene.size(); i += 4)
            for (size_t c = 0; c < 3; ++c) {
                const float linear = terrainScene[i + c] / 255.f;
                file.put(char(uint8_t(std::lround(255 * (linear <= .0031308f ? 12.92f * linear : 1.055f * std::pow(linear, 1.f / 2.4f) - .055f)))));
            }
    }

    terrain = false;
    for (int i = 0; i < 4; ++i)
        Require(capture() == first, "cached art changed between frame slots");
    view.OriginPixels[0] += 512;
    Require(capture() != first, "camera motion did not move the parallax layers");

    view.OriginPixels[0] = 0;
    field = true;
    const auto diagnostic = capture();
    for (size_t i = 0; i < diagnostic.size(); i += 4)
        Require(diagnostic[i] == 255 && diagnostic[i + 1] == 128 && diagnostic[i + 2] == 128,
                "background changed F1 diagnostic pixels");
    app.Shutdown();
    std::cout << "Art GPU passed: " << verified << " PNG pixel samples, sRGB/alpha, air below image, mirror edge=" << exactMirrorEdge
              << ", terrain, frame slots, camera and F1\n";
}
} // namespace
void RunPixelDebugUISmoke();
void RunPixelWindComputeSmoke();
void RunPixelGamePauseUISmoke();
void RunPixelCalendarUISmoke();
void RunPixelFormulaUISmoke();
void CheckGardenReplacementMode(pixel::SessionMode mode);
void RunPixelGardenUISmoke();
void RunPixelGardenAidUISmoke();
int main(int argc, char **argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--wind-compute-only") {
            RunPixelWindComputeSmoke();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--tonemapping-only") {
            TonemappingGpu();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--lighting-only") {
            LightingGpu();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--calendar-only") {
            CalendarGameplayGpu();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--calendar-ui-only") {
            RunPixelCalendarUISmoke();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--parallel-only") {
            ParallelGameplayGpu();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--world-only") {
            BasicWorldGameplay();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--inventory-ui-only") {
            InventoryUIGpu();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--character-only") {
            CharacterAnimationGpu();
            CharacterGameplayGpu();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--monsters-only") {
            MonsterAnimationGpu();
            MonsterGameplayGpu();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--monster-gameplay-only") {
            MonsterGameplayGpu();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--dummy-only") {
            TrainingDummyGpu();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--pause-only") {
            RunPixelGamePauseUISmoke();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--biomes-only") {
            ArtBackgroundGpu(false, {0, 1, 0});
            ArtBackgroundGpu(false, {0, 0, 1});
            ArtBackgroundGpu(true, {.25f, .35f, .40f});
            MonsterGameplayGpu(true);
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--art-only") {
            ArtBackgroundGpu();
            ArtBackgroundGpu(true);
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--elements-only") {
            ElementMotionGpu();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--fields-only") {
            WindVisualizationGpu();
            ForceFieldDebugGameplay();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--terrain-only") {
            TerrainMaterialsGpu();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--debug-ui-only") {
            RunPixelDebugUISmoke();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--formula-ui-only") {
            RunPixelFormulaUISmoke();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--formula-only") {
            FormulaGameplayGpu();
            RunPixelFormulaUISmoke();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--garden-aid-only") {
            ForceGardenGameplayGpu(true);
            RunPixelGardenAidUISmoke();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--garden-play-only") {
            GardenPlayGpu();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--garden-replacement-only") {
            pixel::io::TemporaryDirectory saves("pixel-garden-modes-");
            const ScopedEnvironmentVariable root("PIXEL_SAVE_ROOT", saves.Path().string().c_str());
            const ScopedEnvironmentVariable window("PIXEL_SIMULATION_WINDOW", "256");
            CheckGardenReplacementMode(pixel::SessionMode::Temporary);
            CheckGardenReplacementMode(pixel::SessionMode::Persistent);
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--garden-only") {
            ForceGardenGameplayGpu();
            RunPixelGardenUISmoke();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--lifecycle-only") {
            Lifecycle(1);
            Lifecycle(2);
            return 0;
        }
        TonemappingGpu();
        LightingGpu();
        ParallelGameplayGpu();
        InventoryUIGpu();
        CharacterAnimationGpu();
        MonsterAnimationGpu();
        MonsterGameplayGpu();
        CharacterGameplayGpu();
        TerrainMaterialsGpu();
        ElementMotionGpu();
        ArtBackgroundGpu();
        ArtBackgroundGpu(true);
        WindVisualizationGpu();
        RunPixelWindComputeSmoke();
        TrainingDummyGpu();
        BasicWorldGameplay();
        ForceFieldDebugGameplay();
        RunPixelDebugUISmoke();
        FormulaGameplayGpu();
        RunPixelFormulaUISmoke();
        ForceGardenGameplayGpu();
        RunPixelGardenUISmoke();
        ForceGardenGameplayGpu(true);
        RunPixelGardenAidUISmoke();
        Lifecycle(1);
        Lifecycle(2);
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "Pixel2D GPU smoke failed: " << error.what() << '\n';
        return 1;
    }
}

#include "Dev/Debug/Performance/FrameProfiler.h"
#include "HAL/Shader/ShaderLibrary.h"
#include "RenderPasses.h"
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace pixel::render {
namespace {
struct FormulaConstants {
    std::array<float, 4> CenterRadius{};
    std::array<float, 4> Color{1, 1, 0, 1};
    std::array<uint32_t, 4> Mode{};
};
static_assert(sizeof(FormulaConstants) == 48);
constexpr std::array FormulaBindings{DescriptorRequirement{0, 0, ShaderDescriptorType::SAMPLED_IMAGE, 1}};

struct MonsterConstants {
    std::array<float, 4> Bounds;
    std::array<uint32_t, 4> FrameTexels;
    uint32_t Flip;
};
bool SetLocalBounds(RHICommandList &commands, RHIPresentationExtent extent, float x, float y, float w, float h) {
    const float left = std::max(0.f, std::floor(x)), top = std::max(0.f, std::floor(y));
    const float right = std::min(float(extent.Width), std::ceil(x + w));
    const float bottom = std::min(float(extent.Height), std::ceil(y + h));
    if (right <= left || bottom <= top) return false;
    commands.SetViewport({left, top, right - left, bottom - top, 0, 1});
    commands.SetScissor({int32_t(left), int32_t(top), uint32_t(right - left), uint32_t(bottom - top)});
    return true;
}
} // namespace
bool SceneObjectsPass::Enabled(const WorldGridFrameView &input) const {
    return (!input.ItemDraws.empty() || !input.FormulaDraws.empty() || !input.DeviceDraws.empty() || !input.GardenDraws.empty() || !input.ActorDraws.empty() || !input.MonsterDraws.empty() || !input.DecorationDraws.empty())
        && input.DisplayMode == GridDisplayMode::Materials;
}
std::unique_ptr<RHIPipeline> SceneObjectsPass::CreatePipeline(DynamicRHI &rhi, RHITexture &target) const {
    return rhi.CreateRasterPipeline({GetShaderInfo("Pixel2DFullscreen.vs"), GetShaderInfo("Pixel2DFormula.fs"), FormulaBindings, &target, sizeof(FormulaConstants)});
}
std::unique_ptr<RHIPipeline> SceneObjectsPass::CreateMonsterPipeline(DynamicRHI &rhi, RHITexture &target) const {
    RHIRasterPipelineDesc desc{GetShaderInfo("Pixel2DFullscreen.vs"), GetShaderInfo("Pixel2DMonster.fs"),
                               FormulaBindings, &target, sizeof(MonsterConstants)};
    desc.State.Blend = RHIBlendMode::StraightAlpha;
    return rhi.CreateRasterPipeline(desc);
}
void SceneObjectsPass::Record(RHICommandList &commands, const RenderPassContext &context) const {
    const auto &resources = context.Resources;
    const auto &frame = context.Frame;
    const auto &input = context.Input;
    commands.TransitionTexture(*frame.FormulaColor, RHITextureState::ColorAttachment);
    commands.BeginColorPass(*frame.FormulaColor);
    context.BindFullscreen(commands);
    commands.BindPipeline(*resources.FormulaPipeline);
    commands.BindDescriptorSet(*resources.FormulaPipeline, frame.HasWind ? *frame.WindFormulaSet : *frame.FormulaSet, 0);
    FormulaConstants constants;
    commands.PushConstants(*resources.FormulaPipeline, RHIShaderStage::Fragment, 0, sizeof(constants), &constants);
    commands.DrawIndexed(6); // Copy once; subsequent opaque shapes preserve the surrounding scene.
    const auto drawShape = [&](const std::array<float, 4> &g, const std::array<float, 4> &color, uint32_t mode) {
        if (!SetLocalBounds(commands, resources.Extent, g[0] - g[2], g[1] - g[3], 2 * g[2], 2 * g[3]))
            return;
        constants.CenterRadius = g;
        constants.Color = color;
        constants.Mode[0] = mode;
        commands.PushConstants(*resources.FormulaPipeline, RHIShaderStage::Fragment, 0, sizeof(constants), &constants);
        commands.DrawIndexed(6);
    };
    for (const auto &draw : input.DecorationDraws)
        drawShape(draw.CenterRadius, draw.Color, 2);
    for (const auto &device : input.DeviceDraws) {
        drawShape(device.CenterRadius, device.Color, 2);
        drawShape(device.OutputCenterRadius, device.OutputColor, 2);
    }
    for (const auto &draw : input.GardenDraws)
        drawShape(draw.CenterRadius, draw.Color, draw.Ellipse ? 1 : 2);
    if (!input.MonsterDraws.empty()) {
        commands.BindPipeline(*resources.MonsterPipeline);
        commands.BindDescriptorSet(*resources.MonsterPipeline, *resources.MonsterSet, 0);
        for (const auto &draw : input.MonsterDraws) {
            const auto &b = draw.Bounds;
            if (!SetLocalBounds(commands, resources.Extent, b[0], b[1], b[2], b[3])) continue;
            const MonsterConstants sprite{b, draw.FrameTexels, uint32_t(draw.FacingLeft)};
            commands.PushConstants(*resources.MonsterPipeline, RHIShaderStage::Fragment, 0, sizeof(sprite), &sprite);
            commands.DrawIndexed(6);
        }
        commands.BindPipeline(*resources.FormulaPipeline);
        commands.BindDescriptorSet(*resources.FormulaPipeline, frame.HasWind ? *frame.WindFormulaSet : *frame.FormulaSet, 0);
    }
    for (const auto &draw : input.ItemDraws) drawShape(draw.CenterRadius, draw.Color, draw.Block ? 3 : 2);
    for (const auto &draw : input.ActorDraws) drawShape(draw.CenterRadius, draw.Color, 2);
    for (const auto &draw : input.FormulaDraws) drawShape(draw.CenterRadius, draw.Color, 1);
    commands.EndPass();
    commands.TransitionTexture(*frame.FormulaColor, RHITextureState::FragmentSampledRead);
}
} // namespace pixel::render

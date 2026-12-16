#include "PixelSmokeApplication.h"
#include "Engine.h"
#include "InputManager.h"
#include "Runtime/Render/Wind/LbmDevice.h"
#include "Runtime/System/IO/FileIO.h"
#include "Runtime/Simulation/World/Environment/FieldResponse.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>

namespace {
using namespace pixel;

void Check(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}

void Compare(const WindSimulation &cpu, const WindSimulation &gpu, const char *stage) {
    const auto &domain = cpu.GetDomain();
    Check(gpu.GetGpuLbm() && domain == gpu.GetDomain(), "GPU LBM backend or domain mismatch");
    float maxError = 0;
    for (uint32_t y = 0; y < domain.Height; ++y) {
        for (uint32_t x = 0; x < domain.Width; ++x) {
            const CellCoord cell{domain.Origin.X + x, domain.Origin.Y + y};
            auto compare = [&](WindVelocity a, WindVelocity b) {
                const auto error = std::hypot(a.X - b.X, a.Y - b.Y);
                if (!(error <= .005f))
                    throw std::runtime_error(std::string(stage) + " at " + std::to_string(x) + "," + std::to_string(y)
                        + " CPU " + std::to_string(a.X) + "," + std::to_string(a.Y) + " GPU "
                        + std::to_string(b.X) + "," + std::to_string(b.Y));
                maxError = std::max(maxError, error);
            };
            compare(cpu.SampleWorld(cell), gpu.SampleWorld(cell));
            compare(cpu.SampleForMaterial(cell), gpu.SampleForMaterial(cell));
        }
    }
    std::cout << "LBM " << stage << " max velocity error " << maxError << " px/s\n";
}

void NumericalCases(DynamicRHI &rhi, WindBoundaryMode boundary) {
    auto device = render::CreateLbmDevice(rhi);
    Check(device != nullptr, "wind compute requires a compute-capable recording queue");
    WorldMap map;
    constexpr int64_t base = -(int64_t{1} << 55);
    for (int64_t dy = 0; dy <= 128; dy += storage::ChunkEdge)
        for (int64_t dx = 0; dx <= 384; dx += storage::ChunkEdge)
            map.Insert(std::make_unique<WorldChunk>(ChunkOf({base + dx, base + dy})));
    auto view = map.View({base + 35, base + 17, 97, 51});
    map.Fill({base + 80, base + 30, 3, 20}, {CellTypeId::Stone});
    WindStrategySettings settings;
    settings.Kind = WindStrategyKind::Lbm;
    settings.Lbm.Boundary = boundary;
    settings.Lbm.Ambient = {-14, 9};
    settings.Lbm.Seed = 7;
    WindSimulation cpu, gpu;
    cpu.Configure(view, view.Height, settings);
    gpu.Configure(view, view.Height, settings, device.get());
    Compare(cpu, gpu, "seed");
    auto advance = [&](float dt) {
        cpu.AdvanceBeforeMaterials(view, dt);
        gpu.AdvanceBeforeMaterials(view, dt);
        Check(cpu.GetLbm()->GetReport().Substeps == gpu.GetGpuLbm()->Substeps, "substep count mismatch");
        Compare(cpu, gpu, "stream");
    };
    auto move = [&](int64_t dx, int64_t dy, uint32_t entering) {
        view.Origin.X += dx;
        view.Origin.Y += dy;
        cpu.MoveDomain(view, view.Height);
        gpu.MoveDomain(view, view.Height);
        Check(gpu.GetGpuLbm()->UpdatedCells == entering, "wrong number of entering cells");
        Compare(cpu, gpu, "move");
    };
    advance(1.f / 600);
    for (auto *wind : {&cpu, &gpu})
        wind->AddImpulse(3.5f, 25.5f, 12.f, {20, -15});
    Compare(cpu, gpu, "impulse");
    advance(1.f / 60);
    for (const auto material : {CellTypeId::Stone, CellTypeId::Air}) {
        map.SetMaterial({base + 64, base + 35}, material);
        for (auto *wind : {&cpu, &gpu})
            wind->UpdateAfterMaterials(view, {}, 1.f / 60);
        Compare(cpu, gpu, "feedback");
    }
    advance(1.f / 120);
    move(13, 7, 97 * 51 - 84 * 44);
    advance(1.f / 60);
    move(-9, -3, 97 * 51 - 88 * 48);
    advance(1.f / 60);
    move(194, 0, 97 * 51);
    advance(1.f / 60);
}

void CheckMovementThreshold(DynamicRHI &rhi) {
    WorldMap map(96, 64);
    auto device = render::CreateLbmDevice(rhi);
    WindSimulation cpu, gpu;
    WindStrategySettings settings;
    settings.Kind = WindStrategyKind::Lbm;
    settings.Lbm.GustSpeed = 0;
    settings.Lbm.Ambient = {FieldResponse::MovementDeadZone, 0};
    cpu.Configure(map.Read(), 64, settings);
    gpu.Configure(map.Read(), 64, settings, device.get());
    for (int step = 0; step < 3; ++step) {
        if (step) {
            cpu.AdvanceBeforeMaterials(map.Read(), 1.f / 60);
            gpu.AdvanceBeforeMaterials(map.Read(), 1.f / 60);
        }
        Compare(cpu, gpu, "movement threshold");
        uint32_t differences = 0;
        for (uint32_t y = 0; y < 64; ++y)
            for (uint32_t x = 0; x < 96; ++x) {
                const auto a = cpu.SampleForMaterial(x, y);
                const auto b = gpu.SampleForMaterial(x, y);
                differences += FieldResponse::MovementDirection(a) != FieldResponse::MovementDirection(b);
            }
        if (differences)
            throw std::runtime_error("uniform flow changed material direction in " + std::to_string(differences) + " cells");
    }
}

void MeasureFullWindow(DynamicRHI &rhi) {
    WorldMap map(1024, 1024);
    map.GenerateTerrain(512);
    auto device = render::CreateLbmDevice(rhi);
    WindSimulation wind;
    WindStrategySettings settings;
    settings.Kind = WindStrategyKind::Lbm;
    wind.Configure(map.Read(), 1024, settings, device.get());
    Check(wind.GetGpuLbm(), "full window unexpectedly fell back to CPU");
    for (int i = 0; i < 4; ++i)
        wind.AdvanceBeforeMaterials(map.Read(), 1.f / 60);
    std::array<double, 24> milliseconds;
    for (auto &ms : milliseconds) {
        const auto start = std::chrono::steady_clock::now();
        wind.AdvanceBeforeMaterials(map.Read(), 1.f / 60);
        ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        Check(wind.GetGpuLbm()->UpdatedCells == 0 && wind.GetGpuLbm()->Substeps == 10, "unstable static geometry");
    }
    std::sort(milliseconds.begin(), milliseconds.end());
    std::cout << "LBM 1024x1024 flat world, 10 substeps + velocity readback (24 samples) median "
              << (milliseconds[11] + milliseconds[12]) / 2 << " ms, p90 " << milliseconds[21] << " ms\n";
    for (uint32_t y = 0; y < 1024; ++y)
        for (uint32_t x = 0; x < 1024; ++x) {
            const auto velocity = wind.Sample(x + .5f, y + .5f);
            Check(std::isfinite(velocity.X) && std::isfinite(velocity.Y), "nonfinite wind after repeated GPU steps");
            if (y >= 512) Check(velocity == WindVelocity{}, "solid cells have air velocity");
        }
}

void CheckStreaming(DynamicRHI &rhi) {
    io::TemporaryDirectory files("pixel-wind-smoke");
    WorldStreamSettings stream;
    stream.WindowEdge = 128;
    stream.Directory = files.Path();
    World world;
    world.InstallLbmCompute(render::CreateLbmDevice(rhi));
    world.EnableStreaming(stream);
    world.LoadSimulationNow();
    WindStrategySettings settings;
    settings.Kind = WindStrategyKind::Lbm;
    settings.Lbm.Ambient = {10, 0};
    settings.Lbm.GustSpeed = 0;
    world.ConfigureWindDomain(settings);
    const CellCoord marker{90, 60};
    world.AddWindImpulse(90.5, 60.5, 5, {15, 0});
    world.PublishBuffers();
    const auto old = world.ReadBuffers();
    const auto original = old->SampleWind(marker);
    Check(std::abs(original.X - 25) < .001f, "streamed impulse was not applied");

    world.SetSimulationFocus(WorldPosition::FromCells(128, 64));
    world.UpdateStreaming();
    Check(world.GetWindBounds() == WorldRect{64, 0, 128, 128}, "focus did not shift the window");
    Check(world.SampleWind(marker) == original && world.WindDiagnostics().GetGpuLbm()->UpdatedCells == 64 * 128,
          "streaming shifted the impulse or replaced retained cells");

    world.SetSimulationFocus(WorldPosition::FromCells(-1984, -960));
    world.UpdateStreaming();
    world.LoadSimulationNow();
    Check(world.GetWindBounds() == WorldRect{-2048, -1024, 128, 128}, "teleport did not shift the window");
    Check(world.StepEnvironment(0), "teleported wind step did not commit");
    world.PublishBuffers();
    const auto after = world.ReadBuffers();
    const auto speed = after->SampleWind({-2048 + marker.X, -1024 + marker.Y});
    Check(after->GetWind().GetGpuLbm() && std::abs(speed.X - 10) < .001f && after->SampleWind(marker) == WindVelocity{},
          "teleport retained stale velocity or failed to seed new air");
    Check(old->SampleWind(marker) == original, "streaming changed an older wind snapshot");
}

void CheckGameFrames(PixelSmokeApplication &app, GameSession &session) {
    auto frame = [&] {
        PlatformInterface::PollEvents();
        Check(app.FrameBegin(), "failed to acquire wind smoke frame");
        app.Engine->GetInput()->Dispatch();
        app.Tick(1.f / 60);
        app.FrameEnd();
    };
    session.Execute(NativeCaller::Driver, api::SelectWindStrategy{api::WindKind::Lbm});
    frame();
    const auto &world = session.GetWorld();
    const auto snapshot = world.ReadBuffers();
    Check(snapshot && snapshot->GetWind().GetGpuLbm(), "game did not publish a GPU wind field");
    const auto before = snapshot->SampleWind({500, 200});
    Check(std::isfinite(before.X) && std::abs(before.X) > 1, "missing published wind");
    for (int i = 0; i < 6; ++i) {
        frame();
        const auto *report = world.WindDiagnostics().GetGpuLbm();
        Check(report && report->Substeps == 10, "GPU wind did not advance at the fixed step");
    }
    Check(snapshot->SampleWind({500, 200}) == before, "older wind snapshot changed while advancing");
    session.Execute(NativeCaller::Driver, api::SelectWindStrategy{api::WindKind::Empty});
    frame();
    Check(!world.WindDiagnostics().GetGpuLbm() && snapshot->SampleWind({500, 200}) == before,
          "switching strategy invalidated a committed view");
    session.Execute(NativeCaller::Driver, api::SelectWindStrategy{api::WindKind::Lbm});
    frame();
    Check(world.WindDiagnostics().GetGpuLbm(), "GPU LBM failed to reactivate");
}
} // namespace

void RunPixelWindComputeSmoke() {
    auto game = std::make_unique<PixelGame>(false);
    auto &session = game->GetSession();
    PixelSmokeApplication app(std::move(game));
    app.Initialize();
    app.Begin();
    NumericalCases(*app.Engine->GetRHI(), pixel::WindBoundaryMode::Open);
    NumericalCases(*app.Engine->GetRHI(), pixel::WindBoundaryMode::Periodic);
    CheckMovementThreshold(*app.Engine->GetRHI());
    MeasureFullWindow(*app.Engine->GetRHI());
    CheckStreaming(*app.Engine->GetRHI());
    CheckGameFrames(app, session);
    app.Shutdown();
    std::cout << "Pixel GPU LBM smoke passed\n";
}

#include "LbmDevice.h"
#include "HAL/RenderHardwareInterface/RenderHardwareInterface.h"
#include "HAL/Shader/ShaderLibrary.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace pixel::render {
namespace {
struct Parameters {
    LbmRing Ring;
    WindVelocity Ambient;
    float Tau, Blend;
    float Gust, Phase, Seconds;
    uint32_t Periodic;
    WindVelocity Center, Delta;
    float Radius;
    uint32_t EditCount;
    WindVelocity Background;
};
static_assert(sizeof(Parameters) == 80 && offsetof(Parameters, Center) == 48 && offsetof(Parameters, Background) == 72);

using State = RHIBufferState;
constexpr auto Storage = ShaderDescriptorType::STORAGE_BUFFER;
constexpr std::array Bindings{
    DescriptorRequirement{0, 0, Storage, 1},
    DescriptorRequirement{0, 1, Storage, 1},
    DescriptorRequirement{0, 2, Storage, 1},
};

struct Kernel {
    std::unique_ptr<RHIPipeline> Pipeline;
    std::array<std::unique_ptr<RHIDescriptorSet>, 2> Sets;

    Kernel(DynamicRHI &rhi, std::string_view shader)
        : Pipeline(rhi.CreateComputePipeline({GetShaderInfo(shader), Bindings})) {}

    void Bind(DynamicRHI &rhi, RHIDescriptorPool &pool, uint32_t active, RHIBuffer &input, uint32_t inputBytes,
              RHIBuffer &output, uint32_t outputBytes, RHIBuffer &solid, uint32_t solidBytes) {
        const std::array descriptors{
            RHIDescriptorBinding{.Binding = 0, .Buffer = &input, .Range = inputBytes},
            RHIDescriptorBinding{.Binding = 1, .Buffer = &output, .Range = outputBytes},
            RHIDescriptorBinding{.Binding = 2, .Buffer = &solid, .Range = solidBytes},
        };
        Sets[active] = rhi.CreateDescriptorSet(pool, *Pipeline, 0, descriptors);
    }

    void Dispatch(RHIComputeCommandList &commands, const Parameters &params, uint32_t active, uint32_t x, uint32_t y) const {
        commands.BindPipeline(*Pipeline);
        commands.BindDescriptorSet(*Pipeline, *Sets[active], 0);
        commands.PushConstants(*Pipeline, RHIShaderStage::Compute, 0, sizeof(params), &params);
        commands.Dispatch(x, y, 1);
    }
};

// One allocation per lattice size. All sets, including both directions of
// the ping-pong, are immutable for the lifetime of this allocation.
struct Lattice {
    uint32_t Cells, Active = 0;
    std::array<std::unique_ptr<RHIBuffer>, 2> Populations;
    std::unique_ptr<RHIBuffer> Solid, Edits, Velocity;
    std::unique_ptr<RHIDescriptorPool> Pool;
    Kernel Edit, Step, Boundary, Export;

    Lattice(DynamicRHI &rhi, uint32_t cells)
        : Cells(cells), Edit(rhi, "LbmEdit.cs"), Step(rhi, "LbmStep.cs"),
          Boundary(rhi, "LbmBoundary.cs"), Export(rhi, "LbmVelocity.cs") {
        const uint32_t scalarBytes = cells * sizeof(uint32_t);
        const uint32_t velocityBytes = cells * sizeof(WindVelocity);
        const uint32_t populationBytes = cells * 9 * sizeof(float);
        for (auto &buffer : Populations)
            buffer = rhi.CreateStorageBuffer(populationBytes);
        Solid = rhi.CreateStorageBuffer(scalarBytes);
        Edits = rhi.CreateDynamicBuffer(RHIBufferUsage::Storage, scalarBytes);
        Velocity = rhi.CreateDynamicBuffer(RHIBufferUsage::Storage, velocityBytes);

        constexpr std::array capacities{RHIDescriptorPoolSize{Storage, 8 * 3}};
        Pool = rhi.CreateDescriptorPool(8, capacities);
        for (uint32_t i = 0; i < 2; ++i) {
            auto &current = *Populations[i];
            auto &next = *Populations[1 - i];
            Edit.Bind(rhi, *Pool, i, *Edits, scalarBytes, current, populationBytes, *Solid, scalarBytes);
            Step.Bind(rhi, *Pool, i, current, populationBytes, next, populationBytes, *Solid, scalarBytes);
            Boundary.Bind(rhi, *Pool, i, current, populationBytes, next, populationBytes, *Solid, scalarBytes);
            Export.Bind(rhi, *Pool, i, current, populationBytes, *Velocity, velocityBytes, *Solid, scalarBytes);
        }
    }

    uint32_t Record(RHIComputeCommandList &commands, const Parameters &params, uint32_t steps, bool readback) const {
        const auto width = params.Ring.Width, height = params.Ring.Height;
        const auto groupsX = (width + 31) / 32, groupsY = (height + 7) / 8;
        uint32_t active = Active;
        const auto editCount = params.Radius > 0 ? Cells : params.EditCount;
        if (editCount) {
            commands.TransitionBuffer(*Edits, State::ComputeStorageRead);
            commands.TransitionBuffer(*Solid, State::ComputeStorageReadWrite);
            commands.TransitionBuffer(*Populations[active], State::ComputeStorageReadWrite);
            Edit.Dispatch(commands, params, active, (editCount + 255) / 256, 1);
        }
        if (steps || readback)
            commands.TransitionBuffer(*Solid, State::ComputeStorageRead);
        for (uint32_t step = 0; step < steps; ++step) {
            auto &next = *Populations[1 - active];
            commands.TransitionBuffer(*Populations[active], State::ComputeStorageRead);
            commands.TransitionBuffer(next, State::ComputeStorageWrite);
            Step.Dispatch(commands, params, active, groupsX, groupsY);
            if (!params.Periodic) {
                commands.TransitionBuffer(next, State::ComputeStorageReadWrite);
                Boundary.Dispatch(commands, params, active, (std::max(width, height) + 63) / 64, 4);
            }
            active = 1 - active;
        }
        if (readback) {
            commands.TransitionBuffer(*Populations[active], State::ComputeStorageRead);
            commands.TransitionBuffer(*Velocity, State::ComputeStorageWrite);
            Export.Dispatch(commands, params, active, groupsX, groupsY);
            commands.TransitionBuffer(*Velocity, State::HostRead);
        }
        return active;
    }
};

class LbmDevice final : public LbmCompute {
  public:
    explicit LbmDevice(DynamicRHI &rhi) : RHI(rhi) {}

    bool Supports(uint32_t width, uint32_t height) const override {
        // Open corners require an interior neighbor. Tiny test grids use the CPU solver.
        const auto &limits = RHI.GetDeviceCapabilities().Limits;
        const auto cells = uint64_t(width) * height;
        return width >= 3 && height >= 3 && width <= 2048 && height <= 2048
            && cells * 9 * sizeof(float) <= limits.MaxStorageBufferRange
            && (cells + 255) / 256 <= limits.MaxComputeWorkGroupCount[0]
            && (width + 31) / 32 <= limits.MaxComputeWorkGroupCount[0]
            && (height + 7) / 8 <= limits.MaxComputeWorkGroupCount[1];
    }

    void Configure(uint32_t width, uint32_t height, const LbmWindSettings &settings, double tau) override {
        if (!Grid || Grid->Cells != width * height)
            Grid = std::make_unique<Lattice>(RHI, width * height);
        const auto dt = settings.LatticeSeconds;
        Params.Background = settings.Ambient;
        Params.Ambient = {float(settings.Ambient.X * dt), float(settings.Ambient.Y * dt)};
        Params.Tau = float(tau);
        Params.Blend = float(-std::expm1(-settings.Relaxation * dt));
        Params.Gust = float(settings.GustSpeed * dt);
        Params.Phase = float(LbmGustPhase(settings.Seed));
        Params.Seconds = float(dt);
        Params.Periodic = settings.Boundary == WindBoundaryMode::Periodic;
    }

    void Execute(const LbmBatch &batch) override {
        Params.Ring = batch.Ring;
        Params.EditCount = uint32_t(batch.Edits.size());
        Params.Center = batch.Impulse.Center;
        Params.Delta = {batch.Impulse.Delta.X * Params.Seconds, batch.Impulse.Delta.Y * Params.Seconds};
        Params.Radius = batch.Impulse.Radius;
        if (!batch.Edits.empty())
            Grid->Edits->Write(std::as_bytes(batch.Edits));

        uint32_t active = Grid->Active;
        RHI.ExecuteCompute([&](RHIComputeCommandList &commands) {
            active = Grid->Record(commands, Params, batch.Substeps, !batch.Velocity.empty());
        });
        Grid->Active = active;
        if (!batch.Velocity.empty())
            Grid->Velocity->Read(std::as_writable_bytes(batch.Velocity));
    }

    void Release() override { Grid.reset(); }

  private:
    DynamicRHI &RHI;
    Parameters Params{};
    std::unique_ptr<Lattice> Grid;
};
} // namespace

std::unique_ptr<LbmCompute> CreateLbmDevice(DynamicRHI &rhi) {
    const auto &caps = rhi.GetDeviceCapabilities();
    const auto &limits = caps.Limits;
    if (!caps.RecordingQueue.Compute || limits.MaxComputeWorkGroupInvocations < 256
        || limits.MaxComputeWorkGroupSize[0] < 256 || limits.MaxComputeWorkGroupSize[1] < 8
        || limits.MaxPushConstantBytes < sizeof(Parameters) || limits.MaxPerStageStorageBuffers < 3)
        return {};
    return std::make_unique<LbmDevice>(rhi);
}
} // namespace pixel::render

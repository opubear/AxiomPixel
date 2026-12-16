#pragma once

#include "LbmWindField.h"
#include <span>

namespace pixel {
// Offsets are floorMod(world origin, extent). Only small, nonnegative
// coordinates cross the device boundary, including for very distant worlds.
struct LbmRing {
    uint32_t Width, Height, OffsetX, OffsetY;
    uint32_t Address(uint32_t x, uint32_t y) const {
        x += OffsetX;
        y += OffsetY;
        return (y < Height ? y : y - Height) * Width + (x < Width ? x : x - Width);
    }
};

struct LbmImpulse {
    WindVelocity Center{}, Delta{};
    float Radius = 0;
};

struct LbmBatch {
    LbmRing Ring;
    uint32_t Substeps = 0;
    // Each edit is a local row-major index shifted left by two. Bit 0 marks
    // solid, bit 1 initializes entering air with the seeded background.
    std::span<const uint32_t> Edits{};
    LbmImpulse Impulse{};
    // Empty for obstacle-only corrections. Otherwise receive local row-major pixels/s.
    std::span<WindVelocity> Velocity{};
};

// One writer per World. Published snapshots only read their own host fields.
// A batch completes before material simulation can consume its velocities.
class LbmCompute {
  public:
    virtual ~LbmCompute() = default;
    virtual bool Supports(uint32_t width, uint32_t height) const = 0;
    virtual void Configure(uint32_t width, uint32_t height, const LbmWindSettings &settings, double tau) = 0;
    virtual void Execute(const LbmBatch &batch) = 0;
    virtual void Release() = 0;
};

struct GpuLbmReport {
    uint32_t Substeps = 0, UpdatedCells = 0;
    double EffectiveViscosity = 0;
};
} // namespace pixel

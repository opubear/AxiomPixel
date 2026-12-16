#include "GpuLbmWindField.h"
#include <algorithm>
#include <stdexcept>

namespace pixel {
namespace {
constexpr uint32_t Edge = storage::RegionEdge;

uint32_t RingOffset(int64_t origin, uint32_t size) {
    const auto remainder = origin % int64_t(size);
    return uint32_t(remainder < 0 ? remainder + size : remainder);
}

// An unaligned window may intersect a partial region at each end.
uint32_t RegionSlots(uint32_t size) { return (size + Edge - 1) / Edge + 1; }
} // namespace

GpuLbmWindField::GpuLbmWindField(WorldMapView world, uint32_t height, const LbmWindSettings &settings, LbmCompute &compute)
    : Compute(compute), LatticeSeconds(settings.LatticeSeconds) {
    const double tau = LbmRelaxationTime(world, height, settings);
    Report.EffectiveViscosity = (tau - .5) / (3 * LatticeSeconds);
    Ring = {world.Width, height, 0, 0};
    Versions.resize(RegionSlots(world.Width) * RegionSlots(height));
    Solid.resize(size_t(world.Width) * height);
    Velocity.resize(Solid.size());
    Compute.Configure(world.Width, height, settings, tau);
    InitializeWindow(world);
}

performance::MemoryUsage GpuLbmWindField::GetMemoryUsage() const {
    return performance::MeasureObject(*this, Versions, Solid, Velocity);
}

void GpuLbmWindField::InitializeWindow(WorldMapView world) {
    Ring.OffsetX = RingOffset(world.Origin.X, Ring.Width);
    Ring.OffsetY = RingOffset(world.Origin.Y, Ring.Height);
    const auto edits = CollectEdits(world, true);
    Report.UpdatedCells = uint32_t(edits.size());
    Compute.Execute({.Ring = Ring, .Edits = edits, .Velocity = Velocity});
}

void GpuLbmWindField::MoveDomain(WorldMapView world, uint32_t height, int64_t dx, int64_t dy) {
    if (world.Width != Ring.Width || height != Ring.Height)
        throw std::invalid_argument("resize requires a new LBM lattice");
    if (dx >= Ring.Width || dx <= -int64_t(Ring.Width) || dy >= height || dy <= -int64_t(height))
        Remainder = 0;
    InitializeWindow(world);
}

std::vector<uint32_t> GpuLbmWindField::CollectEdits(WorldMapView world, bool moving) {
    if (!world.IsValid() || world.Width != Ring.Width || world.Height < Ring.Height)
        throw std::invalid_argument("LBM obstacle extent mismatch");

    const WorldRect next{world.Origin.X, world.Origin.Y, Ring.Width, Ring.Height};
    const auto overlap = Intersection(Bounds, next);
    Bounds = next;
    // A clipped snapshot may omit cells within a region, so cache live map versions only.
    const auto identity = world.Map ? world.Identity() : 0;
    const bool sameMap = identity && identity == MapIdentity;
    MapIdentity = identity;

    std::vector<uint32_t> edits;
    if (moving)
        edits.reserve(Solid.size() - size_t(overlap.Width) * overlap.Height);

    const auto first = RegionOf(world.Origin);
    const auto last = RegionOf({Bounds.X + Ring.Width - 1, Bounds.Y + Ring.Height - 1});
    const auto columns = RegionSlots(Ring.Width);
    for (auto ry = first.Y; ry <= last.Y; ++ry) {
        const auto row = RingOffset(ry, RegionSlots(Ring.Height)) * columns;
        for (auto rx = first.X; rx <= last.X; ++rx) {
            const auto area = Intersection(Bounds, {rx * Edge, ry * Edge, Edge, Edge});
            const auto version = world.Map ? world.Map->MaterialVersion({area.X, area.Y}) : 0;
            auto &stamp = Versions[row + RingOffset(rx, columns)];
            const bool known = sameMap && stamp.Region == CellCoord{rx, ry};
            if (known && stamp.Version == version && Intersection(overlap, area) == area)
                continue;
            // A streaming request may finish several steps after the window moved.
            // Newly resident air starts in the background flow, just like an entering strip.
            const bool loaded = known && stamp.Version == 0 && version != 0;
            stamp = {{rx, ry}, version};
            CollectRegion(world, area, overlap, version != 0, moving || loaded, edits);
        }
    }
    return edits;
}

void GpuLbmWindField::CollectRegion(WorldMapView world, WorldRect area, WorldRect overlap, bool resident,
                                    bool seedAir, std::vector<uint32_t> &edits) {
    const bool direct = resident && world.Map->Contains({area.X, area.Y})
                        && world.Map->Contains({area.X + area.Width - 1, area.Y + area.Height - 1});
    const auto left = uint32_t(area.X - Bounds.X);
    const auto top = uint32_t(area.Y - Bounds.Y);
    for (uint32_t y = top; y < top + area.Height; ++y) {
        const auto update = [&](uint32_t x, bool solid) {
            const auto slot = Ring.Address(x, y);
            if (Solid[slot] == solid && (!seedAir || overlap.Contains({Bounds.X + x, Bounds.Y + y})))
                return;
            Solid[slot] = uint8_t(solid);
            const auto index = y * Ring.Width + x;
            edits.push_back((index << 2) | uint32_t(solid) | (seedAir ? 2u : 0u));
            if (!seedAir)
                Velocity[index] = {};
        };
        if (direct) {
            const auto row = world.Map->MaterialRow({area.X, Bounds.Y + y}, area.Width);
            for (uint32_t i = 0; i < area.Width; ++i)
                update(left + i, row[i] != CellTypes::Empty);
        } else {
            for (uint32_t x = left; x < left + area.Width; ++x)
                update(x, (world.Map && !resident) || world.MaterialAtIndex(y * Ring.Width + x) != CellTypes::Empty);
        }
    }
}

void GpuLbmWindField::Advance(WorldMapView world, float seconds) {
    const auto edits = CollectEdits(world, false);
    Report.UpdatedCells = uint32_t(edits.size());
    Report.Substeps = LbmSubsteps(Remainder, LatticeSeconds, seconds);
    if (Report.Substeps || !edits.empty())
        Compute.Execute({.Ring = Ring, .Substeps = Report.Substeps, .Edits = edits, .Velocity = Velocity});
}

void GpuLbmWindField::SetObstacles(WorldMapView world) {
    const auto edits = CollectEdits(world, false);
    if (edits.empty())
        return;
    // Ordinary material edits start at rest and were patched on the host.
    // Only a newly loaded region needs its seeded velocity exported.
    Report.UpdatedCells += uint32_t(edits.size());
    const bool seeded = std::any_of(edits.begin(), edits.end(), [](uint32_t edit) { return (edit & 3u) == 2u; });
    Compute.Execute({.Ring = Ring, .Edits = edits, .Velocity = seeded ? std::span(Velocity) : std::span<WindVelocity>{}});
}

void GpuLbmWindField::AddImpulse(float x, float y, float radius, WindVelocity delta) {
    ValidateLbmImpulse(Ring.Width, Ring.Height, x, y, radius, delta);
    if (delta.X != 0 || delta.Y != 0)
        Compute.Execute({.Ring = Ring, .Impulse = {{x, y}, delta, radius}, .Velocity = Velocity});
}

WindVelocity GpuLbmWindField::Sample(float x, float y) const {
    if (!(x >= 0 && x < Ring.Width && y >= 0 && y < Ring.Height))
        return {};
    return Velocity[size_t(y) * Ring.Width + uint32_t(x)];
}
} // namespace pixel

#pragma once

#include "LbmCompute.h"

namespace pixel {
class GpuLbmWindField {
  public:
    GpuLbmWindField(WorldMapView world, uint32_t height, const LbmWindSettings &settings, LbmCompute &compute);
    void MoveDomain(WorldMapView world, uint32_t height, int64_t dx, int64_t dy);
    void Advance(WorldMapView world, float seconds);
    void SetObstacles(WorldMapView world);
    void AddImpulse(float x, float y, float radius, WindVelocity delta);
    WindVelocity Sample(float x, float y) const;
    bool IsSolid(uint32_t x, uint32_t y) const { return Solid[Ring.Address(x, y)] != 0; }
    uint32_t GetWidth() const { return Ring.Width; }
    uint32_t GetEndRow() const { return Ring.Height; }
    const GpuLbmReport &GetReport() const { return Report; }
    performance::MemoryUsage GetMemoryUsage() const;

  private:
    struct RegionStamp {
        CellCoord Region;
        uint64_t Version = 0;
    };

    LbmCompute &Compute;
    double LatticeSeconds, Remainder = 0;
    LbmRing Ring{};
    WorldRect Bounds{};
    uint64_t MapIdentity = 0;
    GpuLbmReport Report;
    std::vector<RegionStamp> Versions;
    std::vector<uint8_t> Solid;
    std::vector<WindVelocity> Velocity;

    std::vector<uint32_t> CollectEdits(WorldMapView world, bool moving);
    void CollectRegion(WorldMapView world, WorldRect area, WorldRect overlap, bool resident,
                       bool seedAir, std::vector<uint32_t> &edits);
    void InitializeWindow(WorldMapView world);
};
} // namespace pixel

#pragma once
#include "Item.h"
#include "Runtime/Simulation/World/WorldCoordinates.h"
#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

namespace pixel { struct WorldMapView; }

namespace pixel::items {
// The ground inventory owns tool instances. Each resource record owns one unit.
struct DroppedItem {
    static constexpr size_t MaximumCount = 4096;
    static constexpr uint32_t PickupDelaySteps = 20;
    static constexpr float HalfExtent = CellsToCentimeters(.32f);

    ItemRef Item;
    WorldPosition Position;
    std::array<float, 2> Velocity{}; // cm/s, positive Y points down
    uint32_t PickupDelay = 0;

    bool IsResource() const { return Item.Instance == 0; }
    bool HasValidMotion() const;
    void Step(WorldMapView terrain, float seconds, std::optional<std::array<float, 2>> towardCollector);
};

// Launch is shared by mined resources and items actively dropped into the world.
inline DroppedItem LaunchDrop(ItemRef item, WorldPosition position) {
    const auto cell = position.Cell();
    const float side = ((cell.X ^ cell.Y) & 1) ? -1.f : 1.f;
    const float lateral = 100.f + 20.f * float((cell.X ^ (cell.Y >> 1)) & 3);
    const float upward = 760.f + 30.f * float(((cell.X >> 1) ^ cell.Y) & 3);
    return {item, position, {side * lateral, -upward}, DroppedItem::PickupDelaySteps};
}

// Reserve before changing terrain or transferring ownership.
inline bool PrepareDrop(std::vector<DroppedItem> &drops) {
    if (drops.size() >= DroppedItem::MaximumCount)
        return false;
    if (drops.size() == drops.capacity())
        drops.reserve(std::min(DroppedItem::MaximumCount, std::max(size_t(8), drops.size() * 2)));
    return true;
}
} // namespace pixel::items

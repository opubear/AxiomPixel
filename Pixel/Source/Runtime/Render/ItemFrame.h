#pragma once
#include "WorldGridFrame.h"
#include "Runtime/Gameplay/GameAPI/GameplayObservations.h"
#include "Runtime/Gameplay/Camera/Camera2D.h"
#include "Runtime/Gameplay/Items/Inventory.h"

namespace pixel {
inline constexpr size_t DroppedItemDrawParts = 3;
inline constexpr size_t MaximumItemDraws = items::DroppedItem::MaximumCount
    + items::Inventory::MaximumInstancesPerContainer * (DroppedItemDrawParts - 1);
void BuildItemFrame(std::span<const api::DroppedItemObservation> items, const Camera2D &camera,
                    std::array<int, 2> framebuffer, WorldGridFrame &output);
} // namespace pixel

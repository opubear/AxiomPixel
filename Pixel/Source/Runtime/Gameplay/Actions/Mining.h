#pragma once
#include "Runtime/Gameplay/Items/DroppedItem.h"
#include "Runtime/Simulation/World/World.h"
#include <vector>

namespace pixel {
// Environmental excavation can remove terrain without releasing resource drops.
enum class MiningStatus { Applied, Blocked, NotReady, DropLimit };
struct MiningResult {
    MiningStatus Status;
    std::optional<items::ItemAmount> Yield;
};
std::optional<items::ItemId> MiningItem(CellTypeId material);
MiningResult MineCell(World &world, CellCoord cell, std::vector<items::DroppedItem> *drops = nullptr);
} // namespace pixel

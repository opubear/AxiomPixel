#include "Mining.h"

namespace pixel {
std::optional<items::ItemId> MiningItem(CellTypeId material) {
    using items::ItemId;
    switch (material) {
    case CellTypeId::Air: case CellTypeId::Water: case CellTypeId::Steam: case CellTypeId::Fire: case CellTypeId::Lava: return std::nullopt;
    case CellTypeId::Dirt: case CellTypeId::GroundSoil: case CellTypeId::GrassSoil: return ItemId::Soil;
    case CellTypeId::MossStone: case CellTypeId::Stone: return ItemId::Stone;
    case CellTypeId::CoalOre: return ItemId::Coal;
    case CellTypeId::CopperOre: return ItemId::CopperOre;
    case CellTypeId::IronOre: return ItemId::IronOre;
    case CellTypeId::TungstenOre: return ItemId::TungstenOre;
    case CellTypeId::GoldOre: return ItemId::GoldOre;
    case CellTypeId::Sand: return ItemId::Sand;
    case CellTypeId::Clay: return ItemId::Clay;
    case CellTypeId::Sandstone: return ItemId::Sandstone;
    case CellTypeId::Snow: return ItemId::Snow;
    case CellTypeId::Ice: return ItemId::Ice;
    case CellTypeId::Wood: return ItemId::Wood;
    case CellTypeId::Leaves: return ItemId::Leaves;
    case CellTypeId::LitTorch: case CellTypeId::UnlitTorch: return ItemId::Torch;
    }
    throw std::logic_error("material has no mining definition");
}
MiningResult MineCell(World &world, CellCoord cell, std::vector<items::DroppedItem> *drops) {
    const auto before = world.TryGetCell(cell.X, cell.Y);
    if (!before) return {MiningStatus::NotReady, {}};
    const auto item = MiningItem(before->Type);
    if (!item) return {MiningStatus::Blocked, {}};
    if (world.GetEnvironment().IsWaitingForBudget()) return {MiningStatus::NotReady, {}};
    if (drops && !items::PrepareDrop(*drops))
        return {MiningStatus::DropLimit, {}};
    if (!world.TryPrepareMaterialWrite({cell.X, cell.Y, 1, 1})) return {MiningStatus::NotReady, {}};
    std::optional<items::DroppedItem> drop;
    if (drops)
        drop = items::LaunchDrop({*item}, WorldPosition::FromCell(cell, {.5, .5}));
    if (world.TryRemoveMaterial(cell.X, cell.Y) != CellEditResult::Applied)
        throw std::logic_error("preflighted mining failed");
    if (!drop) return {MiningStatus::Applied, {}};
    drops->push_back(*drop);
    return {MiningStatus::Applied, items::ItemAmount{drop->Item.Item, 1}};
}
} // namespace pixel

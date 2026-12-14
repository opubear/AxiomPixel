#include "../Support/TestAccess.h"
#include "Runtime/Gameplay/Construction/DeviceCosts.h"
#include "Formula/Process/Program.h"
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace pixel;
using namespace pixel::items;

void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }

formula::process::ProgramArtifact DigProgram() {
    auto result = formula::process::Compile("inventory-test", "process 1; emit dig(cells(1)); await result within ticks(2);");
    if (const auto *error = std::get_if<formula::process::Diagnostic>(&result))
        throw std::runtime_error(error->Message);
    return std::get<formula::process::ProgramArtifact>(result);
}

void Step(GameSession &session, unsigned steps) {
    for (unsigned i = 0; i < steps; ++i)
        session.Tick(1.f / 60, {});
}

void MiningAndConstruction() {
    for (auto caller : {NativeCaller::Input, NativeCaller::Debug, NativeCaller::Driver}) {
        GameSession session;
        auto &world = testing::SessionAccess::World(session);
        auto &inventory = testing::SessionAccess::Inventory(session);
        const auto bag = session.PlayerInventory();
        world.FillRegion({14, 24, 16, 1}, {CellTypeId::Stone});
        const std::array materials{CellTypeId::Dirt, CellTypeId::GroundSoil, CellTypeId::GrassSoil,
            CellTypeId::Stone, CellTypeId::CoalOre, CellTypeId::CopperOre, CellTypeId::IronOre,
            CellTypeId::TungstenOre, CellTypeId::GoldOre, CellTypeId::Sand, CellTypeId::Clay,
            CellTypeId::MossStone, CellTypeId::Sandstone, CellTypeId::Snow, CellTypeId::Ice, CellTypeId::Wood, CellTypeId::Leaves};
        for (auto material : materials) {
            world.SetCell(20, 23, {material});
            const auto previousDrops = session.GetDroppedItems().size();
            const auto receipt = session.Execute(caller, api::MineRegion{{20, 23}, uint32_t(material)});
            const auto item = MiningItem(material);
            Check(item && receipt.Applied()
                    && std::get<api::MaterialResult>(receipt.Result).Dropped == ItemAmount{*item, 1}
                    && session.GetDroppedItems().size() == previousDrops + 1
                    && session.GetDroppedItems().back().Item == ItemRef{*item},
                  "mining one cell must drop one unit of its resource");
        }
        for (int i = 0; i < 4; ++i) {
            world.SetCell(20, 23, {i == 3 ? CellTypeId::CopperOre : CellTypeId::Stone});
            Check(session.Execute(caller, api::MineRegion{{20, 23}, {}}).Applied(), "construction mining failed");
        }
        Check(inventory.Inspect(bag).Quantity == 0 && session.GetDroppedItems().size() == materials.size() + 4,
              "mined material entered the inventory before pickup");
        Step(session, 64);
        testing::SessionAccess::SetPlayerPosition(session, WorldPosition::FromCells(19, 20));
        Step(session, 32);
        const auto before = inventory.Inspect(bag);
        Check(before.Quantity == materials.size() + 4 && session.GetDroppedItems().empty(),
              "approaching settled drops did not collect the full mining yield");
        const auto reserve = inventory.Reserve(before.Ref, ForceEmitterCost());
        Check(reserve.Status == Result::Applied, "picked-up materials cannot fund device cost");
        Check(inventory.Release(reserve.Id) == Result::Applied && inventory.Inspect(bag).Quantity == before.Quantity,
              "failed placement preflight must release all stock");
        const auto paid = inventory.Reserve(inventory.Reference(bag), ForceEmitterCost());
        Check(inventory.Consume(paid.Id) == Result::Applied && inventory.Inspect(bag).Quantity == before.Quantity - 6,
              "device cost did not consume exactly six items");
        const auto after = inventory.Inspect(bag);
        Check(inventory.Reserve(after.Ref, ForceEmitterCost()).Status == Result::InsufficientItems && inventory.Inspect(bag) == after,
              "short device cost partially consumed inventory");
    }
}

void FallSlideAndPickup() {
    GameSession session;
    auto &world = testing::SessionAccess::World(session);
    auto &inventory = testing::SessionAccess::Inventory(session);
    const auto bag = session.PlayerInventory();
    constexpr CellCoord origin{20, 23};
    world.FillRegion({14, 24, 16, 1}, {CellTypeId::Stone});
    world.SetCell(origin.X, origin.Y, {CellTypeId::Stone});
    const auto caller = session.CallerSession(NativeCaller::Driver);
    const api::ActionRequest request{session.WorldEpoch(), 1, api::MineRegion{{origin.X, origin.Y}, {}}};
    Check(session.Submit(caller, request).Applied() && session.Submit(caller, request).Applied()
            && session.GetDroppedItems().size() == 1 && inventory.Inspect(bag).Quantity == 0,
          "deduplicated mining should produce exactly one loose item");
    const auto spawned = session.GetDroppedItems().front();
    Check(spawned.Position.Cell() == origin && spawned.Velocity[1] < 0 && spawned.Velocity[0] != 0,
          "block did not spawn inside the mined cell with a launch impulse");

    session.Control(NativeCaller::Driver, api::SetPaused{true});
    Step(session, 10);
    Check(session.GetDroppedItems().front().Position.Local == spawned.Position.Local
            && session.GetDroppedItems().front().PickupDelay == spawned.PickupDelay,
          "pause advanced a drop or its pickup delay");
    session.Control(NativeCaller::Driver, api::SetPaused{false});
    Step(session, 5);
    const auto rising = session.GetDroppedItems().front();
    Check(rising.Position.RelativeCellsTo(origin)[1] < -.3 && rising.Velocity[1] < 0,
          "launched block did not rise");

    const auto saved = testing::SessionAccess::CaptureGameplay(session);
    const auto decoded = DecodeGameplayState(EncodeGameplayState(saved));
    GameSession restored;
    testing::SessionAccess::RestoreGameplay(restored, decoded, session.CurrentCommit().WorldId);
    const auto recovered = restored.GetDroppedItems().front();
    Check(recovered.Item == rising.Item && recovered.Position.Chunk == rising.Position.Chunk
            && recovered.Position.Local == rising.Position.Local && recovered.Velocity == rising.Velocity
            && recovered.PickupDelay == rising.PickupDelay, "checkpoint changed an airborne drop");

    double landingX = 0;
    bool landed = false;
    for (int i = 0; i < 64; ++i) {
        Step(session, 1);
        const auto &drop = session.GetDroppedItems().front();
        const auto point = drop.Position.RelativeCellsTo(origin);
        if (!landed && drop.Velocity[1] == 0 && point[1] > .6) {
            landed = true;
            landingX = point[0];
        }
    }
    const auto settled = session.GetDroppedItems().front();
    const auto point = settled.Position.RelativeCellsTo(origin);
    Check(landed && std::abs(point[1] - .68) < .01 && settled.Velocity == std::array<float, 2>{},
          "block did not settle on terrain");
    Check(std::abs(point[0] - landingX) > .02 && std::abs(point[0] - landingX) < .6,
          "landed block did not slide slightly before stopping");
    Step(session, 4);
    Check(session.GetDroppedItems().front().Position.Local == settled.Position.Local,
          "resting block kept drifting");

    const auto wallX = settled.Position.Cell().X - 1;
    const WorldRect wall{wallX, 18, 1, 6};
    world.FillRegion(wall, {CellTypeId::Stone});
    testing::SessionAccess::SetPlayerPosition(session, WorldPosition::FromCells(double(wallX) - 2.25, 20));
    Step(session, 20);
    Check(inventory.Inspect(bag).Quantity == 0
            && session.GetDroppedItems().front().Position.Local == settled.Position.Local,
          "attraction moved or collected an item through a wall");
    world.FillRegion(wall, {});

    const std::array fill{ItemAmount{ItemId::Soil, 4096}};
    Check(inventory.Add(inventory.Reference(bag), fill) == Result::Applied, "full bag fixture failed");
    world.SetCell(26, 23, {CellTypeId::CoalOre});
    Check(session.Execute(NativeCaller::Input, api::MineRegion{{26, 23}, {}}).Applied()
            && session.GetDroppedItems().size() == 2 && inventory.Inspect(bag).Quantity == 4096,
          "full inventory stopped excavation");
    testing::SessionAccess::SetPlayerPosition(session, WorldPosition::FromCells(18 + point[0], 20));
    Step(session, 1);
    Check(session.GetDroppedItems().size() == 2
            && session.GetDroppedItems().front().Position.Local == settled.Position.Local,
          "a full bag attracted or lost a nearby drop");
    Check(session.Execute(NativeCaller::Input, api::PlaceMaterial{{40, 20}}).Applied(), "could not free one bag slot");
    Step(session, 1);
    const auto &attracted = session.GetDroppedItems().front();
    Check(session.GetDroppedItems().size() == 2 && inventory.Inspect(bag).Quantity == 4095
            && attracted.Position.Local[0] < settled.Position.Local[0]
            && attracted.Position.Local[1] < settled.Position.Local[1],
          "free capacity should lift the drop toward the player before collecting it");
    Step(session, 32);
    Check(session.GetDroppedItems().size() == 1 && inventory.Inspect(bag).Quantity == 4096
            && inventory.Inspect(bag).Stacks.back().Item == ItemId::Stone,
          "free bag capacity did not collect the resting drop");
    Check(session.Control(NativeCaller::Driver, api::ResetWorld{}).Succeeded() && session.GetDroppedItems().empty(),
          "world reset retained loose items");
}

void FormulaDrops() {
    World world(64, 64);
    std::vector<DroppedItem> drops;
    FormulaBridge bridge;
    bridge.BindPlayerDrops(drops);
    bridge.ApplyProcess(DigProgram());
    world.SetCell(20, 20, {CellTypeId::CopperOre});
    Check(bridge.Cast(world, WorldPosition::FromCells(20.5, 20.5), 0)
            && world.GetCell(20, 20).Type == CellTypeId::Air && drops.size() == 1
            && drops.front().Item == ItemRef{ItemId::CopperOre}, "player formula did not release a mining drop");

    world.SetCell(20, 19, {CellTypeId::Stone});
    world.SetCell(19, 20, {CellTypeId::CoalOre});
    world.SetCell(20, 20, {CellTypeId::CopperOre});
    world.SetCell(19, 19, {CellTypeId::Stone});
    Check(bridge.Cast(world, WorldPosition::FromCells(20.5, 20.5), 0)
            && bridge.ProcessReceipts().back().ChangedCells == 3 && drops.size() == 4
            && world.GetCell(19, 19).Type == CellTypeId::Stone,
          "area excavation did not produce one drop per removed cell");
    Check(drops[1].Item == ItemRef{ItemId::Stone} && drops[1].Position.Cell() == CellCoord{20, 19}
            && drops[2].Item == ItemRef{ItemId::Coal} && drops[2].Position.Cell() == CellCoord{19, 20}
            && drops[3].Item == ItemRef{ItemId::CopperOre} && drops[3].Position.Cell() == CellCoord{20, 20},
          "area excavation did not produce the corresponding resource at each removed cell");

    ProcessCarrier carrier;
    carrier.Kind = ProcessCarrierKind::NaturalSource;
    carrier.Origin = WorldPosition::FromCells(20.5, 20.5);
    carrier.Scope = world.GetSimulationBounds();
    world.SetCell(20, 20, {CellTypeId::Stone});
    Check(bridge.CastCarrier(world, carrier) && world.GetCell(20, 20).Type == CellTypeId::Air
            && drops.size() == 4, "natural excavation released player rewards");

    drops.resize(DroppedItem::MaximumCount);
    world.SetCell(20, 20, {CellTypeId::CopperOre});
    Check(bridge.Cast(world, WorldPosition::FromCells(20.5, 20.5), 0)
            && world.GetCell(20, 20).Type == CellTypeId::CopperOre
            && bridge.ProcessReceipts().back().Refusal == ProcessRefusal::Capacity,
          "formula lost ore when the world ran out of loose item slots");
}

void PartialDiskOrder() {
    World world(64, 64);
    std::vector<DroppedItem> drops(DroppedItem::MaximumCount - 1);
    world.SetCell(20, 19, {CellTypeId::Stone});
    world.SetCell(19, 20, {CellTypeId::CopperOre});
    const auto result = FormulaWorldAdapter::Dig(world, WorldPosition::FromCells(20.5, 20.5), 1, &drops);
    Check(result.Applied == 1 && result.DropLimit == 1 && world.GetCell(20, 19).Type == CellTypeId::Air
            && drops.back().Item == ItemRef{ItemId::Stone} && world.GetCell(19, 20).Type == CellTypeId::CopperOre,
          "partial excavation must preserve excess terrain and choose drops in cell order");
}
} // namespace

int main() {
    try {
        MiningAndConstruction();
        FallSlideAndPickup();
        FormulaDrops();
        PartialDiskOrder();
        std::cout << "Pixel inventory gameplay passed\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

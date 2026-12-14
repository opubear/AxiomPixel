#include "HandheldItem.h"
#include "Runtime/Gameplay/Garden/ForceGardenProgram.h"
#include "Runtime/Gameplay/GameSession/GameSession.h"
#include "Runtime/Gameplay/FormulaBridge/DefaultProcess.h"
#include "Runtime/Gameplay/FormulaBridge/FormulaConfiguration.h"
#include <algorithm>
#include <cmath>

namespace pixel {
api::ActionReceipt GameSession::UseHeldItem(const api::UseHeldItem &action, api::RequestKey request) {
    api::ActionReceipt result;
    if (!action.Item || !Inventory.ContainsItem(PlayerBag, *action.Item)) {
        result.Rejection = api::Reason::InsufficientItems;
        return result;
    }
    if (!GetPlayer()) {
        result.Rejection = api::Reason::NotReady;
        return result;
    }
    const auto target = WorldPosition::FromCell({action.Target.AnchorCell.X, action.Target.AnchorCell.Y}, action.Target.Offset);
    const items::ItemUseContext context{
        [&](uint32_t material) {
            if (CellTypeId(material) == CellTypeId::LitTorch) {
                auto cell = target.Cell();
                const auto aimed = GameWorld.TryGetCell(cell.X, cell.Y);
                if (aimed && BlocksCharacter(aimed->Type)) --cell.Y;
                return Dispatch(api::PlaceMaterial{{cell.X, cell.Y}, material}, request);
            }
            const auto &body = *GetPlayer();
            const auto origin = body.GetWorldPosition();
            const auto reference = origin.Cell();
            const auto player = origin.RelativeTo(reference), aim = target.RelativeTo(reference);
            const bool left = aim[0] < player[0] + body.Size[0] * .5f;
            // Choose the first complete cell outside the body. A half-cell
            // offset can still intersect it when the player stands between cells.
            const auto cellOrigin = body.CellOrigin();
            const double edge = double(body.X + (left ? 0.f : body.Size[0])) / CentimetersPerCell;
            const CellCoord cell{
                cellOrigin.X + int64_t(left ? std::floor(edge) - 1 : std::ceil(edge)),
                cellOrigin.Y + int64_t(std::floor(double(body.Y + body.Size[1] * .5f) / CentimetersPerCell))};
            return Dispatch(api::PlaceMaterial{{cell.X, cell.Y}, material}, request);
        },
        [&](const items::ItemInstance &item) {
            api::ActionReceipt cast;
            cast.Rejection = ActivateAt(target, request, &item);
            cast.Message = FormulaError;
            if (cast.Rejection == api::Reason::None) {
                const auto stats = Formulas.Stats();
                cast.Result = api::ActivationResult{Epoch, Formulas.LastActivationId(), items::ItemProgram(item),
                                                    stats.Roots, stats.Projectiles, stats.Pending};
            }
            return cast;
        }};
    return items::MakeHandheldItem(Inventory, PlayerBag, *action.Item)->Use(context);
}

api::ControlReceipt GameSession::DropWoodenStick(NativeCaller caller) {
    if (Worker && !Worker->IsCurrent())
        return Worker->Invoke([&] { return DropWoodenStick(caller); });
    if (caller == NativeCaller::Input)
        return {api::ControlStatus::Rejected, api::Reason::PermissionDenied, "Debug command only"};
    const auto reason = PrepareWorldMutation();
    if (reason != api::Reason::None)
        return {api::ControlStatus::Rejected, reason, api::ReasonName(reason)};
    if (!GetPlayer()) return {api::ControlStatus::Rejected, api::Reason::NotReady, "Player unavailable"};

    auto position = GetPlayer()->GetWorldPosition();
    position.Local[0] += GetPlayer()->Size[0] + CellsToCentimeters(4.5f);
    position.Local[1] += GetPlayer()->Size[1] - CellsToCentimeters(.5f);
    position.Normalize();
    const auto cell = position.Cell();
    const auto material = GameWorld.TryGetCell(cell.X, cell.Y);
    if (!GameWorld.GetSimulationBounds().Contains(cell) || !material)
        return {api::ControlStatus::Rejected, api::Reason::NotReady, "Drop position is not loaded"};
    if (material->Type != CellTypeId::Air || Machines.FindAt(cell.X, cell.Y))
        return {api::ControlStatus::Rejected, api::Reason::Blocked, "Drop position is blocked"};

    if (!items::PrepareDrop(DroppedItems))
        return {api::ControlStatus::Rejected, api::Reason::LimitExceeded, "Too many dropped items"};
    items::ItemRef item;
    const auto created = Inventory.CreateStick(Inventory.Reference(GroundBag), DefaultPlayerProcess(), item);
    if (created == items::Result::CapacityExceeded)
        return {api::ControlStatus::Rejected, api::Reason::LimitExceeded, "Too many dropped items"};
    if (created != items::Result::Applied) throw std::logic_error("invalid ground inventory");
    DroppedItems.push_back(items::LaunchDrop(item, WorldPosition::FromCell(cell, {.5, .5})));
    CommitChange();
    return {api::ControlStatus::Applied};
}

void GameSession::StepDroppedItems() {
    if (DroppedItems.empty())
        return;
    constexpr float dt = float(SimulationCoordinator::StepSeconds);
    constexpr float attractionRange = CellsToCentimeters(3.f);
    constexpr float collectionRange = CellsToCentimeters(.45f);
    const auto terrain = GameWorld.ReadState();
    const auto *player = GetPlayer();
    if (!player) {
        for (auto &drop : DroppedItems)
            drop.Step(terrain, dt, std::nullopt);
        return;
    }

    auto center = player->GetWorldPosition();
    center.Local[0] += player->Size[0] * .5f;
    center.Local[1] += player->Size[1] * .5f;
    center.Normalize();
    const auto reference = center.Cell();
    const auto target = center.RelativeTo(reference);
    const auto offsetToPlayer = [&](const items::DroppedItem &drop) {
        const auto point = drop.Position.RelativeTo(reference);
        return std::array{target[0] - point[0], target[1] - point[1]};
    };
    const auto unobstructed = [&](const items::DroppedItem &drop) {
        return FormulaWorldAdapter::Sweep(GameWorld, drop.Position, center, 0).Kind == FormulaContactKind::None;
    };

    for (auto &drop : DroppedItems) {
        std::optional<std::array<float, 2>> pull;
        if (!drop.PickupDelay) {
            const auto offset = offsetToPlayer(drop);
            const auto dx = std::max(0.f, std::abs(offset[0]) - player->Size[0] * .5f);
            const auto dy = std::max(0.f, std::abs(offset[1]) - player->Size[1] * .5f);
            if (std::hypot(dx, dy) <= attractionRange && Inventory.HasRoomForOne(PlayerBag, drop.Item) && unobstructed(drop))
                pull = offset;
        }
        drop.Step(terrain, dt, pull);
    }

    std::erase_if(DroppedItems, [&](const auto &drop) {
        if (drop.PickupDelay)
            return false;
        const auto offset = offsetToPlayer(drop);
        if (std::hypot(offset[0], offset[1]) > collectionRange
            || !Inventory.HasRoomForOne(PlayerBag, drop.Item) || !unobstructed(drop))
            return false;
        const items::ItemAmount amount{drop.Item.Item, 1};
        const auto transfer = drop.IsResource() ? Inventory.Add(Inventory.Reference(PlayerBag), {&amount, 1})
            : Inventory.TransferInstance(Inventory.Reference(GroundBag), Inventory.Reference(PlayerBag), drop.Item);
        if (transfer != items::Result::Applied)
            throw std::logic_error("preflighted dropped item transfer failed");
        return true;
    });
}

ApplyProgramResult GameSession::CopyGardenFormula(uint64_t epoch, api::Cell source,
                                                std::optional<items::ItemRef> held, uint64_t version) {
    if (Worker && !Worker->IsCurrent())
        return Worker->Invoke([&] { return CopyGardenFormula(epoch, source, held, version); });
    if (epoch != Epoch) return {api::Reason::StaleEpoch, {}, "World changed"};
    const auto reason = PrepareWorldMutation();
    if (reason != api::Reason::None) return {reason, {}, api::ReasonName(reason)};
    if (DeferredPublication || Simulation.HasPendingStep() || !PendingActions.empty())
        return {api::Reason::NotReady, {}, "Wait for the pending action"};
    const auto *item = held ? Inventory.FindInstance(PlayerBag, *held) : nullptr;
    if (!item) return {api::Reason::InsufficientItems, {}, "Hold a wooden stick"};
    if (item->FormulaVersion != version) return {api::Reason::StaleProgram, {}, "Stick changed"};
    const auto player = Characters.PlayerSnapshot();
    if (!Garden.Enabled || !Garden.CrystalEnabled || source != api::Cell{GardenCrystalX, Garden.SurfaceY - 4}
        || !player || !Knowledge.HasObserved(player->Id.Value, source))
        return {api::Reason::PreconditionFailed, {}, "Inspect the cyan crystal first"};
    const auto distance = player->GetWorldPosition().RelativeCellsTo({source.X, source.Y});
    if (std::hypot(distance[0], distance[1]) > 10 || !GameWorld.GetSimulationBounds().Contains({source.X, source.Y})
        || !Formulas.HasCarrier(ProcessCarrierKind::NaturalSource, GardenCrystalSubject))
        return {api::Reason::Blocked, {}, "Approach the active crystal"};
    if (Inventory.SetFormula(Inventory.Reference(PlayerBag), *held, ForceGardenProgram()) != items::Result::Applied)
        throw std::logic_error("owned stick could not receive the crystal formula");
    CommitChange();
    return {api::Reason::None, items::ItemProgram(*Inventory.FindInstance(PlayerBag, *held)), {}};
}

ApplyProgramResult GameSession::ApplyHeldProcess(NativeCaller caller, items::ItemRef item,
                                                const formula::process::ProgramArtifact &program) {
    if (Worker && !Worker->IsCurrent())
        return Worker->Invoke([&] { return ApplyHeldProcess(caller, item, program); });
    if (caller == NativeCaller::Input) return {api::Reason::PermissionDenied, {}, "PermissionDenied"};
    const auto reason = PrepareWorldMutation();
    if (reason != api::Reason::None) return {reason, {}, api::ReasonName(reason)};
    if (!Inventory.FindInstance(PlayerBag, item))
        return {api::Reason::InsufficientItems, {}, "Hold a wooden stick to edit its formula"};
    if (Inventory.SetFormula(Inventory.Reference(PlayerBag), item, program) != items::Result::Applied)
        throw std::logic_error("owned stick could not receive its formula");
    CommitChange();
    return {api::Reason::None, items::ItemProgram(*Inventory.FindInstance(PlayerBag, item)), {}};
}

ApplyProgramResult GameSession::ConfigureHeldFormula(uint64_t epoch, items::ItemRef item, uint64_t version,
                                                      const FormulaConfiguration &configuration) {
    if (Worker && !Worker->IsCurrent())
        return Worker->Invoke([&] { return ConfigureHeldFormula(epoch, item, version, configuration); });
    const auto reject = [](api::Reason reason) { return ApplyProgramResult{reason, {}, api::ReasonName(reason)}; };
    if (epoch != Epoch)
        return reject(api::Reason::StaleEpoch);
    const auto reason = WriteRejection();
    if (reason != api::Reason::None)
        return reject(reason);
    if (DeferredPublication || Simulation.HasPendingStep() || !PendingActions.empty())
        return reject(api::Reason::NotReady);
    const auto *stick = Inventory.FindInstance(PlayerBag, item);
    if (!stick || !stick->Formula)
        return reject(api::Reason::InsufficientItems);
    if (stick->FormulaVersion != version)
        return reject(api::Reason::StaleProgram);
    if (ReadFormulaConfiguration(*stick->Formula) == configuration)
        return {api::Reason::None, items::ItemProgram(*stick), {}};
    if (version == UINT64_MAX - 1)
        return reject(api::Reason::LimitExceeded);
    const auto program = BuildConfiguredFormula(configuration);
    if (!program)
        return reject(api::Reason::InvalidProgram);
    if (const auto rejected = PrepareWorldMutation(); rejected != api::Reason::None)
        return reject(rejected);
    if (Inventory.SetFormula(Inventory.Reference(PlayerBag), item, *program) != items::Result::Applied)
        throw std::logic_error("owned stick could not receive its configuration");
    CommitChange();
    return {api::Reason::None, items::ItemProgram(*Inventory.FindInstance(PlayerBag, item)), {}};
}
} // namespace pixel

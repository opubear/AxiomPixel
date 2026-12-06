#include "ForceGardenUI.h"
#include "Runtime/Gameplay/Garden/ForceGardenProgram.h"
#include "Dev/Debug/Garden/GardenAidProgram.h"
#include "Runtime/Gameplay/WorldWill/WorldWill.h"
#include "Runtime/Render/GamePresentation.h"
#include "imgui.h"
#include <algorithm>
#include <stdexcept>

namespace pixel {
namespace {
const char *ConditionReason(GardenCondition condition) {
    switch (condition) {
    case GardenCondition::OutsideActiveArea: return "Frozen: outside the active island (no catch-up).";
    case GardenCondition::Obstructed: return "Blocked: the bed needs air and solid ground below.";
    case GardenCondition::NeedsForce: return "Needs rightward force: below +1800 cells/s^2.";
    case GardenCondition::ExcessForce: return "Too much force: above +5400 cells/s^2.";
    case GardenCondition::Growing: return "Growing: air, support and force are suitable.";
    case GardenCondition::Mature: return "Mature: accumulated 180 healthy steps.";
    }
    throw std::logic_error("unknown garden condition");
}

void DrawBed(const char *label, int64_t x, const ForceGardenObservation &garden,
             const GardenSample &sample, uint32_t growth) {
    ImGui::Text("%s (%lld, %lld): %u / %u steps", label, static_cast<long long>(x),
                static_cast<long long>(garden.State.SurfaceY - 1), growth, GardenMatureSteps);
    ImGui::ProgressBar(float(growth) / GardenMatureSteps, {-1, 0});
    if (sample.Sampled)
        ImGui::Text("Horizontal acceleration: %+.1f cells/s^2", sample.HorizontalAcceleration);
    else
        ImGui::TextDisabled("Horizontal acceleration: not sampled");
    ImGui::TextWrapped("%s", ConditionReason(sample.Condition));
}

void RecordAction(ForceGardenUIState &state, const char *operation, const api::ActionReceipt &receipt) {
    state.QueuedActions.clear();
    state.QueuedOperation = operation;
    if (receipt.Queued()) state.QueuedActions.push_back(receipt.Key);
    state.Receipt = std::string(operation) + (receipt.Queued() ? ": Queued. " : receipt.Applied() ? ": Applied. " : ": Rejected. ") + receipt.Message;
}

void RefreshActionStatus(GameSession &session, ForceGardenUIState &state) {
    if (state.QueuedActions.empty()) return;
    for (const auto &key : state.QueuedActions) {
        const auto receipt = session.FindAction(key);
        if (receipt && receipt->Queued()) return;
        if (!receipt || !receipt->Applied()) {
            state.Receipt = state.QueuedOperation + ": " + (receipt ? receipt->Message : "World replaced or result expired.");
            state.QueuedActions.clear();
            return;
        }
    }
    state.Receipt = state.QueuedOperation + ": Applied. " + std::to_string(state.QueuedActions.size()) + " commands completed.";
    state.QueuedActions.clear();
}

void MineSupply(GameSession &session, int64_t first, int64_t last, int64_t y, ForceGardenUIState &state) {
    auto &status = state.Receipt;
    state.QueuedActions.clear();
    state.QueuedOperation = "Mining";
    uint32_t collected = 0, queued = 0;
    for (int64_t x = first; x <= last; ++x) {
        const auto receipt = session.Execute(NativeCaller::Debug, api::MineRegion{{x, y}, {}});
        if (receipt.Queued()) { ++queued; state.QueuedActions.push_back(receipt.Key); continue; }
        if (!receipt.Applied()) {
            status = "Mining stopped after " + std::to_string(collected) + " cells: " + receipt.Message;
            state.QueuedActions.clear();
            return;
        }
        collected += std::get<api::MaterialResult>(receipt.Result).Changed;
    }
    status = queued ? "Mining: Queued " + std::to_string(queued) + " cells for the next simulation step."
                    : "Mining: Applied. Collected " + std::to_string(collected) + " resource cells into player inventory.";
}
const char *RequestStatusName(will::RequestStatus status) {
    switch (status) {
    case will::RequestStatus::Accepted: return "Accepted";
    case will::RequestStatus::Closed: return "Closed";
    case will::RequestStatus::Capacity: return "Capacity";
    case will::RequestStatus::NotReady: return "NotReady";
    case will::RequestStatus::InvalidGoal: return "InvalidGoal";
    case will::RequestStatus::ObservationDenied: return "ObservationDenied";
    case will::RequestStatus::ModelBusy: return "ModelBusy";
    }
    throw std::logic_error("unknown world will request status");
}

void DrawPrayer(const api::PrayerRecord &prayer, will::WorldWill &worldWill, std::string &receipt) {
    ImGui::Text("Prayer #%llu: %s", static_cast<unsigned long long>(prayer.Id), will::DecisionStateName(prayer.State));
    ImGui::TextDisabled("Observed tick %llu / revision %llu; resolved tick %llu / revision %llu",
        static_cast<unsigned long long>(prayer.ObservedAt.Tick), static_cast<unsigned long long>(prayer.ObservedAt.Revision),
        static_cast<unsigned long long>(prayer.ResolvedAt.Tick), static_cast<unsigned long long>(prayer.ResolvedAt.Revision));
    ImGui::Text("Scope: (%lld, %lld), %u x %u cells", static_cast<long long>(prayer.Scope.Origin.X),
        static_cast<long long>(prayer.Scope.Origin.Y), prayer.Scope.Width, prayer.Scope.Height);
    ImGui::TextWrapped("Player prayer: %s", prayer.Prayer.empty() ? "(none; fixed home-aid request)" : prayer.Prayer.c_str());
    if (prayer.State == api::DecisionState::Thinking)
        ImGui::TextUnformatted("Status: awaiting a decision or a committed game action.");
    else if (prayer.State == api::DecisionState::Applied)
        ImGui::TextUnformatted("Status: action occurred; current lease is shown below.");
    else if (prayer.State == api::DecisionState::Rejected)
        ImGui::TextUnformatted("Status: rejected by the game.");
    else ImGui::TextUnformatted("Status: finished without a game action.");
    if (!prayer.Explanation.empty()) ImGui::TextWrapped("Model explanation: %s", prayer.Explanation.c_str());
    if (prayer.State == api::DecisionState::Thinking) {
        const auto label = "Cancel prayer##" + std::to_string(prayer.Id);
        if (ImGui::Button(label.c_str()))
            receipt = worldWill.CancelPrayer(prayer.Id, prayer.ObservedAt)
                ? "Prayer cancellation requested; waiting for a safe committed result."
                : "Prayer is no longer cancellable in this world.";
    }
    if (prayer.Action) {
        ImGui::Text("Action request #%llu: %s", static_cast<unsigned long long>(prayer.Action->Sequence),
            prayer.State == api::DecisionState::Applied ? "Applied" : api::ReasonName(prayer.Rejection));
        if (prayer.State == api::DecisionState::Applied) {
            ImGui::Text("Created instance #%llu; facts #%llu + %u", static_cast<unsigned long long>(prayer.InstanceId),
                static_cast<unsigned long long>(prayer.Facts.FirstSequence), prayer.Facts.Count);
            ImGui::Text("History evidence #%llu", static_cast<unsigned long long>(prayer.EvidenceSequence));
        }
    } else ImGui::TextDisabled("No committed game action.");
}

void DrawWorldWillState(const api::GameplayObservation &published, will::WorldWill &worldWill, std::string &receipt) {
    const auto &memory = published.WorldWill;
    ImGui::Text("Aid accepted: %llu; autonomy: %s", static_cast<unsigned long long>(memory.AidAccepted),
        memory.AutonomyChosen ? "chosen" : "not chosen");
    ImGui::Text("Authority v%llu; free aid slots: %u", static_cast<unsigned long long>(published.AuthorityVersion),
        published.InterventionSlots.Available);
    ImGui::Text("Global permission: observe %s / intervene %s", published.AllowObservation ? "yes" : "no",
        published.AllowIntervention ? "yes" : "no");
    if (!memory.Records.empty()) {
        DrawPrayer(memory.Records.back(), worldWill, receipt);
        if (memory.Records.size() > 1 && ImGui::TreeNode("Earlier prayers")) {
            for (size_t i = 0; i + 1 < memory.Records.size(); ++i) DrawPrayer(memory.Records[i], worldWill, receipt);
            ImGui::TreePop();
        }
    }
    size_t instances = 0;
    for (const auto &process : published.Processes) {
        if (process.Carrier != api::CarrierKind::Intervention) continue;
        ++instances;
        ImGui::Text("Aid lease instance #%llu: %s; active %llu steps", static_cast<unsigned long long>(process.InstanceId),
            process.Suspended ? "suspended" : "running", static_cast<unsigned long long>(process.ActiveSteps));
        for (const auto &source : published.FieldSources) {
            if (source.OwnerInstance != process.InstanceId) continue;
            ImGui::Text("Aid field #%llu: %s; radius %.1f; remaining %llu steps",
                static_cast<unsigned long long>(source.Handle), source.Contributing ? "active" : "inactive",
                source.RadiusCells, static_cast<unsigned long long>(source.RemainingSteps));
            ImGui::Text("Aid acceleration: (%+.1f, %+.1f) cells/s^2", source.AccelerationCellsPerSecondSquared[0],
                source.AccelerationCellsPerSecondSquared[1]);
        }
    }
    if (!instances) ImGui::TextDisabled("Aid lease: no live instance.");
}

void DrawHomeAid(GameSession &session, will::WorldWill &worldWill, const api::GameplayObservation &published,
                 const api::DeviceObservation &device, ForceGardenUIState &state) {
    auto &receipt = state.Receipt;
    ImGui::Separator();
    ImGui::TextWrapped("5. Request temporary help at this emitter, or install protection to choose autonomy. Protection blocks observation and intervention only while the emitter is enabled; it also revokes an existing aid lease.");
    const auto modelName = worldWill.ModelName();
    ImGui::Text("Model adapter: %.*s", int(modelName.size()), modelName.data());
    ImGui::InputText("Prayer text", state.Prayer.data(), state.Prayer.size());
    ImGui::TextDisabled("Player text: %zu / %zu bytes. Target, program and permissions stay fixed.",
        std::char_traits<char>::length(state.Prayer.data()), api::WorldWillMemory::PrayerBytes);
    if (ImGui::Button("Pray for home aid")) {
        const auto applied = session.ApplyProcess(NativeCaller::Debug, GardenAidProgram());
        if (!applied) receipt = "Home prayer: program rejected. " + applied.Message;
        else {
            const api::Rect scope{{device.Anchor.X - 16, device.Anchor.Y - 16}, 34, 34};
            const auto request = worldWill.Request({scope, device.Anchor, device.Ref.Id, state.Prayer.data()});
            receipt = std::string("Home prayer: ") + RequestStatusName(request.Status) + ".";
            if (request.Status == will::RequestStatus::Accepted)
                receipt += " Request accepted. The result will appear here after the game processes the proposal.";
        }
    }
    const auto protection = std::find_if(published.Protections.begin(), published.Protections.end(),
        [&](const auto &value) { return value.DeviceId == device.Ref.Id; });
    const bool installed = protection != published.Protections.end();
    ImGui::Text("Home protection: %s; coverage %s", installed ? "installed" : "absent",
        installed && protection->Active ? "active" : "inactive");
    if (ImGui::Button(installed ? "Remove home protection" : "Install home protection"))
        RecordAction(state, "Home protection", session.Execute(NativeCaller::Debug, api::SetDeviceProtection{device.Ref, !installed}));
    if (installed)
        ImGui::Text("Protection: (%lld, %lld), %u x %u cells", static_cast<long long>(protection->Region.Origin.X),
            static_cast<long long>(protection->Region.Origin.Y), protection->Region.Width, protection->Region.Height);
}
} // namespace

void DrawForceGardenUI(GameSession &session, const GamePresentation &presentation, will::WorldWill &worldWill,
                      ForceGardenUIState &state, std::optional<items::ItemRef> held) {
    RefreshActionStatus(session, state);
    auto &receipt = state.Receipt;
    if (!ImGui::CollapsingHeader("Force garden"))
        return;
    ImGui::TextWrapped("Observe the wild crystal, reproduce its force at the home bed, then sustain growth with a coal-powered emitter.");
    ImGui::TextWrapped(session.IsPersistent()
        ? "Creating a garden saves the current world before replacing it."
        : "Creating a garden replaces the current world. Its progress will be lost.");
    if (ImGui::Button(session.IsPersistent() ? "Save and create force garden" : "Replace world with force garden")) {
        const auto result = session.Control(NativeCaller::Debug, api::CreateForceGarden{});
        if (result.Status == api::ControlStatus::Replaced)
            receipt = "Force garden created.";
        else if (result.Status == api::ControlStatus::Deferred)
            receipt = "Creation deferred. " + result.Message;
        else
            receipt = "Could not create the force garden. " + result.Message;
    }
    const auto &published = presentation.PublishedGameplay();
    if (published && published->Garden) {
        const auto &garden = *published->Garden;
        const auto y = garden.State.SurfaceY;
        ImGui::TextDisabled("Frame: epoch %llu / tick %llu / revision %llu",
            static_cast<unsigned long long>(published->Stamp.WorldEpoch),
            static_cast<unsigned long long>(published->Stamp.Tick),
            static_cast<unsigned long long>(published->Stamp.Revision));
        ImGui::Text("Crystal (%lld, %lld): %s", static_cast<long long>(GardenCrystalX),
            static_cast<long long>(y - 4), garden.State.CrystalEnabled ? "enabled" : "disabled by Clear running");
        ImGui::TextWrapped("1. Inspect the cyan crystal and wild bed. F1 shows force direction; F2 shows this panel. The crystal repeats every 600 steps without fuel.");
        DrawBed("Wild bed", GardenWildX, garden, garden.Wild, garden.State.WildGrowth);
        DrawBed("Home bed", GardenHomeX, garden, garden.Home, garden.State.HomeGrowth);
        ImGui::TextWrapped("Growth needs air, solid support below, and rightward acceleration +1800..+5400 cells/s^2 for 180 successful steps (3 active seconds). Progress is retained when conditions fail.");

        ImGui::Separator();
        ImGui::TextWrapped("2. Equip the crystal's exact program on your held wooden stick. Walk within 8 cells of the home bed (%lld, %lld), then left-click toward it. The temporary field starts in front of the player; the click only aims it.",
            static_cast<long long>(GardenHomeX), static_cast<long long>(y - 1));
        const auto *stick = held ? session.GetInventory().FindInstance(session.PlayerInventory(), *held) : nullptr;
        ImGui::BeginDisabled(!stick || !session.CanEditWorld());
        if (ImGui::Button("Apply crystal program")) {
            const auto result = session.ApplyHeldProcess(NativeCaller::Debug, *held, ForceGardenProgram());
            receipt = result ? "Apply crystal program: Applied to your held stick. Stand near the home bed and left-click toward it; other sticks and existing instances keep their programs."
                             : "Apply crystal program: Rejected. " + result.Message;
        }
        ImGui::EndDisabled();
        if (!stick)
            ImGui::TextDisabled("Use Drop wooden stick, walk over it to pick it up, then select its quick slot.");
        else if (!session.CanEditWorld())
            ImGui::TextDisabled("Resume the game and finish world loading to equip the crystal program.");
        if (ImGui::TreeNode("Crystal program source")) {
            ImGui::TextUnformatted(ForceGardenSource);
            ImGui::TreePop();
        }

        ImGui::Separator();
        ImGui::TextWrapped("3. Mine the marked supply row at Y=%lld: X=516..519 stone, 520..521 copper ore, 522..537 coal. These buttons mine real cells.", static_cast<long long>(y + 2));
        if (ImGui::Button("Mine build materials")) MineSupply(session, 516, 521, y + 2, state);
        if (ImGui::Button("Mine 16 coal")) MineSupply(session, 522, 537, y + 2, state);
        ImGui::TextWrapped("4. Build at (%lld, %lld), supply 8 coal, then enable. Cost: 4 stone + 2 copper ore; 1 coal / 30 active steps. The outlet reaches the home bed.",
            static_cast<long long>(GardenDeviceX), static_cast<long long>(y - 2));
        if (ImGui::Button("Build home emitter"))
            RecordAction(state, "Build home emitter", session.Execute(NativeCaller::Debug, api::PlaceDevice{{GardenDeviceX, y - 2}}));
        const auto device = std::find_if(published->Devices.begin(), published->Devices.end(), [&](const auto &value) {
            return value.Anchor == api::Cell{GardenDeviceX, y - 2};
        });
        if (device != published->Devices.end()) {
            ImGui::Text("Home emitter: %s; fuel %u coal", DeviceStateName(device->State), device->Fuel.value_or(0));
            const auto reason = api::DeviceStateReason(device->State);
            ImGui::TextWrapped("%.*s", int(reason.size()), reason.data());
            if (ImGui::Button("Supply home 8 coal"))
                RecordAction(state, "Supply home 8 coal", session.Execute(NativeCaller::Debug, api::SupplyDevice{device->Ref, 8}));
            if (ImGui::Button(device->Enabled ? "Disable home emitter" : "Enable home emitter"))
                RecordAction(state, "Toggle home emitter", session.Execute(NativeCaller::Debug, api::SetDeviceEnabled{device->Ref, !device->Enabled}));
            DrawHomeAid(session, worldWill, *published, *device, state);
        }
        DrawWorldWillState(*published, worldWill, receipt);
        ImGui::TextWrapped("Leaving the active island freezes both beds and their sources. Clear running also disables the natural crystal; create a new garden to restart it.");
    }
    if (!receipt.empty()) ImGui::TextWrapped("Last garden operation: %s", receipt.c_str());
}
} // namespace pixel

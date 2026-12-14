#include "FormulaDebugUI.h"
#include "Dev/Debug/Formula/FormulaPresets.h"
#include "Runtime/Gameplay/GameSession/GameSession.h"
#include "Runtime/Gameplay/FormulaBridge/FormulaWorldAdapter.h"
#include "Runtime/Gameplay/FormulaBridge/ProcessExample.h"
#include "imgui.h"
#include <algorithm>

namespace pixel {
void FormulaDebugUI::LoadSource(std::string_view source) {
    ProcessText.fill(0);
    std::copy_n(source.begin(), std::min(source.size(), ProcessText.size() - 1), ProcessText.begin());
    ProcessDraft.SetSource(ProcessText.data());
    Status.clear();
}

void FormulaDebugUI::DrawExamples() {
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10);
    if (!ImGui::BeginCombo("Load example", "Choose source"))
        return;
    for (const auto &preset : FormulaPresets()) {
        if (ImGui::Selectable(preset.Name))
            LoadSource(preset.Source);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s\n%s", preset.Description, preset.Hint);
    }
    if (ImGui::Selectable("Three pulses"))
        LoadSource(CarrierExample().Source());
    ImGui::EndCombo();
}

void FormulaDebugUI::DrawProcessEditor(GameSession &session, const items::ItemInstance *stick) {
    ImGui::BeginDisabled(!session.CanEditWorld());
    if (ImGui::Button("Drop wooden stick")) {
        const auto dropped = session.DropWoodenStick(NativeCaller::Debug);
        Status = dropped.Succeeded() ? "Stick dropped to your right." : dropped.Message;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (stick) {
        ImGui::Text("Wooden stick #%llu  |  Applied v%llu", static_cast<unsigned long long>(stick->Ref.Instance),
                    static_cast<unsigned long long>(stick->FormulaVersion));
        if (ImGui::Button("Load applied source"))
            LoadSource(stick->Formula->Source());
        ImGui::SameLine();
    } else {
        ImGui::TextDisabled("Hold a wooden stick to apply a formula.");
    }
    DrawExamples();
    if (ImGui::InputTextMultiline("Process text", ProcessText.data(), ProcessText.size(),
                                  {-1, ImGui::GetTextLineHeight() * 10})) {
        ProcessDraft.SetSource(ProcessText.data());
        Status.clear();
    }

    ImGui::BeginDisabled(!stick || !session.CanEditWorld());
    if (ImGui::Button("Apply to stick")) {
        Status.clear();
        if (ProcessDraft.Program() || ProcessDraft.Build()) {
            const auto result = session.ApplyHeldProcess(NativeCaller::Debug, stick->Ref, *ProcessDraft.Program());
            Status = result ? "Formula applied. Left-click in the world to cast." : result.Message;
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Check source"))
        Status = ProcessDraft.Build() ? "Source is valid." : "";
    if (stick && !session.CanEditWorld())
        ImGui::TextDisabled("Resume the game when the world is ready to apply.");
    if (const auto &error = ProcessDraft.Error())
        ImGui::TextWrapped("Line %zu, column %zu: %s", error->Source.Line, error->Source.Column, error->Message.c_str());
}

void FormulaDebugUI::DrawRuntimeActions(GameSession &session, std::span<const ProcessInspection> instances) {
    const auto player = session.GetActors().PlayerSnapshot();
    size_t count = 0;
    bool waiting = false;
    for (const auto &instance : instances) {
        if (!player || instance.Carrier != ProcessCarrierKind::Player || instance.Subject != player->Id.Value)
            continue;
        ++count;
        waiting |= !instance.Suspended && instance.State.WakeSubscription.has_value();
    }
    ImGui::Text("Player casts: %zu%s", count, waiting ? " (waiting for wake)" : "");
    ImGui::SameLine();
    ImGui::BeginDisabled(!count || !session.CanEditWorld());
    if (ImGui::Button("Stop player formulas")) {
        const auto result = StopPlayerFormulas(session);
        Status = result.Succeeded() ? "Player formulas stopped." : result.Message;
    }
    ImGui::EndDisabled();
    if (waiting) {
        ImGui::SameLine();
        ImGui::BeginDisabled(!session.CanEditWorld());
        if (ImGui::Button("Wake player formulas")) {
            const auto result = WakePlayerFormulas(session);
            Status = result.Succeeded() ? "Wake sent for the next active tick." : result.Message;
        }
        ImGui::EndDisabled();
    }
}

void FormulaDebugUI::DrawProcessExample(GameSession &session) {
    if (!ImGui::CollapsingHeader("Test fixtures"))
        return;
    const auto player = session.GetActors().PlayerSnapshot();
    ImGui::BeginDisabled(!player || !session.CanEditWorld());
    if (ImGui::Button("Start natural source")) {
        ProcessCarrier carrier;
        carrier.Kind = ProcessCarrierKind::NaturalSource;
        carrier.Subject = 1;
        carrier.Origin = FormulaWorldAdapter::OffsetCells(player->GetWorldPosition(), {8, 1});
        carrier.Scope = session.GetWorld().GetSimulationBounds();
        carrier.AngleDegrees = 45;
        carrier.Credits = 6;
        const auto result = session.StartProcessFixture(NativeCaller::Debug, carrier);
        Status = result.Succeeded() ? "Natural source started." : result.Message;
    }
    ImGui::SameLine();
    if (ImGui::Button("Start fixed fixture")) {
        ProcessCarrier carrier;
        carrier.Kind = ProcessCarrierKind::FixedFixture;
        carrier.Subject = 1;
        carrier.Origin = FormulaWorldAdapter::OffsetCells(player->GetWorldPosition(), {-8, 1});
        carrier.Scope = session.GetWorld().GetSimulationBounds();
        carrier.AngleDegrees = 45;
        carrier.Credits = 4;
        const auto result = session.StartProcessFixture(NativeCaller::Debug, carrier);
        Status = result.Succeeded() ? "Fixed fixture started." : result.Message;
    }
    if (ImGui::Button("Start actor attachment")) {
        ProcessCarrier carrier;
        carrier.Kind = ProcessCarrierKind::FixedFixture;
        carrier.Subject = 9001;
        carrier.Binding = ProcessBindingKind::Actor;
        carrier.AttachedActor = player->Id;
        carrier.LocalOffset = {3, 1};
        carrier.Scope = session.GetWorld().GetSimulationBounds();
        const auto result = session.StartProcessFixture(NativeCaller::Debug, carrier);
        Status = result.Succeeded() ? "Fixture attached to player." : result.Message;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Clear running")) {
        const auto result = session.Control(NativeCaller::Debug, api::ClearRunning{});
        Status = result.Succeeded() ? "All running formulas cleared." : result.Message;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("Clears every carrier, including the natural garden crystal.");
}

void FormulaDebugUI::DrawDiagnostics(const GameSession &session, std::span<const ProcessInspection> instances) {
    if (!ImGui::CollapsingHeader("Runtime diagnostics"))
        return;
    const auto &runtime = session.GetFormulaRuntime();
    const auto stats = runtime.Stats();
    ImGui::Text("Instances %zu  |  Projectiles %zu", stats.Roots, stats.Projectiles);
    if (!session.GetFormulaError().empty())
        ImGui::TextWrapped("Activation: %s", session.GetFormulaError().c_str());
    for (const auto &instance : instances) {
        const auto &state = instance.State;
        const char *phase = instance.Suspended ? "frozen"
            : state.Status == formula::process::Phase::Sleeping ? "wait" : "await";
        const auto cell = instance.Configuration.Origin.Cell();
        ImGui::Text("#%llu v%llu  |  %s %llu ticks  |  %lld credits",
            static_cast<unsigned long long>(state.Id), static_cast<unsigned long long>(instance.Version),
            phase, static_cast<unsigned long long>(state.Remaining), static_cast<long long>(instance.Credits));
        ImGui::TextDisabled("  %s (%lld,%lld)  |  source %u/%llu  |  PC %zu",
            instance.Configuration.Binding == ProcessBindingKind::Actor ? "Actor" : "World",
            static_cast<long long>(cell.X), static_cast<long long>(cell.Y), unsigned(instance.Carrier),
            static_cast<unsigned long long>(instance.Subject), state.Instruction);
    }
    if (ImGui::BeginChild("Formula events", {0, ImGui::GetTextLineHeightWithSpacing() * 6}, true,
                          ImGuiWindowFlags_HorizontalScrollbar)) {
        for (const auto &entry : runtime.Diagnostics())
            ImGui::Text("E%llu C%llu t%llu: %s", static_cast<unsigned long long>(entry.WorldEpoch),
                static_cast<unsigned long long>(entry.CastId), static_cast<unsigned long long>(entry.Tick), entry.Message.c_str());
        const auto &receipts = runtime.ProcessReceipts();
        const auto first = receipts.size() > 8 ? receipts.size() - 8 : 0;
        for (size_t i = first; i < receipts.size(); ++i) {
            const auto &receipt = receipts[i];
            ImGui::Text("#%llu request %llu  |  %s:%zu:%zu  |  outcome %u refusal %u",
                static_cast<unsigned long long>(receipt.Request.Instance), static_cast<unsigned long long>(receipt.Request.Sequence),
                receipt.Program.Resource.c_str(), receipt.Source.Line, receipt.Source.Column,
                unsigned(receipt.Outcome), unsigned(receipt.Refusal));
        }
    }
    ImGui::EndChild();
}

void FormulaDebugUI::Draw(GameSession &session, std::optional<items::ItemRef> held) {
    if (!Visible)
        return;
    const auto *stick = held ? session.GetInventory().FindInstance(session.PlayerInventory(), *held) : nullptr;
    if (!Initialized) {
        LoadSource((stick ? *stick->Formula : session.GetFormulaRuntime().ActiveProcess()).Source());
        Initialized = true;
    }

    const auto display = ImGui::GetIO().DisplaySize;
    const float width = std::min(660.f, std::max(240.f, display.x - 32));
    const float height = std::min(410.f, std::max(240.f, display.y - 32));
    ImGui::SetNextWindowPos({std::max(16.f, display.x - width - 16), 16}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({width, height}, ImGuiCond_FirstUseEver);
    if (Reveal) {
        ImGui::SetNextWindowCollapsed(false);
        ImGui::SetNextWindowFocus();
        Reveal = false;
    }
    if (ImGui::Begin("Formula Editor", &Visible, ImGuiWindowFlags_NoSavedSettings)) {
        DrawProcessEditor(session, stick);
        ImGui::Separator();
        const auto instances = session.GetFormulaRuntime().InspectProcesses();
        DrawRuntimeActions(session, instances);
        DrawProcessExample(session);
        DrawDiagnostics(session, instances);
        if (!Status.empty())
            ImGui::TextWrapped("%s", Status.c_str());
    }
    ImGui::End();
}
} // namespace pixel

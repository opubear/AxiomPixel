#pragma once
#include "Formula/Process/Editing.h"
#include "Runtime/Gameplay/Items/Item.h"
#include <array>
#include <optional>
#include <span>
#include <string>

namespace pixel {
class GameSession;
struct ProcessInspection;
namespace items { struct ItemInstance; }
// Owns the temporary process source draft; applied player programs live on the selected wooden stick.
class FormulaDebugUI {
  public:
    explicit FormulaDebugUI(bool visible = true) : Visible(visible) {}
    void Toggle() { Visible = !Visible; Reveal = Visible; }
    void Draw(GameSession &session, std::optional<items::ItemRef> held = {});

  private:
    bool Visible;
    bool Reveal = false;
    std::string Status;
    bool Initialized = false;
    formula::process::editing::Draft ProcessDraft{"editor.process"};
    std::array<char, 16385> ProcessText{};
    void LoadSource(std::string_view source);
    void DrawExamples();
    void DrawRuntimeActions(GameSession &session, std::span<const ProcessInspection> instances);
    void DrawProcessExample(GameSession &session);
    void DrawProcessEditor(GameSession &session, const items::ItemInstance *stick);
    void DrawDiagnostics(const GameSession &session, std::span<const ProcessInspection> instances);
};
} // namespace pixel

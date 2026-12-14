#pragma once
#include "Runtime/Gameplay/Actors/PlayerInput.h"
#include "Input/MousePointerState.h"
#include "Runtime/Gameplay/UI/InventoryUI.h"
#include "Runtime/Gameplay/UI/GameMenuUI.h"
#include "Runtime/Gameplay/UI/FormulaConfigUI.h"
#include "SystemEnum.h"
#include <array>
#include <functional>

namespace pixel {
class Body;
class GameSession;
class GameCamera;
class PresentationControl;
enum class ElementBrush { Disabled, Water, Steam, Fire };
enum class ControlMode { Standard, DebugCamera };

// Runtime operations supplied by the application; input itself stays CPU-testable.
struct GameInputHost {
    std::function<void()> RequestQuit;
    std::function<void()> ToggleDebugUI;
    std::function<void()> ToggleFormulaEditor;
    std::function<std::array<int, 2>()> GetFramebufferSize;
};

// Receives events after the engine's UI/focus filtering and invokes game actions.
// Referenced subsystems and callback targets must remain alive during input use.
class GameInput {
  public:
    GameInput(GameSession &session, GameCamera &camera, PresentationControl &presentation, ui::InventoryUI &ui,
              ui::GameMenuUI &menu, ui::FormulaConfigUI &formulaConfig, GameInputHost host);
    void OnKeyEvent(Key key, int scancode, ButtonAction action, Mod mods);
    void OnMouseButtonEvent(MouseButton button, ButtonAction action, int mods, const MousePointerState &pointer);
    void OnMouseMove(float x, float y) { Pointer.Position = {x, y}; }
    void OnMouseMoveDelta(float, float) {}
    bool IsMouseButtonHeld(MouseButton button) const;
    // Sampled by the application on the main thread, including normal-cursor movement and resize.
    void UpdateMousePointer(const MousePointerState &pointer) { Pointer = pointer; }
    void UpdateHeldMouse(float duration);
    void ClearMouseInputState();
    void ClearInputState();
    void SetControlMode(ControlMode mode);
    ControlMode GetControlMode() const { return Mode; }
    bool IsDevicePlacementEnabled() const { return DevicePlacementMode; }
    void SetDevicePlacementEnabled(bool enabled) { ClearMouseInputState(); DevicePlacementMode = enabled; if (enabled) Brush = ElementBrush::Disabled; }
    ElementBrush GetElementBrush() const { return Brush; }
    void SetElementBrush(ElementBrush brush) { ClearMouseInputState(); Brush = brush; DevicePlacementMode = false; }
    PlayerInput ConsumePlayerInput();
    // Called after simulation; standard following uses the player's new position.
    void UpdateCamera(float duration);
    // Uses game-owned values while the simulation worker owns the live session.
    void UpdateCamera(float duration, const Body *player, bool paused);
    void ResetView();
    void RefreshActionFeedback();
    static const char *ControlsDescription();

  private:
    GameSession &Session;
    GameCamera &Camera;
    PresentationControl &Presentation;
    ui::InventoryUI &UI;
    ui::GameMenuUI &Menu;
    ui::FormulaConfigUI &FormulaConfig;
    GameInputHost Host;
    ControlMode Mode = ControlMode::Standard;
    std::array<bool, 4> Move{};
    bool JumpRequested = false;
    bool DevicePlacementMode = false;
    ElementBrush Brush = ElementBrush::Disabled;
    std::array<bool, size_t(MouseButton::MOUSE_BUTTON_LAST) + 1> MouseButtons{};
    MousePointerState Pointer;
    bool RepeatLeft = false, LeftPressedThisFrame = false;
    float LeftRepeatElapsed = 0;
    std::array<int, 2> Movement() const;
    void ApplyWorldMouseAction(MouseButton button, int mods, const MousePointerState &pointer);
    void HandleFormulaConfigKey(Key key, ButtonAction action);
    void ResetGame();
    void PlayerAction(api::Action action, const char *label);
    void WorldRightClick(api::Cell target, int mods);
    void SetGuideFeedback(std::string message = {}, std::string key = {}, std::string operation = {},
                          std::string diagnostic = {});
    void ShowActionFeedback(const api::ActionReceipt &receipt, std::string operation);
    void CreateGarden();
    std::optional<api::RequestKey> PendingFeedback;
};
} // namespace pixel

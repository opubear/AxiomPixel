#include "GameInput.h"
#include "Runtime/Gameplay/Actions/Mining.h"
#include "Runtime/Gameplay/Camera/GameCamera.h"
#include "Runtime/Gameplay/GameSession/GameSession.h"
#include "PresentationControl.h"
#include <cmath>
#include <stdexcept>
#include <utility>

namespace pixel {
namespace {
bool IsValidPointer(const MousePointerState &pointer) {
    return pointer.WindowSize[0] > 0 && pointer.WindowSize[1] > 0 && pointer.FramebufferSize[0] > 0 && pointer.FramebufferSize[1] > 0
        && std::isfinite(pointer.Position[0]) && std::isfinite(pointer.Position[1])
        && pointer.Position[0] >= 0 && pointer.Position[1] >= 0
        && pointer.Position[0] < pointer.WindowSize[0] && pointer.Position[1] < pointer.WindowSize[1];
}
} // namespace

GameInput::GameInput(GameSession &session, GameCamera &camera, PresentationControl &presentation, ui::InventoryUI &ui,
                     ui::GameMenuUI &menu, ui::FormulaConfigUI &formulaConfig, GameInputHost host)
    : Session(session), Camera(camera), Presentation(presentation), UI(ui), Menu(menu), FormulaConfig(formulaConfig), Host(std::move(host)) {
    if (!Host.RequestQuit || !Host.ToggleDebugUI || !Host.ToggleFormulaEditor || !Host.GetFramebufferSize)
        throw std::invalid_argument("game input requires quit, debug UI, formula editor and framebuffer callbacks");
}
void GameInput::ClearInputState() {
    Move.fill(false);
    JumpRequested = false;
    ClearMouseInputState();
    Session.ClearPlayerInput();
}
void GameInput::ClearMouseInputState() {
    MouseButtons.fill(false);
    RepeatLeft = LeftPressedThisFrame = false;
    LeftRepeatElapsed = 0;
}
bool GameInput::IsMouseButtonHeld(MouseButton button) const {
    const auto index = size_t(button);
    return index < MouseButtons.size() && MouseButtons[index];
}
void GameInput::UpdateHeldMouse(float duration) {
    if (Session.IsPaused() || Menu.IsOpen() || FormulaConfig.IsOpen()) {
        ClearMouseInputState();
        return;
    }
    if (!std::isfinite(duration) || duration <= 0 || !RepeatLeft)
        return;
    if (!IsValidPointer(Pointer)) {
        ClearMouseInputState();
        return;
    }
    const float x = float(Pointer.Position[0] * Pointer.FramebufferSize[0] / Pointer.WindowSize[0]);
    const float y = float(Pointer.Position[1] * Pointer.FramebufferSize[1] / Pointer.WindowSize[1]);
    // Hit testing must not select/bind inventory entries during a drag.
    if (UI.PointerPress(x, y, Pointer.FramebufferSize, false)) {
        ClearMouseInputState();
        return;
    }
    // The frame containing the press already dispatched its immediate action.
    if (std::exchange(LeftPressedThisFrame, false))
        return;
    constexpr float repeatInterval = .1f;
    LeftRepeatElapsed += duration;
    if (LeftRepeatElapsed < repeatInterval)
        return;
    // Retain the fractional interval, but never burst after a stalled frame.
    LeftRepeatElapsed = std::fmod(LeftRepeatElapsed, repeatInterval);
    ApplyWorldMouseAction(MouseButton::MOUSE_BUTTON_LEFT, 0, Pointer);
}
void GameInput::SetControlMode(ControlMode mode) {
    if (mode == Mode)
        return;
    Mode = mode;
    ClearInputState();
    // Keep camera position; standard mode eases back after simulation.
}
std::array<int, 2> GameInput::Movement() const {
    return {int(Move[3]) - int(Move[1]), int(Move[2]) - int(Move[0])};
}
PlayerInput GameInput::ConsumePlayerInput() {
    const bool controlPlayer = Mode == ControlMode::Standard && !Session.IsPaused() && !Menu.IsOpen();
    const PlayerInput input{controlPlayer ? Movement()[0] : 0, controlPlayer && JumpRequested};
    JumpRequested = false;
    return input;
}
void GameInput::UpdateCamera(float duration) {
    UpdateCamera(duration, Session.GetPlayer(), Session.IsPaused());
}
void GameInput::UpdateCamera(float duration, const Body *player, bool paused) {
    if (!std::isfinite(duration) || duration <= 0 || Menu.IsOpen())
        return;
    if (Mode == ControlMode::Standard && !paused)
        Camera.FollowPlayer(player, duration);
    else if (Mode == ControlMode::DebugCamera)
        Camera.Pan(Movement(), duration);
}
void GameInput::ResetView() {
    Camera.SetFramebufferSize(Host.GetFramebufferSize());
    Camera.Reset(Session.GetWorld().GetSimulationBounds(), Session.GetPlayer());
    Presentation.ResetPostProcessing();
}
void GameInput::ResetGame() {
    SetGuideFeedback();
    if (!Session.Control(NativeCaller::Input, api::ResetWorld{}).Succeeded()) {
        ClearInputState();
        return;
    }
    ClearInputState();
    ResetView();
}
void GameInput::SetGuideFeedback(std::string message, std::string key, std::string operation, std::string diagnostic) {
    // A later interaction always takes ownership of the visible receipt.
    PendingFeedback.reset();
    UI.SetGuideReceipt(Session.WorldEpoch(), std::move(message), std::move(key), std::move(operation), std::move(diagnostic));
}

void GameInput::ShowActionFeedback(const api::ActionReceipt &receipt, std::string operation) {
    if (receipt.Queued()) {
        SetGuideFeedback("Queued", "Queued", std::move(operation));
        PendingFeedback = receipt.Key;
        return;
    }
    const auto *material = std::get_if<api::MaterialResult>(&receipt.Result);
    const auto *status = receipt.Applied() ? (material && material->Dropped ? "Dropped" : "OK") : api::ReasonName(receipt.Rejection);
    SetGuideFeedback(status, status, std::move(operation));
}

void GameInput::PlayerAction(api::Action action, const char *label) {
    const auto receipt = Session.Execute(NativeCaller::Input, std::move(action));
    const auto &view = UI.Read();
    if (view.GuideOpen || (view.GardenSurface && view.Epoch == Session.WorldEpoch())) ShowActionFeedback(receipt, label);
    else SetGuideFeedback();
}

void GameInput::RefreshActionFeedback() {
    if (!PendingFeedback) return;
    if (PendingFeedback->WorldEpoch != Session.WorldEpoch()) {
        SetGuideFeedback();
        return;
    }
    const auto receipt = Session.FindAction(*PendingFeedback);
    if (receipt && receipt->Queued()) return;
    if (receipt) ShowActionFeedback(*receipt, UI.Read().GuideOperation);
    else SetGuideFeedback("Result expired", "Expired");
}

void GameInput::CreateGarden() {
    if (!UI.Read().GuideOpen || UI.Read().Epoch != Session.WorldEpoch() || UI.Read().GardenSurface) return;
    const auto result = Session.Control(NativeCaller::Input, api::CreateForceGarden{});
    if (!result.Succeeded()) {
        const auto key = std::string("Create.") + api::ReasonName(result.Rejection);
        if (result.Rejection == api::Reason::StorageFailure)
            SetGuideFeedback("Could not create the garden. Storage error", key, {}, result.Message);
        else
            SetGuideFeedback(result.Message, key);
        return;
    }
    SetGuideFeedback();
    ClearInputState();
    SetControlMode(ControlMode::Standard);
    SetElementBrush(ElementBrush::Disabled);
    ResetView();
}

void GameInput::OnMouseButtonEvent(MouseButton button, ButtonAction action, int mods, const MousePointerState &pointer) {
    const auto index = size_t(button);
    if (index >= MouseButtons.size() || (action != ButtonAction::ACTION_PRESS && action != ButtonAction::ACTION_RELEASE))
        return;
    MouseButtons[index] = action == ButtonAction::ACTION_PRESS;
    if (button == MouseButton::MOUSE_BUTTON_LEFT) {
        RepeatLeft = LeftPressedThisFrame = false;
        LeftRepeatElapsed = 0;
    }
    // Releases always clear held state, even outside the window or over UI.
    if (action == ButtonAction::ACTION_RELEASE || (button != MouseButton::MOUSE_BUTTON_LEFT && button != MouseButton::MOUSE_BUTTON_RIGHT))
        return;
    Pointer = pointer;
    if (!IsValidPointer(pointer))
        return;
    const float x = float(pointer.Position[0] * pointer.FramebufferSize[0] / pointer.WindowSize[0]);
    const float y = float(pointer.Position[1] * pointer.FramebufferSize[1] / pointer.WindowSize[1]);
    if (Menu.IsOpen()) {
        const auto choice = Menu.PointerPress(x, y, pointer.FramebufferSize, button == MouseButton::MOUSE_BUTTON_LEFT);
        if (choice == ui::GameMenuAction::Language) {
            Menu.ToggleLanguage();
        } else if (choice == ui::GameMenuAction::Return) {
            Menu.Toggle();
            ClearInputState();
        } else if (choice == ui::GameMenuAction::Quit) {
            Host.RequestQuit();
        }
        return;
    }
    if (FormulaConfig.IsOpen()) {
        if (button == MouseButton::MOUSE_BUTTON_LEFT)
            FormulaConfig.PointerPress(x, y, pointer.FramebufferSize, Session, UI.HeldItem());
        if (!FormulaConfig.IsOpen())
            ClearInputState();
        return;
    }
    if (UI.PointerPress(x, y, pointer.FramebufferSize, button == MouseButton::MOUSE_BUTTON_LEFT)) {
        if (button == MouseButton::MOUSE_BUTTON_LEFT)
            SetElementBrush(ElementBrush::Disabled);
        return;
    }
    if (button == MouseButton::MOUSE_BUTTON_LEFT && !Session.IsPaused())
        RepeatLeft = LeftPressedThisFrame = true;
    ApplyWorldMouseAction(button, mods, pointer);
}
void GameInput::ApplyWorldMouseAction(MouseButton button, int mods, const MousePointerState &pointer) {
    const auto cell = Camera.PickCell(pointer);
    if (!cell)
        return;
    if (button == MouseButton::MOUSE_BUTTON_LEFT && Brush != ElementBrush::Disabled) {
        constexpr std::array materials{CellTypeId::Air, CellTypeId::Water, CellTypeId::Steam, CellTypeId::Fire};
        Session.Execute(NativeCaller::Debug, api::SpawnElement{{(*cell)[0], (*cell)[1]}, uint32_t(materials.at(size_t(Brush)))});
        return;
    }
    if (button == MouseButton::MOUSE_BUTTON_LEFT && DevicePlacementMode) {
        PlayerAction(api::PlaceDevice{{(*cell)[0], (*cell)[1]}}, "BUILD");
        return;
    }
    if (button == MouseButton::MOUSE_BUTTON_RIGHT) {
        WorldRightClick({(*cell)[0], (*cell)[1]}, mods);
    } else if (const auto target = Camera.PickWorldPosition(pointer)) {
        PlayerAction(api::UseHeldItem{UI.HeldItem(), ActionPosition(*target)}, "USE");
    }
}

void GameInput::WorldRightClick(api::Cell target, int mods) {
    if (const auto *device = Session.GetDevices().FindAt(target.X, target.Y)) {
        if (mods & int(Mod::MOD_SHIFT))
            PlayerAction(api::RemoveDevice{device->Value.Ref}, "RECYCLE");
        else if (mods & int(Mod::MOD_CONTROL))
            PlayerAction(api::SupplyDevice{device->Value.Ref, 8}, "FUEL");
        else
            PlayerAction(api::SetDeviceEnabled{device->Value.Ref, !device->Value.Enabled}, "SWITCH");
        return;
    }

    const auto material = Session.GetWorld().TryGetCell(target.X, target.Y);
    if (material && IsTorch(material->Type) && (mods & int(Mod::MOD_SHIFT))) {
        PlayerAction(api::ToggleTorch{target}, "USE");
        return;
    }
    const auto &view = UI.Read();
    if (view.GardenCrystalEnabled && view.Epoch == Session.WorldEpoch() && view.GardenSurface
        && target.X >= GardenCrystalX - 2 && target.X <= GardenCrystalX + 1
        && target.Y >= *view.GardenSurface - 6 && target.Y <= *view.GardenSurface - 3
        && material && !MiningItem(material->Type)) {
        const api::Cell source{GardenCrystalX, *view.GardenSurface - 4};
        if (mods & int(Mod::MOD_SHIFT)) {
            const auto result = Session.CopyGardenFormula(view.Epoch, source, UI.HeldItem(), view.QuickSlots[view.Selected].FormulaVersion);
            SetGuideFeedback(result ? "Crystal formula copied" : result.Message, result ? "Copied" : std::string("Copy.") + api::ReasonName(result.Rejection));
        } else {
            PlayerAction(api::ObserveForce{source}, "INSPECT");
        }
        return;
    }
    PlayerAction(api::MineRegion{target, {}}, "MINE");
}

void GameInput::HandleFormulaConfigKey(Key key, ButtonAction action) {
    if (action == ButtonAction::ACTION_RELEASE)
        return;
    if (key == Key::KEY_LEFT || key == Key::KEY_RIGHT) {
        FormulaConfig.AdjustParameter(key == Key::KEY_RIGHT);
        return;
    }
    if (action != ButtonAction::ACTION_PRESS)
        return;
    if (key >= Key::KEY_1 && key <= Key::KEY_3) {
        FormulaConfig.SelectPattern(size_t(int(key) - int(Key::KEY_1)));
        return;
    }
    switch (key) {
    case Key::KEY_C:
    case Key::KEY_ESCAPE:
        FormulaConfig.Close();
        ClearInputState();
        break;
    case Key::KEY_UP: FormulaConfig.FocusParameter(0); break;
    case Key::KEY_DOWN: FormulaConfig.FocusParameter(1); break;
    case Key::KEY_ENTER: FormulaConfig.Apply(Session, UI.HeldItem()); break;
    default: break;
    }
}

void GameInput::OnKeyEvent(Key key, int, ButtonAction action, Mod mods) {
    if (FormulaConfig.IsOpen()) {
        HandleFormulaConfigKey(key, action);
        return;
    }
    if (key == Key::KEY_ESCAPE && action == ButtonAction::ACTION_PRESS) {
        ClearMouseInputState();
        if (!Menu.IsOpen() && UI.Read().GuideOpen) {
            UI.ToggleGuide(Session.IsPersistent());
            return;
        }
        if (Menu.IsOpen() || !UI.CloseInventory()) {
            ClearInputState();
            Menu.Toggle();
        }
        return;
    }
    if (Menu.IsOpen())
        return;

    const std::array keys{Key::KEY_W, Key::KEY_A, Key::KEY_S, Key::KEY_D};
    // Repeats must not reactivate a held key after mode/UI input was cleared.
    for (size_t i = 0; i < keys.size(); ++i)
        if (key == keys[i] && (action == ButtonAction::ACTION_PRESS || action == ButtonAction::ACTION_RELEASE))
            Move[i] = action == ButtonAction::ACTION_PRESS;
    if (action != ButtonAction::ACTION_PRESS)
        return;
    if (key >= Key::KEY_1 && key <= Key::KEY_7) {
        const auto index = size_t(int(key) - int(Key::KEY_1));
        if ((int(mods) & int(Mod::MOD_SHIFT)) && index < 4)
            SetElementBrush(static_cast<ElementBrush>(index));
        else {
            UI.SelectQuickSlot(index);
            SetElementBrush(ElementBrush::Disabled);
        }
        return;
    }
    switch (key) {
    case Key::KEY_C:
        ClearInputState();
        FormulaConfig.Open(Session, UI.HeldItem());
        break;
    case Key::KEY_G:
        ClearMouseInputState();
        UI.ToggleGuide(Session.IsPersistent());
        break;
    case Key::KEY_ENTER: CreateGarden(); break;
    case Key::KEY_E:
        if (UI.Read().Epoch == Session.WorldEpoch() && UI.Read().GardenSurface && Session.GetPlayer()) {
            const api::Cell pad{GardenDeviceX, *UI.Read().GardenSurface - 2};
            const auto distance = Session.GetPlayer()->GetWorldPosition().RelativeCellsTo({pad.X, pad.Y});
            if (std::hypot(distance[0], distance[1]) <= 16)
                PlayerAction(api::PlaceDevice{pad}, "BUILD");
            else SetGuideFeedback("Walk closer to the home flower", "ComeCloser");
        }
        break;
    case Key::KEY_TAB:
        ClearMouseInputState();
        UI.ToggleInventory();
        break;
    case Key::KEY_SPACE:
        if (Mode == ControlMode::Standard)
            JumpRequested = true;
        else
            Presentation.ToggleTint();
        break;
    case Key::KEY_T: Presentation.ToggleTint(); break;
    case Key::KEY_B: SetDevicePlacementEnabled(!DevicePlacementMode); break;
    case Key::KEY_F1: Presentation.ToggleFieldView(); break;
    case Key::KEY_F2: Host.ToggleDebugUI(); break;
    case Key::KEY_F3:
        SetControlMode(Mode == ControlMode::Standard ? ControlMode::DebugCamera : ControlMode::Standard);
        break;
    case Key::KEY_F4: Host.ToggleFormulaEditor(); break;
    case Key::KEY_R: ResetGame(); break;
    case Key::KEY_PAGE_DOWN:
        if (Mode == ControlMode::DebugCamera)
            Camera.NextRegion();
        break;
    case Key::KEY_EQUAL: Camera.Zoom(true); break;
    case Key::KEY_MINUS: Camera.Zoom(false); break;
    default: break;
    }
}
const char *GameInput::ControlsDescription() {
    return "Pixel: G garden field guide; Enter on guide to create garden; E near home builds; Ctrl+right click device adds 8 coal; "
           "Tab inventory; 1-7 select quick slot; click inventory item to bind selected quick slot; "
           "Shift+1 normal tool, Shift+2 water, Shift+3 steam, Shift+4 fire; "
           "left click acts immediately, hold to repeat every 0.1s (brush paints, device tool builds, stick casts, blocks place in front, torch on aimed ground); "
           "right click pick up torch, Shift+right click light or extinguish it; F4 Drop wooden stick, approach to pick up; "
           "B toggle device placement (4 stone + 2 copper ore); right click device enable/disable, otherwise mine; Shift+right click device recycle; "
           "A/D move; Space jump/swim up; F3 debug camera (WASD pan); +/- zoom; C configure held stick formula; "
           "F1 force-field view; F2 Debug UI; F4 Formula Editor; "
           "T tint; PageDown next region; R new world with selected generator; Escape close guide/inventory or toggle game menu; Quit game in menu exits";
}
} // namespace pixel

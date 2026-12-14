#include "../Support/TestAccess.h"
#include "../Support/PlayerProfileFixture.h"
#include "Runtime/Gameplay/Camera/GameCamera.h"
#include "Runtime/Gameplay/GameSession/GameSession.h"
#include "Runtime/System/IO/Input/GameInput.h"
#include "Runtime/Render/GamePresentation.h"
#include "Runtime/Gameplay/FormulaBridge/DefaultProcess.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void Require(bool value, const char *message) {
    if (!value)
        throw std::runtime_error(message);
}
struct Fixture {
    pixel::GameSession Session;
    pixel::GameCamera Camera;
    pixel::GamePresentation Presentation;
    pixel::ui::InventoryUI UI;
    std::array<int, 2> Framebuffer{800, 600};
    pixel::ui::GameMenuUI Menu;
    pixel::ui::FormulaConfigUI FormulaConfig;
    int QuitRequests = 0, PanelToggles = 0, EditorToggles = 0;
    pixel::GameInput Input{Session, Camera, Presentation, UI, Menu, FormulaConfig, {
        [this] { ++QuitRequests; },
        [this] { ++PanelToggles; }, [this] { ++EditorToggles; }, [this] { return Framebuffer; }}};
    explicit Fixture(pixel::items::PlayerProfile profile = {}, pixel::SessionMode mode = pixel::SessionMode::Finite)
        : Session(mode, {}, {}, std::move(profile)), UI(Session.GetPlayerProfile()) {
        pixel::testing::SessionAccess::World(Session).DisableWind();
        Input.ResetView();
    }
    void PublishUI() {
        WorldGridFrame frame;
        Presentation.CreateFramePublisher(Session, Camera)(frame);
        const auto &snapshot = Presentation.PublishedGameplay();
        UI.Publish(snapshot ? &*snapshot : nullptr, Session.PlayerInventory());
    }
    void HoldStick() {
        auto &inventory = pixel::testing::SessionAccess::Inventory(Session);
        pixel::items::ItemRef item;
        Require(inventory.CreateStick(inventory.Reference(Session.PlayerInventory()), pixel::DefaultPlayerProcess(), item)
            == pixel::items::Result::Applied, "stick fixture failed");
        pixel::testing::SessionAccess::CommitFixtureChanges(Session);
        PublishUI();
    }
    void KeyEvent(Key key, ButtonAction action = ButtonAction::ACTION_PRESS, Mod mods = Mod{}) {
        Input.OnKeyEvent(key, 0, action, mods);
    }
};
void HeldInputAndModes() {
    Fixture f;
    f.KeyEvent(Key::KEY_D);
    f.KeyEvent(Key::KEY_SPACE);
    const auto first = f.Input.ConsumePlayerInput();
    Require(first.Horizontal == 1 && first.Jump, "press must move and jump");
    Require(!f.Input.ConsumePlayerInput().Jump, "jump must be consumed once");
    f.KeyEvent(Key::KEY_F3);
    Require(f.Input.GetControlMode() == pixel::ControlMode::DebugCamera, "F3 must change mode directly");
    const auto centre = f.Camera.GetCamera().GetWorldPosition().RelativeCellsTo({});
    f.KeyEvent(Key::KEY_D, ButtonAction::ACTION_REPEAT);
    f.Input.UpdateCamera(.1f);
    Require(f.Camera.GetCamera().GetWorldPosition().RelativeCellsTo({}) == centre, "mode change must clear held input and suppress repeats");
    f.KeyEvent(Key::KEY_SPACE);
    Require(f.Presentation.Post.Values[1] == .35f, "debug space must execute tint change");
    f.KeyEvent(Key::KEY_D);
    f.Input.UpdateCamera(.1f);
    Require(f.Camera.GetCamera().GetWorldPosition().RelativeCellsTo({})[0] > centre[0] && f.Input.ConsumePlayerInput().Horizontal == 0,
            "debug input must pan camera without controlling the player");
    f.Input.ClearInputState();
    const auto cleared = f.Camera.GetCamera().GetWorldPosition().RelativeCellsTo({});
    f.KeyEvent(Key::KEY_D, ButtonAction::ACTION_REPEAT);
    f.Input.UpdateCamera(.1f);
    f.KeyEvent(Key::KEY_F3, ButtonAction::ACTION_REPEAT);
    Require(f.Camera.GetCamera().GetWorldPosition().RelativeCellsTo({}) == cleared && f.Input.GetControlMode() == pixel::ControlMode::DebugCamera,
            "UI clear and repeats must not restore input or toggle mode");
    f.KeyEvent(Key::KEY_F3);
    Require(f.Camera.GetCamera().GetWorldPosition().RelativeCellsTo({}) == cleared, "mode switch must preserve camera position");
    f.KeyEvent(Key::KEY_D);
    f.KeyEvent(Key::KEY_D, ButtonAction::ACTION_RELEASE);
    Require(f.Input.ConsumePlayerInput().Horizontal == 0, "release must stop movement");
    const auto position = f.Session.GetPlayer()->GetWorldPosition();
    // A sub-step frame queues jump intent before any physics step can consume it.
    f.Session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{false});
    f.Session.Tick(.001f, {1, true});
    f.Input.ClearInputState();
    f.Session.Tick(1.f / 60, f.Input.ConsumePlayerInput());
    const auto after = f.Session.GetPlayer()->GetWorldPosition().RelativeCellsTo(position.Cell());
    const auto before = position.RelativeCellsTo(position.Cell());
    Require(after[0] == before[0] && after[1] >= before[1],
            "clear must remove intent queued in the session before the next step");
}
void RunningPlayerAndGlobalPause() {
    Fixture f;
    Require(!f.Session.IsPaused(), "normal game must start running");
    const auto start = f.Session.GetPlayer()->GetWorldPosition();
    f.KeyEvent(Key::KEY_D);
    f.KeyEvent(Key::KEY_SPACE);
    f.Session.Tick(1.f / 60, f.Input.ConsumePlayerInput());
    const auto moved = f.Session.GetPlayer()->GetWorldPosition().RelativeCellsTo(start.Cell());
    const auto initial = start.RelativeCellsTo(start.Cell());
    Require(moved[0] > initial[0] && moved[1] < initial[1], "new game must accept walking and jumping without a resume action");

    Require(f.Session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{true}).Succeeded(), "game pause failed");
    const auto stamp = f.Session.CurrentCommit();
    const auto frozen = f.Session.GetPlayer()->CaptureState();
    const auto camera = f.Camera.GetCamera().GetWorldPosition();
    f.KeyEvent(Key::KEY_SPACE);
    f.Session.Tick(.2f, f.Input.ConsumePlayerInput());
    f.Input.UpdateCamera(.2f);
    Require(f.Session.CurrentCommit() == stamp && f.Session.GetPlayer()->GetWorldPosition().Local == frozen.Position.Local
                && f.Camera.GetCamera().GetWorldPosition().Local == camera.Local,
            "global pause must freeze the player, game clock and following camera");
    Require(f.Session.Execute(pixel::NativeCaller::Input, pixel::api::MineRegion{{520, 512}}).Rejection == pixel::api::Reason::GamePaused,
            "global pause accepted a world-changing input action");
    f.KeyEvent(Key::KEY_F3);
    const auto debug = f.Camera.GetCamera().GetWorldPosition().RelativeCellsTo({});
    f.KeyEvent(Key::KEY_D);
    f.Input.UpdateCamera(.1f);
    Require(f.Camera.GetCamera().GetWorldPosition().RelativeCellsTo({})[0] > debug[0] && f.Session.CurrentCommit() == stamp,
            "global pause must leave debug camera responsive without changing the world");
    f.KeyEvent(Key::KEY_F3);
    Require(f.Session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{false}).Succeeded(), "game resume failed");
    Require(!f.Input.ConsumePlayerInput().Jump, "resume replayed a jump pressed while paused");
}
void CommandsAndReset() {
    Fixture f;
    f.KeyEvent(Key::KEY_F1);
    f.KeyEvent(Key::KEY_F1, ButtonAction::ACTION_REPEAT);
    f.KeyEvent(Key::KEY_F1, ButtonAction::ACTION_RELEASE);
    Require(f.Presentation.DisplayMode == GridDisplayMode::ForceField, "F1 must execute once per press");
    f.KeyEvent(Key::KEY_F2);
    f.KeyEvent(Key::KEY_F2, ButtonAction::ACTION_REPEAT);
    f.KeyEvent(Key::KEY_F2, ButtonAction::ACTION_RELEASE);
    Require(f.PanelToggles == 1 && f.EditorToggles == 0, "F2 must toggle only the debug panel");
    f.KeyEvent(Key::KEY_F4);
    f.KeyEvent(Key::KEY_F4, ButtonAction::ACTION_REPEAT);
    f.KeyEvent(Key::KEY_F4, ButtonAction::ACTION_RELEASE);
    Require(f.PanelToggles == 1 && f.EditorToggles == 1, "F4 must toggle only the formula editor once per press");
    f.KeyEvent(Key::KEY_ESCAPE);
    f.KeyEvent(Key::KEY_ESCAPE, ButtonAction::ACTION_RELEASE);
    Require(f.PanelToggles == 1 && f.QuitRequests == 0 && f.Menu.IsOpen(), "Escape must open the menu once per press");
    f.KeyEvent(Key::KEY_ESCAPE);
    Require(!f.Menu.IsOpen(), "second Escape must close the menu");
    f.KeyEvent(Key::KEY_T);
    Require(f.Presentation.Post.Values[1] == .35f, "T must invoke presentation tint");
    const auto centre = f.Camera.GetCamera().GetWorldPosition().RelativeCellsTo({});
    f.KeyEvent(Key::KEY_EQUAL);
    Require(f.Camera.GetView().CellSizePixels[0] == std::min(2 * pixel::DefaultRenderPixelsPerLogicalPixel, pixel::MaximumRenderPixelsPerLogicalPixel) && f.Camera.GetCamera().GetWorldPosition().RelativeCellsTo({}) == centre,
            "zoom must keep camera centre");
    f.KeyEvent(Key::KEY_MINUS);
    const auto view = f.Camera.GetView();
    f.KeyEvent(Key::KEY_PAGE_DOWN);
    Require(f.Camera.GetView().OriginPixels == view.OriginPixels, "standard mode must ignore region shortcut");
    f.KeyEvent(Key::KEY_F3);
    f.KeyEvent(Key::KEY_PAGE_DOWN);
    Require(f.Camera.GetView().WorldOriginCells[1] == view.WorldOriginCells[1] + pixel::storage::ChunkEdge,
            "debug mode must advance one world chunk while preserving local projection");
    f.KeyEvent(Key::KEY_D);
    f.Session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{false});
    pixel::testing::SessionAccess::World(f.Session).RemoveDirt(20, 512);
    f.Camera.GetCamera().SetFollowRate(4);
    f.Framebuffer = {1600, 1200};
    f.KeyEvent(Key::KEY_R);
    Require(!f.Session.IsPaused() && f.Session.GetSimulationTime() == 0 && f.Session.GetWorld().GetWindBounds() == f.Session.GetWorld().GetSimulationBounds() &&
                pixel::testing::SessionAccess::World(f.Session).GetCell(20, 512).Type == pixel::CellTypes::Dirt,
            "R must reset simulation and terrain");
    Require(f.Input.GetControlMode() == pixel::ControlMode::DebugCamera && f.Presentation.DisplayMode == GridDisplayMode::ForceField,
            "R must preserve control and display modes");
    Require(f.Camera.GetFramebufferSize() == f.Framebuffer && f.Camera.GetView().CellSizePixels == pixel::DefaultLogicalPixelSize &&
                f.Camera.GetCamera().GetFollowRate() == 4 && f.Presentation.Post.Values[1] == 1,
            "R must refresh viewport and reset zoom/tint while retaining follow rate");
    const auto resetCentre = f.Camera.GetCamera().GetWorldPosition().RelativeCellsTo({});
    f.Input.UpdateCamera(.1f);
    Require(f.Camera.GetCamera().GetWorldPosition().RelativeCellsTo({}) == resetCentre, "R must clear held camera movement");
}
void PendingResetKeepsView() {
    Fixture f;
    f.KeyEvent(Key::KEY_T);
    f.KeyEvent(Key::KEY_EQUAL);
    const auto view = f.Camera.GetView();
    const auto stamp = f.Session.CurrentCommit();
    pixel::testing::SessionAccess::RestoreClock(f.Session, 0, 1.0 / 60, true);
    f.KeyEvent(Key::KEY_R);
    Require(f.Session.LastPersistenceResult().Status == pixel::api::ControlStatus::Deferred
                && f.Session.CurrentCommit() == stamp && f.Session.GetTimeRemainder() == 1.0 / 60
                && f.Camera.GetView().CellSizePixels == view.CellSizePixels
                && f.Camera.GetView().OriginPixels == view.OriginPixels && f.Presentation.Post.Values[1] == .35f,
            "deferred R must preserve the session, camera and presentation");
}
void MouseEditing() {
    Fixture f;
    pixel::testing::SessionAccess::GivePlayerItems(f.Session, {{pixel::items::ItemId::Soil, 1}});
    auto &world = pixel::testing::SessionAccess::World(f.Session);
    f.Camera.GetCamera().SetWorldPosition(pixel::WorldPosition::FromCells(100, 100));
    f.Camera.SetFramebufferSize({1600, 1200});
    const MousePointerState oldEvent{{400, 300}, {800, 600}, {800, 600}};
    f.PublishUI();
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, int(Mod::MOD_SHIFT), oldEvent);
    Require(world.GetCell(510, 510).Type == pixel::CellTypes::Dirt && world.GetCell(100, 100).Type == pixel::CellTypes::Empty,
            "block use must place in front toward the event aim, not at the distant cursor");
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_RIGHT, ButtonAction::ACTION_RELEASE, 0, oldEvent);
    Require(world.GetCell(510, 510).Type == pixel::CellTypes::Dirt, "mouse release must not edit world");
    f.PublishUI();
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, oldEvent);
    Require(f.Session.GetFormulaRuntime().Projectiles().empty()
                && f.Session.LastAction(pixel::NativeCaller::Input)->Rejection == pixel::api::Reason::InsufficientItems,
            "empty hand activated a formula");
    f.Camera.GetCamera().SetWorldPosition(pixel::WorldPosition::FromCells(510, 510));
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_RIGHT, ButtonAction::ACTION_PRESS, 0, oldEvent);
    Require(world.GetCell(510, 510).Type == pixel::CellTypes::Empty, "right press must remove dirt");
    auto invalid = oldEvent;
    invalid.FramebufferSize = {0, 0};
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, invalid);
    invalid = oldEvent;
    invalid.Position = {-1, -1};
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, invalid);
    Require(world.GetCell(100, 100).Type == pixel::CellTypes::Empty, "invalid/outside click must not edit world");
}

void TorchInputWithQueuedClicks() {
    Fixture f(pixel::testing::ReadPlayerProfile("debug"));
    const auto &inventory = f.Session.GetInventory();
    const pixel::items::ItemRef torch{pixel::items::ItemId::Torch};
    const auto bag = f.Session.PlayerInventory();
    f.PublishUI();
    const auto initial = inventory.Inspect(bag);
    Require(initial.Quantity == 1001 && initial.Instances.size() == 1
            && initial.Instances.front().Ref.Item == pixel::items::ItemId::WoodenStick
            && initial.Instances.front().Formula.has_value()
            && initial.Instances.front().Formula->Identity() == pixel::DefaultPlayerProcess().Identity(),
            "debug character did not receive an independent working stick");
    const auto stick = initial.Instances.front().Ref;
    const auto &view = f.UI.Read();
    Require(view.BagSlots[0].Reference() == stick && view.BagSlots[0].Quantity == 1
            && view.BagSlots[1].Reference() == torch && view.BagSlots[1].Quantity == 1000
            && view.QuickSlots[0] == view.BagSlots[0] && view.QuickSlots[1] == view.BagSlots[1]
            && f.UI.HeldItem() == stick, "debug bag slots or first two quick bindings disagree with the stock");
    f.Session.EnableSimulationThread();
    f.KeyEvent(Key::KEY_2);
    Require(f.UI.HeldItem() == torch, "key 2 did not equip the debug torches");

    // An event sampled against the old viewport can arrive after a resize.
    f.Camera.GetCamera().SetWorldPosition(pixel::WorldPosition::FromCells(519.5, 512.5));
    f.Camera.SetFramebufferSize({1600, 1200});
    const MousePointerState ground{{400, 300}, {800, 600}, {800, 600}};
    const MousePointerState above{{400, 300 - double(f.Camera.GetView().CellSizePixels[1])}, {800, 600}, {800, 600}};
    const auto click = [&](MouseButton button, int mods, const MousePointerState &pointer) {
        f.Input.OnMouseButtonEvent(button, ButtonAction::ACTION_PRESS, mods, pointer);
        const auto *queued = f.Session.LastAction(pixel::NativeCaller::Input);
        Require(queued && queued->Queued(), "torch input did not queue a game action");
        pixel::testing::SessionAccess::FinishQueuedChanges(f.Session);
        Require(f.Session.LastAction(pixel::NativeCaller::Input)->Applied(), "queued torch action failed");
    };
    click(MouseButton::MOUSE_BUTTON_LEFT, 0, ground);
    f.PublishUI();
    Require(f.Session.GetWorld().GetCell(519, 511).Type == pixel::CellTypeId::LitTorch
            && view.BagSlots[1].Quantity == 999 && view.QuickSlots[1] == view.BagSlots[1],
            "placement did not use the event's viewport and ground cell");
    click(MouseButton::MOUSE_BUTTON_RIGHT, int(Mod::MOD_SHIFT), above);
    Require(f.Session.GetWorld().GetCell(519, 511).Type == pixel::CellTypeId::UnlitTorch, "shift-right did not extinguish the torch");
    click(MouseButton::MOUSE_BUTTON_RIGHT, 0, above);
    f.PublishUI();
    Require(f.Session.GetWorld().GetCell(519, 511).Type == pixel::CellTypeId::Air
            && view.BagSlots[1].Quantity == 1000 && view.QuickSlots[1] == view.BagSlots[1],
            "right click did not return the torch to inventory");
    f.KeyEvent(Key::KEY_1);
    Require(f.UI.HeldItem() == stick, "key 1 did not restore the same wooden stick");
    Require(f.Session.Control(pixel::NativeCaller::Driver, pixel::api::ResetWorld{}).Succeeded(), "debug world reset failed");
    f.PublishUI();
    Require(view.Quantity == 1001 && view.BagSlots[1].Quantity == 1000 && view.BagSlots[0].Instance
            && view.BagSlots[0].Instance != stick.Instance && f.UI.HeldItem() == view.BagSlots[0].Reference(),
            "reset duplicated stock or bound the old world's stick");
}

void FormulaInputAndContinuousAim() {
    Fixture f;
    f.HoldStick();
    auto &runtime = f.Session.GetFormulaRuntime();
    const MousePointerState centre{{400 + 10. * pixel::DefaultRenderPixelsPerLogicalPixel, 300}, {800, 600}, {800, 600}};
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, centre);
    Require(runtime.Projectiles().size() == 1, "left press must create the final bolt");
    const auto ball = runtime.Projectiles().front();
    const auto relative = ball.Position.RelativeCellsTo({512, 510});
    Require(std::abs(relative[0] - 1.6) < 1e-9 && std::abs(relative[1]) < 1e-9,
            "rightward aim must use a muzzle outside the player");
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_RELEASE, 0, centre);
    f.Session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{true});
    f.Session.Tick(.2f, {});
    Require(runtime.Projectiles().size() == 1 && runtime.Projectiles().front().Position.Local == ball.Position.Local,
            "release or pause moved/repeated the bolt");
    f.Session.Control(pixel::NativeCaller::Driver, pixel::api::StepSimulation{});
    f.Session.Tick(.2f, {});
    const auto moved = runtime.Projectiles().front().Position.RelativeCellsTo(ball.Position.Cell());
    const auto before = ball.Position.RelativeCellsTo(ball.Position.Cell());
    Require(std::abs(moved[0] - before[0] - 1) < 1e-9, "single step must move the default bolt one cell");

    const pixel::WorldPosition distant = pixel::WorldPosition::FromChunkCells({int64_t{1} << 44, -(int64_t{1} << 44)}, {.125, .75});
    f.Camera.GetCamera().SetWorldPosition(distant);
    f.Camera.SetFramebufferSize({1600, 1200});
    const auto target = f.Camera.PickWorldPosition({{400.25, 300.5}, {800, 600}, {800, 600}});
    // Compare stored centimetres: non-power-of-two pixel scales need not have
    // an exactly representable float when converted back into cell fractions.
    const float expectedX = pixel::CellsToCentimeters(float(.125 + .25 / pixel::DefaultRenderPixelsPerLogicalPixel));
    const float expectedY = pixel::CellsToCentimeters(float(.75 + .5 / pixel::DefaultRenderPixelsPerLogicalPixel));
    Require(target && target->Chunk == distant.Chunk &&
                std::abs(target->Local[0] - expectedX) < 1e-5f && std::abs(target->Local[1] - expectedY) < 1e-5f,
            "continuous old-size event lost distant fractional aim");
    Require(!f.Camera.PickWorldPosition({{800, 300}, {800, 600}, {800, 600}}), "outside continuous aim accepted");
}

void FormulaInputWithSimulationThread() {
    Fixture f;
    f.HoldStick();
    f.Session.EnableSimulationThread();
    const auto player = f.Session.GetActors().PlayerSnapshot()->Id;
    Require(!f.Session.GetActors().Find(player)->Formula && f.UI.HeldItem()->Instance != 0,
        "threaded formula must belong to the held stick");
    const MousePointerState pointer{{600, 280}, {800, 600}, {800, 600}};
    const auto target = *f.Camera.PickWorldPosition(pointer);
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, pointer);
    const auto queued = *f.Session.LastAction(pixel::NativeCaller::Input);
    Require(queued.Queued() && f.Session.GetFormulaRuntime().Projectiles().empty(),
        "threaded click ran before its simulation commit");
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_RELEASE, 0, pointer);
    f.Session.Tick(1.f / 60, {});
    Require(f.Session.FindAction(queued.Key)->Applied() && f.Session.GetFormulaRuntime().Projectiles().size() == 1,
        "threaded click was lost or repeated on release");
    const auto process = f.Session.GetFormulaRuntime().InspectProcesses().front();
    const auto reference = process.Configuration.Origin.Cell();
    const auto mouse = target.RelativeCellsTo(reference), origin = process.Configuration.Origin.RelativeCellsTo(reference);
    const auto &velocity = f.Session.GetFormulaRuntime().Projectiles().front().Velocity;
    const double dx = mouse[0] - origin[0], dy = mouse[1] - origin[1];
    Require(std::abs(velocity.X * dy - velocity.Y * dx) < 1e-4
        && velocity.X * dx + velocity.Y * dy > 0 && process.Subject == player.Value,
        "threaded cast missed the mouse direction or actor ownership");
    f.Session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{true});
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, pointer);
    Require(f.Session.LastAction(pixel::NativeCaller::Input)->Rejection == pixel::api::Reason::GamePaused,
        "paused input cast a formula");
}

void HeldMouseRepeatsAndAims() {
    Fixture f;
    f.HoldStick();
    const MousePointerState right{{600, 300}, {800, 600}, {800, 600}};
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, right);
    const auto &bolts = f.Session.GetFormulaRuntime().Projectiles();
    Require(f.Input.IsMouseButtonHeld(MouseButton::MOUSE_BUTTON_LEFT) && bolts.size() == 1,
            "left press must be queryable and activate immediately");
    f.Input.UpdateHeldMouse(.25f);
    Require(bolts.size() == 1, "the press frame must not double-activate, even at low FPS");
    f.Input.UpdateHeldMouse(.05f);
    Require(bolts.size() == 1, "held activation must wait for the repeat interval");
    f.Input.UpdateHeldMouse(.051f);
    Require(bolts.size() == 2, "holding left must activate again without another press event");
    // A newer pointer snapshot must replace the original click's aim and DPI.
    f.Camera.SetFramebufferSize({1600, 1200});
    f.Input.UpdateMousePointer({{200, 300}, {800, 600}, {800, 600}});
    f.Input.UpdateHeldMouse(.101f);
    Require(bolts.size() == 3 && bolts.back().Velocity.X < 0,
            "held activation must aim toward the current pointer");
    f.Input.UpdateHeldMouse(1.f);
    Require(bolts.size() == 4, "a stalled frame must not burst accumulated activations");
    for (const float duration : {0.f, -1.f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
        f.Input.UpdateHeldMouse(duration);
    Require(bolts.size() == 4, "invalid frame durations must not activate held input");
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_RELEASE, 0, {});
    f.Input.UpdateHeldMouse(.2f);
    Require(!f.Input.IsMouseButtonHeld(MouseButton::MOUSE_BUTTON_LEFT) && bolts.size() == 4,
            "release with an invalid pointer must still stop held activation");

    for (const auto button : {MouseButton::MOUSE_BUTTON_RIGHT, MouseButton::MOUSE_BUTTON_MIDDLE, MouseButton::MOUSE_BUTTON_LAST}) {
        f.Input.OnMouseButtonEvent(button, ButtonAction::ACTION_PRESS, 0, right);
        Require(f.Input.IsMouseButtonHeld(button), "mouse buttons must expose held state");
        const auto sequence = f.Session.LastAction(pixel::NativeCaller::Input)->Key.Sequence;
        f.Input.UpdateHeldMouse(.2f);
        Require(f.Session.LastAction(pixel::NativeCaller::Input)->Key.Sequence == sequence,
                "only left mouse actions should repeat");
        f.Input.OnMouseButtonEvent(button, ButtonAction::ACTION_RELEASE, 0, {});
        Require(!f.Input.IsMouseButtonHeld(button), "mouse release must clear the matching button");
    }
    Require(!f.Input.IsMouseButtonHeld(static_cast<MouseButton>(-1)), "invalid mouse button must not be held");
}

void HeldMouseCancellation() {
    for (int boundary = 0; boundary < 10; ++boundary) {
        Fixture f;
        f.HoldStick();
        const MousePointerState pointer{{600, 300}, {800, 600}, {800, 600}};
        if (boundary == 9)
            f.KeyEvent(Key::KEY_G);
        f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, pointer);
        f.Input.UpdateHeldMouse(1.f / 60);
        const auto sequence = f.Session.LastAction(pixel::NativeCaller::Input)->Key.Sequence;
        switch (boundary) {
        case 0: f.Input.ClearInputState(); break; // Focus loss / keyboard capture.
        case 1: f.Input.ClearMouseInputState(); break; // Mouse capture by the debug UI.
        case 2: f.KeyEvent(Key::KEY_F3); break;
        case 3: f.KeyEvent(Key::KEY_TAB); break;
        case 4: f.KeyEvent(Key::KEY_ESCAPE); break;
        case 5: f.Session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{true}); break;
        case 6: f.Input.SetElementBrush(pixel::ElementBrush::Water); break;
        case 7: f.Input.SetDevicePlacementEnabled(true); break;
        case 8: f.KeyEvent(Key::KEY_G); break;
        case 9: f.KeyEvent(Key::KEY_ESCAPE); break; // Close the open guide.
        }
        f.Input.UpdateHeldMouse(.2f);
        Require(!f.Input.IsMouseButtonHeld(MouseButton::MOUSE_BUTTON_LEFT), "input boundary retained held mouse state");
        f.Session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{false});
        if (f.Menu.IsOpen()) f.KeyEvent(Key::KEY_ESCAPE);
        if (f.UI.Read().GuideOpen) f.KeyEvent(Key::KEY_ESCAPE);
        f.UI.CloseInventory();
        f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_REPEAT, 0, pointer);
        f.Input.UpdateHeldMouse(.2f);
        Require(f.Session.LastAction(pixel::NativeCaller::Input)->Key.Sequence == sequence
                    && f.Session.GetFormulaRuntime().Projectiles().size() == 1
                    && !f.Session.LastAction(pixel::NativeCaller::Debug),
                "cleared mouse input resumed without a fresh press");
    }
}

void HeldMouseRespectsInventory() {
    Fixture f;
    f.HoldStick();
    const MousePointerState world{{600, 300}, {800, 600}, {800, 600}};
    const auto placement = pixel::ui::InventoryLayout::Placement({800, 600});
    const auto slot = pixel::ui::InventoryLayout::QuickSlot(2);
    const double scale = placement.Width / pixel::ui::InventoryLayout::Width;
    const MousePointerState panel{{placement.X + (slot.X + 24) * scale, placement.Y + (slot.Y + 24) * scale},
                                 {800, 600}, {800, 600}};
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, panel);
    f.Input.UpdateHeldMouse(.2f);
    f.Input.UpdateMousePointer(world);
    f.Input.UpdateHeldMouse(.2f);
    Require(!f.Session.LastAction(pixel::NativeCaller::Input), "dragging from inventory started a world action");

    f.UI.SelectQuickSlot(0);
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, world);
    f.Input.UpdateHeldMouse(1.f / 60);
    const auto sequence = f.Session.LastAction(pixel::NativeCaller::Input)->Key.Sequence;
    f.Input.UpdateMousePointer(panel);
    f.Input.UpdateHeldMouse(.2f);
    Require(f.UI.Read().Selected == 0 && !f.Input.IsMouseButtonHeld(MouseButton::MOUSE_BUTTON_LEFT),
            "dragging over inventory must cancel holding without selecting a slot");
    f.Input.UpdateMousePointer(world);
    f.Input.UpdateHeldMouse(.2f);
    Require(f.Session.LastAction(pixel::NativeCaller::Input)->Key.Sequence == sequence,
            "leaving inventory replayed a cancelled hold");

    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, world);
    f.Input.UpdateMousePointer({});
    f.Input.UpdateHeldMouse(.2f);
    Require(!f.Input.IsMouseButtonHeld(MouseButton::MOUSE_BUTTON_LEFT), "invalid viewport retained mouse holding");
}

void HeldMouseWithSimulationThread() {
    Fixture f;
    f.HoldStick();
    f.Session.EnableSimulationThread();
    const MousePointerState pointer{{600, 280}, {800, 600}, {800, 600}};
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, pointer);
    const auto first = *f.Session.LastAction(pixel::NativeCaller::Input);
    f.Input.UpdateHeldMouse(1.f / 60);
    f.Session.Tick(1.f / 60, {});
    Require(f.Session.FindAction(first.Key)->Applied() && f.Session.GetFormulaRuntime().Projectiles().size() == 1,
            "threaded press frame repeated its queued action");
    f.Session.BeginFrame();
    f.Input.UpdateHeldMouse(.11f);
    const auto repeat = *f.Session.LastAction(pixel::NativeCaller::Input);
    Require(repeat.Queued() && repeat.Key.Sequence == first.Key.Sequence + 1,
            "held activation must use the regular simulation action queue");
    f.Session.Tick(1.f / 60, {});
    Require(f.Session.FindAction(repeat.Key)->Applied() && f.Session.GetFormulaRuntime().Projectiles().size() == 2,
            "threaded held action did not commit");
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_RELEASE, 0, pointer);
    f.Input.UpdateHeldMouse(.2f);
    Require(f.Session.LastAction(pixel::NativeCaller::Input)->Key == repeat.Key, "release queued an additional held action");
}

void DeviceInput() {
    Fixture f;
    f.HoldStick();
    auto &inventory = pixel::testing::SessionAccess::Inventory(f.Session);
    const std::array resources{pixel::items::ItemAmount{pixel::items::ItemId::Stone, 4},
                               pixel::items::ItemAmount{pixel::items::ItemId::CopperOre, 2},
                               pixel::items::ItemAmount{pixel::items::ItemId::Soil, 1}};
    Require(inventory.Add(inventory.Reference(f.Session.PlayerInventory()), resources) == pixel::items::Result::Applied,
            "device input fixture could not add building resources");
    f.Camera.GetCamera().SetWorldPosition(pixel::WorldPosition::FromCells(100, 100));
    const MousePointerState target{{400, 300}, {800, 600}, {800, 600}};
    const double scale = pixel::DefaultRenderPixelsPerLogicalPixel;
    const MousePointerState body{{400 + scale, 300 + scale}, {800, 600}, {800, 600}};
    f.KeyEvent(Key::KEY_B);
    f.KeyEvent(Key::KEY_B, ButtonAction::ACTION_REPEAT);
    f.KeyEvent(Key::KEY_B, ButtonAction::ACTION_RELEASE);
    Require(f.Input.IsDevicePlacementEnabled(), "B must toggle placement once per press");
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, target);
    Require(f.Session.GetDevices().Count() == 1 && f.Session.LastAction(pixel::NativeCaller::Input)->Applied(),
            "build mode left click did not place a device");
    const auto device = f.Session.GetDevices().Snapshot().front();
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_RIGHT, ButtonAction::ACTION_PRESS, 0, body);
    Require(f.Session.GetDevices().Snapshot().front().Enabled != device.Enabled &&
                f.Session.GetFormulaRuntime().Projectiles().empty(), "device body right click did not toggle exclusively");
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_RIGHT, ButtonAction::ACTION_PRESS, int(Mod::MOD_SHIFT), body);
    Require(f.Session.GetDevices().Count() == 0, "Shift+right click did not recycle device");
    f.KeyEvent(Key::KEY_B);
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, target);
    Require(!f.Input.IsDevicePlacementEnabled() && f.Session.GetWorld().GetCell(100, 100).Type == pixel::CellTypeId::Air
                && f.Session.GetFormulaRuntime().Projectiles().size() == 1,
            "leaving build mode did not restore formula activation");
}
void GardenReceiptOrdering() {
    using namespace pixel;
    Fixture f;
    f.Session.EnableSimulationThread();
    f.PublishUI();
    f.KeyEvent(Key::KEY_G);
    const auto mine = [&] {
        const MousePointerState pointer{{400, 300}, f.Framebuffer, f.Framebuffer};
        f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_RIGHT, ButtonAction::ACTION_PRESS, 0, pointer);
        Require(f.UI.Read().GuideReceiptKey == "Queued", "guide action did not queue");
    };
    mine();
    testing::SessionAccess::RestoreClock(f.Session, 0, 1.0 / 60, true);
    f.KeyEvent(Key::KEY_ENTER);
    testing::SessionAccess::RestoreClock(f.Session, 0, 0, false);
    f.Session.Tick(1.f / 60, {});
    f.Input.RefreshActionFeedback();
    Require(f.UI.Read().GuideReceiptKey == "Create.WaitingForBudget",
            "an older action replaced the new garden creation refusal");

    mine();
    f.KeyEvent(Key::KEY_ENTER);
    f.PublishUI();
    f.Input.RefreshActionFeedback();
    Require(f.UI.Read().GardenSurface && f.UI.Read().GuideReceipt.empty(),
            "creating a garden displayed an expired action from the former world");

    mine();
    f.KeyEvent(Key::KEY_E);
    f.Session.Tick(1.f / 60, {});
    f.Input.RefreshActionFeedback();
    Require(f.UI.Read().GuideReceiptKey == "ComeCloser", "older mine result replaced the distance hint");

    mine();
    Require(f.Session.Control(NativeCaller::Driver, api::ResetWorld{}).Succeeded(), "external reset failed");
    f.PublishUI();
    f.Input.RefreshActionFeedback();
    Require(f.UI.Read().GuideReceipt.empty(), "external replacement displayed a stale receipt");
}

void GardenStorageDiagnostic() {
    using namespace pixel;
    io::TemporaryDirectory root("pixel-guide-save-");
    const auto *env = std::getenv("PIXEL_SAVE_ROOT");
    const auto previous = env ? std::optional<std::string>{env} : std::nullopt;
    const auto setRoot = [](const char *value) {
#if defined(_WIN32)
        _putenv_s("PIXEL_SAVE_ROOT", value ? value : "");
#else
        if (value) setenv("PIXEL_SAVE_ROOT", value, 1); else unsetenv("PIXEL_SAVE_ROOT");
#endif
    };
    setRoot(root.Path().string().c_str());
    Fixture f({}, SessionMode::Persistent);
    setRoot(previous ? previous->c_str() : nullptr);
    f.PublishUI();
    f.KeyEvent(Key::KEY_G);
    // Replacing the current-world pointer fails only after the new scene has
    // been prepared. Recovery restores the prior world under a new epoch.
    const auto pointer = root.Path() / "current.txt";
    std::filesystem::remove(pointer);
    std::filesystem::create_directory(pointer);
    const auto priorEpoch = f.Session.WorldEpoch();
    f.KeyEvent(Key::KEY_ENTER);
    f.PublishUI();
    const auto &failure = f.Session.LastPersistenceResult();
    Require(!failure.Succeeded() && failure.Rejection == api::Reason::StorageFailure && priorEpoch != f.Session.WorldEpoch(),
            "storage fixture did not reach new-world publication and rollback");
    Require(f.UI.Read().GuideReceiptKey == "Create.StorageFailure" && !failure.Message.empty()
            && f.UI.Read().GuideDiagnostic == failure.Message && !f.UI.Read().GardenSurface,
            "world recovery discarded localized feedback or the underlying storage diagnostic");
}

void CrystalForegroundInput() {
    using namespace pixel;
    Fixture f;
    Require(f.Session.Control(NativeCaller::Input, api::CreateForceGarden{}).Succeeded(), "garden setup failed");
    f.PublishUI();
    Require(f.UI.Read().GardenCrystalEnabled, "active crystal missing from publication");
    const auto surface = f.UI.Read().GardenSurface.value();
    const api::Cell clicked{GardenCrystalX + 1, surface - 4};
    f.Camera.GetCamera().SetWorldPosition(WorldPosition::FromCells(clicked.X + .5, clicked.Y + .5));
    const MousePointerState pointer{{400, 300}, f.Framebuffer, f.Framebuffer};
    const auto rightClick = [&](Mod mods = {}) {
        f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_RIGHT, ButtonAction::ACTION_PRESS, int(mods), pointer);
    };
    const auto materialResult = [&] {
        const auto *receipt = f.Session.LastAction(NativeCaller::Input);
        const auto *result = receipt ? std::get_if<api::MaterialResult>(&receipt->Result) : nullptr;
        Require(result && result->Target == clicked, "unexpected foreground material action");
        return *result;
    };
    auto &world = testing::SessionAccess::World(f.Session);
    world.SetCell(clicked.X, clicked.Y, {CellTypeId::Stone});
    rightClick();
    Require(world.GetCell(clicked.X, clicked.Y).Type == CellTypeId::Air && materialResult().Dropped == items::ItemAmount{items::ItemId::Stone, 1},
            "crystal intercepted foreground mining");

    world.SetCell(clicked.X, clicked.Y, {CellTypeId::LitTorch});
    rightClick(Mod::MOD_SHIFT);
    Require(world.GetCell(clicked.X, clicked.Y).Type == CellTypeId::UnlitTorch, "crystal intercepted torch toggle");
    rightClick();
    Require(world.GetCell(clicked.X, clicked.Y).Type == CellTypeId::Air && materialResult().Collected == items::ItemAmount{items::ItemId::Torch, 1},
            "crystal intercepted torch pickup");

    testing::SessionAccess::GivePlayerItems(f.Session, {{items::ItemId::Stone, 4}, {items::ItemId::CopperOre, 2}, {items::ItemId::Coal, 8}});
    Require(f.Session.Execute(NativeCaller::Input, api::PlaceDevice{clicked}).Applied(), "foreground emitter setup failed");
    rightClick(Mod::MOD_CONTROL);
    Require(f.Session.GetDevices().Snapshot().front().Fuel == 8, "crystal intercepted emitter supply");
    rightClick();
    Require(f.Session.GetDevices().Snapshot().front().Enabled, "crystal intercepted emitter toggle");
    rightClick(Mod::MOD_SHIFT);
    Require(f.Session.GetDevices().Count() == 0, "crystal intercepted emitter recycling");

    rightClick();
    Require(std::holds_alternative<api::ForceObserved>(f.Session.LastAction(NativeCaller::Input)->Result),
            "cleared foreground did not expose the active crystal");
    Require(f.Session.Control(NativeCaller::Debug, api::ClearRunning{}).Succeeded(), "could not disable crystal");
    f.PublishUI();
    Require(!f.UI.Read().GardenCrystalEnabled, "disabled crystal was still published as interactive");
    for (const auto mods : {Mod{}, Mod::MOD_SHIFT}) {
        const auto old = f.Session.LastAction(NativeCaller::Input)->Key;
        rightClick(mods);
        const auto *result = f.Session.LastAction(NativeCaller::Input);
        Require(result->Key.Sequence == old.Sequence + 1 && result->Rejection == api::Reason::Blocked
                && std::holds_alternative<api::MaterialResult>(result->Result),
                "disabled crystal intercepted an empty-cell mining request");
    }
}

void OrdinaryGardenTrail() {
    using namespace pixel;
    Fixture f(testing::ReadPlayerProfile("normal"));
    f.Session.EnableSimulationThread();
    const auto frame = [&] {
        f.Session.BeginFrame();
        f.Input.RefreshActionFeedback();
        f.Session.Tick(1.f / 60, f.Input.ConsumePlayerInput());
        f.Input.UpdateCamera(1.f / 60);
    };
    const auto walk = [&](int x) {
        const auto position = [&] { return f.Session.GetPlayer()->GetWorldPosition().Cell().X; };
        const bool right = position() < x;
        const auto key = right ? Key::KEY_D : Key::KEY_A;
        f.KeyEvent(key);
        for (unsigned i = 0; i < 360 && (right ? position() < x : position() > x); ++i) frame();
        f.KeyEvent(key, ButtonAction::ACTION_RELEASE);
        for (int i = 0; i < 30; ++i) frame();
        Require(std::abs(position() - x) < 3, "trail blocked");
        f.PublishUI();
    };
    const auto click = [&](int64_t x, int64_t y, MouseButton button, Mod mods = Mod{}) {
        const auto view = f.Camera.GetView();
        MousePointerState pointer{{}, f.Framebuffer, f.Framebuffer};
        pointer.Position = {((x - view.WorldOriginCells[0]) + .5) * view.CellSizePixels[0] - view.OriginPixels[0],
                            ((y - view.WorldOriginCells[1]) + .5) * view.CellSizePixels[1] - view.OriginPixels[1]};
        f.Input.OnMouseButtonEvent(button, ButtonAction::ACTION_PRESS, int(mods), pointer);
        frame();
        f.Input.RefreshActionFeedback();
        f.PublishUI();
    };
    f.PublishUI();
    f.KeyEvent(Key::KEY_G);
    f.KeyEvent(Key::KEY_ENTER);
    f.PublishUI();
    const auto y = f.UI.Read().GardenSurface.value();
    f.KeyEvent(Key::KEY_MINUS);
    walk(GardenCrystalX + 5);
    const auto stick = f.UI.HeldItem().value();
    const auto initial = f.Session.GetInventory().FindInstance(f.Session.PlayerInventory(), stick)->FormulaVersion;
    const api::Cell crystal{GardenCrystalX, y - 4};
    click(crystal.X, crystal.Y, MouseButton::MOUSE_BUTTON_RIGHT, Mod::MOD_SHIFT);
    Require(f.UI.Read().GuideReceipt == "Inspect the cyan crystal first", "copy before observation was not refused");
    click(crystal.X, crystal.Y, MouseButton::MOUSE_BUTTON_RIGHT);
    Require(f.Session.LastAction(NativeCaller::Input)->Applied(), "inspect action did not commit");
    f.KeyEvent(Key::KEY_6);
    Require(!f.UI.HeldItem(), "empty slot fixture unexpectedly occupied");
    click(crystal.X, crystal.Y, MouseButton::MOUSE_BUTTON_RIGHT, Mod::MOD_SHIFT);
    Require(f.UI.Read().GuideReceipt == "Hold a wooden stick", "empty hand learned crystal formula");
    f.KeyEvent(Key::KEY_7);
    click(crystal.X, crystal.Y, MouseButton::MOUSE_BUTTON_RIGHT, Mod::MOD_SHIFT);
    Require(f.UI.Read().GuideReceipt == "Hold a wooden stick", "torch learned crystal formula");
    f.KeyEvent(Key::KEY_1);
    const auto global = f.Session.AppliedProgram();
    click(crystal.X, crystal.Y, MouseButton::MOUSE_BUTTON_RIGHT, Mod::MOD_SHIFT);
    Require(f.UI.Read().GuideReceipt == "Crystal formula copied" && f.Session.AppliedProgram() == global,
            "copy did not update the selected stick only");
    Require(f.Session.CopyGardenFormula(f.Session.WorldEpoch(), crystal, stick, initial).Rejection == api::Reason::StaleProgram,
            "old item version accepted for crystal copy");
    click(crystal.X + 12, y - 4, MouseButton::MOUSE_BUTTON_LEFT);
    Require(f.Session.LastAction(NativeCaller::Input)->Applied() && std::holds_alternative<api::ActivationResult>(
            f.Session.LastAction(NativeCaller::Input)->Result), "native stick use did not cast crystal");
    f.Session.Control(NativeCaller::Driver, api::SetPaused{true});
    click(crystal.X, crystal.Y, MouseButton::MOUSE_BUTTON_RIGHT, Mod::MOD_SHIFT);
    Require(f.UI.Read().GuideReceipt == "GamePaused", "paused player copied a formula");
    f.Session.Control(NativeCaller::Driver, api::SetPaused{false});

    walk(523);
    f.KeyEvent(Key::KEY_E);
    Require(f.UI.Read().GuideReceipt == "Queued", "build shown as committed before simulation");
    frame();
    f.Input.RefreshActionFeedback();
    Require(f.UI.Read().GuideReceipt == "InsufficientItems", "missing cost did not surface");
    for (int depth = 0; depth <= 2; ++depth)
        for (int x = 516; x < 530; ++x)
            click(x, y + depth, MouseButton::MOUSE_BUTTON_RIGHT);
    Require(f.UI.Read().GuideReceiptKey == "Dropped", "mining receipt did not describe the loose resource");
    walk(517);
    walk(528);
    f.KeyEvent(Key::KEY_TAB);
    f.KeyEvent(Key::KEY_TAB);
    Require(!f.UI.IsExpanded() && !f.UI.Read().GuideOpen, "checking stock did not close the guide");
    f.KeyEvent(Key::KEY_E);
    Require(f.UI.Read().GuideReceiptKey == "Queued", "closed guide suppressed the build request");
    frame();
    f.Input.RefreshActionFeedback();
    f.KeyEvent(Key::KEY_G);
    f.PublishUI();
    Require(f.Session.GetDevices().FindAt(GardenDeviceX, y - 2)
            && f.UI.Read().GuideReceiptKey == "OK" && f.UI.Read().GuideOperation == "BUILD",
            "closed-guide build did not commit or lost its receipt");
    click(GardenDeviceX, y - 2, MouseButton::MOUSE_BUTTON_RIGHT, Mod::MOD_CONTROL);
    Require(f.UI.Read().Fuel == 8, "native supply failed to move coal");
    click(GardenDeviceX, y - 2, MouseButton::MOUSE_BUTTON_RIGHT);
    for (unsigned i = 0; i < GardenMatureSteps + 2; ++i) frame();
    f.PublishUI();
    Require(f.UI.Read().HomeGrowth == GardenMatureSteps && f.UI.Read().Fuel < 8 && !f.PanelToggles && !f.EditorToggles,
            "normal profile did not finish the coal-powered garden through native controls");
}

void InventoryInput() {
    Fixture f;
    f.KeyEvent(Key::KEY_TAB);
    f.KeyEvent(Key::KEY_TAB, ButtonAction::ACTION_REPEAT);
    f.KeyEvent(Key::KEY_TAB, ButtonAction::ACTION_RELEASE);
    Require(f.UI.IsExpanded(), "Tab must open inventory exactly once per press");
    f.KeyEvent(Key::KEY_7);
    Require(f.UI.Read().Selected == 6 && f.Input.GetElementBrush() == pixel::ElementBrush::Disabled,
            "number key did not select a quick slot exclusively");
    // Deliberately use an old 2x DPI event while the camera has a different size.
    f.Camera.SetFramebufferSize({800, 600});
    const auto placement = pixel::ui::InventoryLayout::Placement({2560, 1440});
    const auto slot = pixel::ui::InventoryLayout::QuickSlot(2);
    const MousePointerState pointer{{(placement.X + (slot.X + 24) * 2) / 2,
                                     (placement.Y + (slot.Y + 24) * 2) / 2}, {1280, 720}, {2560, 1440}};
    const auto stamp = f.Session.CurrentCommit();
    const auto projectiles = f.Session.GetFormulaRuntime().Projectiles().size();
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, pointer);
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_RIGHT, ButtonAction::ACTION_PRESS, 0, pointer);
    Require(f.UI.Read().Selected == 2 && f.Session.CurrentCommit() == stamp
                && f.Session.GetFormulaRuntime().Projectiles().size() == projectiles,
            "scaled panel click reached world actions or lost selection");
    f.KeyEvent(Key::KEY_ESCAPE);
    Require(!f.UI.IsExpanded() && f.QuitRequests == 0, "Escape should close inventory before opening the menu");
    f.KeyEvent(Key::KEY_ESCAPE);
    Require(f.QuitRequests == 0 && f.Menu.IsOpen(), "Escape with closed inventory should open the menu");
}

void GameMenuBlocksGameplay() {
    Fixture f;
    f.HoldStick();
    f.KeyEvent(Key::KEY_D);
    f.KeyEvent(Key::KEY_SPACE);
    f.KeyEvent(Key::KEY_ESCAPE);
    f.KeyEvent(Key::KEY_ESCAPE, ButtonAction::ACTION_REPEAT);
    f.KeyEvent(Key::KEY_ESCAPE, ButtonAction::ACTION_RELEASE);
    Require(f.Menu.IsOpen() && f.QuitRequests == 0, "holding Escape must not repeatedly toggle the menu");
    const auto input = f.Input.ConsumePlayerInput();
    Require(input.Horizontal == 0 && !input.Jump, "opening the menu must clear movement and pending jump");

    const auto view = f.Camera.GetView();
    const auto commit = f.Session.CurrentCommit();
    const auto held = f.UI.HeldItem();
    for (Key key : {Key::KEY_D, Key::KEY_SPACE, Key::KEY_R, Key::KEY_TAB, Key::KEY_7,
                    Key::KEY_B, Key::KEY_F1, Key::KEY_F2, Key::KEY_F3, Key::KEY_F4, Key::KEY_EQUAL})
        f.KeyEvent(key);
    const MousePointerState pointer{{600, 300}, {800, 600}, {800, 600}};
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, pointer);
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_RIGHT, ButtonAction::ACTION_PRESS, 0, pointer);
    Require(f.Session.CurrentCommit() == commit && !f.Session.LastAction(pixel::NativeCaller::Input)
                && f.Session.GetFormulaRuntime().Projectiles().empty(), "menu input reached world actions");
    Require(f.UI.HeldItem() == held && !f.UI.IsExpanded() && !f.Input.IsDevicePlacementEnabled()
                && f.PanelToggles == 0 && f.EditorToggles == 0
                && f.Input.GetControlMode() == pixel::ControlMode::Standard
                && f.Camera.GetView().CellSizePixels == view.CellSizePixels,
            "menu input changed inventory, tools, camera or debug panels");

    f.KeyEvent(Key::KEY_ESCAPE);
    f.KeyEvent(Key::KEY_D, ButtonAction::ACTION_REPEAT);
    const auto resumed = f.Input.ConsumePlayerInput();
    Require(!f.Menu.IsOpen() && resumed.Horizontal == 0 && !resumed.Jump,
            "closing the menu replayed a held key or jump");
    f.KeyEvent(Key::KEY_D);
    Require(f.Input.ConsumePlayerInput().Horizontal == 1, "fresh input after closing the menu must work");

    f.KeyEvent(Key::KEY_ESCAPE);
    f.Menu.SetUIScale(1.5f);
    const auto bounds = pixel::ui::GameMenuLayout::Placement({2560, 1440}, f.Menu.GetUIScale());
    const auto quit = pixel::ui::GameMenuLayout::QuitButton();
    const MousePointerState click{{(bounds.X + (quit.X + quit.Width / 2) * bounds.Width / pixel::ui::GameMenuLayout::Width) / 2,
                                  (bounds.Y + (quit.Y + quit.Height / 2) * bounds.Height / pixel::ui::GameMenuLayout::Height) / 2},
                                 {1280, 720}, {2560, 1440}};
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_RIGHT, ButtonAction::ACTION_PRESS, 0, click);
    Require(f.QuitRequests == 0, "right click requested quitting");
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, click);
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_RELEASE, 0, click);
    Require(f.QuitRequests == 1 && f.Menu.IsOpen(), "scaled quit click must issue one request and preserve a declined menu");
}

void ElementBrushInput() {
    Fixture f;
    f.Camera.GetCamera().SetWorldPosition(pixel::WorldPosition::FromCells(100, 100));
    const MousePointerState pointer{{400, 300}, {800, 600}, {800, 600}};
    for (const auto [key, type] : {std::pair{Key::KEY_2, pixel::CellTypeId::Water},
                                  std::pair{Key::KEY_3, pixel::CellTypeId::Steam},
                                  std::pair{Key::KEY_4, pixel::CellTypeId::Fire}}) {
        pixel::testing::SessionAccess::World(f.Session).FillRegion({90, 90, 20, 20}, {});
        f.KeyEvent(key, ButtonAction::ACTION_PRESS, Mod::MOD_SHIFT);
        f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, pointer);
        Require(f.Session.GetWorld().GetCell(100, 100).Type == type
                    && f.Session.LastAction(pixel::NativeCaller::Debug)->Applied(),
                "element shortcut did not paint the clicked world position");
    }
    f.KeyEvent(Key::KEY_B);
    Require(f.Input.GetElementBrush() == pixel::ElementBrush::Disabled && f.Input.IsDevicePlacementEnabled(),
            "device and element tools overlap");
    f.KeyEvent(Key::KEY_3, ButtonAction::ACTION_PRESS, Mod::MOD_SHIFT);
    Require(!f.Input.IsDevicePlacementEnabled(), "element tool retained device placement");
    f.KeyEvent(Key::KEY_1, ButtonAction::ACTION_PRESS, Mod::MOD_SHIFT);
    Require(f.Input.GetElementBrush() == pixel::ElementBrush::Disabled, "normal tool shortcut did not leave the brush");

    f.Input.SetElementBrush(pixel::ElementBrush::Water);
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, pointer);
    f.Input.UpdateHeldMouse(1.f / 60);
    f.Input.OnMouseMove(600, 300);
    f.Input.UpdateHeldMouse(.11f);
    Require(f.Session.GetWorld().GetCell(110, 100).Type == pixel::CellTypeId::Water,
            "holding the element brush must paint at the current pointer");
}

void ConfigureHeldFormulaFromGame() {
    using namespace pixel;
    using Layout = ui::FormulaConfigLayout;
    Fixture f;
    f.KeyEvent(Key::KEY_C);
    Require(f.FormulaConfig.IsOpen(), "formula config did not open without a stick");
    const auto emptyStamp = f.Session.CurrentCommit();
    f.KeyEvent(Key::KEY_ENTER);
    Require(f.Session.CurrentCommit() == emptyStamp, "formula config applied without a stick");
    f.KeyEvent(Key::KEY_ESCAPE);
    Require(!f.FormulaConfig.IsOpen() && !f.Menu.IsOpen(), "Escape did not close only formula config");

    f.HoldStick();
    const auto held = f.UI.HeldItem();
    Require(held.has_value(), "test has no held stick");
    auto &inventory = testing::SessionAccess::Inventory(f.Session);
    items::ItemRef other;
    Require(inventory.CreateStick(inventory.Reference(f.Session.PlayerInventory()), DefaultPlayerProcess(), other)
        == items::Result::Applied, "second stick fixture failed");
    const auto find = [&](items::ItemRef item) { return inventory.FindInstance(f.Session.PlayerInventory(), item); };
    const auto original = *find(*held);
    const auto otherOriginal = *find(other);
    f.KeyEvent(Key::KEY_D);
    f.KeyEvent(Key::KEY_SPACE);
    f.KeyEvent(Key::KEY_C);
    f.KeyEvent(Key::KEY_2);
    f.KeyEvent(Key::KEY_RIGHT);
    const auto input = f.Input.ConsumePlayerInput();
    Require(input.Horizontal == 0 && !input.Jump && f.UI.HeldItem() == held,
            "formula config passed through movement, jump or slot selection");
    const MousePointerState outside{{780, 570}, {800, 600}, {800, 600}};
    for (auto button : {MouseButton::MOUSE_BUTTON_LEFT, MouseButton::MOUSE_BUTTON_RIGHT})
        f.Input.OnMouseButtonEvent(button, ButtonAction::ACTION_PRESS, 0, outside);
    f.Input.UpdateHeldMouse(.2f);
    Require(!f.Session.LastAction(NativeCaller::Input) && *find(*held) == original,
            "modal click or unconfirmed edits changed the world");
    f.KeyEvent(Key::KEY_ESCAPE);
    Require(*find(*held) == original, "closing applied the draft");

    f.KeyEvent(Key::KEY_C);
    f.KeyEvent(Key::KEY_2);
    f.KeyEvent(Key::KEY_RIGHT);
    f.FormulaConfig.SetUIScale(1.5f);
    const auto bounds = Layout::Placement({1600, 1200}, 1.5f);
    const auto point = [&](ui::Rect rect) {
        return MousePointerState{{(bounds.X + (rect.X + rect.Width / 2) * bounds.Width / Layout::Width) / 2,
                                  (bounds.Y + (rect.Y + rect.Height / 2) * bounds.Height / Layout::Height) / 2},
                                 {800, 600}, {1600, 1200}};
    };
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, point(Layout::ApplyButton()));
    const FormulaConfiguration mining{FormulaPattern::Mining, {3, 40}};
    Require(find(*held)->FormulaVersion == original.FormulaVersion + 1
                && ReadFormulaConfiguration(*find(*held)->Formula) == mining && *find(other) == otherOriginal,
            "scaled apply did not install the chosen parameters on only the held stick");
    Require(!f.Session.LastAction(NativeCaller::Input) && f.Session.GetFormulaRuntime().Stats().Roots == 0,
            "applying a configuration cast a formula");
    const auto applied = *find(*held);
    f.Input.OnMouseButtonEvent(MouseButton::MOUSE_BUTTON_LEFT, ButtonAction::ACTION_PRESS, 0, point(Layout::CloseButton()));
    f.KeyEvent(Key::KEY_C);
    f.KeyEvent(Key::KEY_ENTER);
    Require(*find(*held) == applied, "reopening lost the applied configuration or incremented its version");

    f.KeyEvent(Key::KEY_LEFT);
    f.Session.Control(NativeCaller::Driver, api::SetPaused{true});
    f.KeyEvent(Key::KEY_ENTER);
    Require(*find(*held) == applied, "a paused world accepted formula changes");
    f.Session.Control(NativeCaller::Driver, api::SetPaused{false});
    Require(bool(f.Session.ApplyHeldProcess(NativeCaller::Debug, *held, DefaultPlayerProcess())),
            "could not simulate an external edit");
    f.KeyEvent(Key::KEY_ENTER);
    Require(find(*held)->Formula->Identity() == DefaultPlayerProcess().Identity(), "stale draft replaced a newer program");
    const auto epoch = f.Session.WorldEpoch();
    const auto version = find(*held)->FormulaVersion;
    Require(f.Session.ConfigureHeldFormula(epoch + 1, *held, version, mining).Rejection == api::Reason::StaleEpoch
                && f.Session.ConfigureHeldFormula(epoch, *held, version - 1, mining).Rejection == api::Reason::StaleProgram
                && f.Session.ConfigureHeldFormula(epoch, *held, version, {FormulaPattern::Mining, {4, 40}}).Rejection
                    == api::Reason::InvalidProgram,
            "configuration accepted a stale target or an out-of-range parameter");

    for (const auto &pattern : FormulaPatterns()) {
        auto minimum = pattern.Defaults();
        auto maximum = minimum;
        for (size_t i = 0; i < pattern.Parameters.size(); ++i) {
            minimum.Values[i] = pattern.Parameters[i].Minimum;
            maximum.Values[i] = pattern.Parameters[i].Maximum;
        }
        for (auto settings : {minimum, pattern.Defaults(), maximum}) {
            const auto program = BuildConfiguredFormula(settings);
            Require(program && ReadFormulaConfiguration(*program) == settings, "a supported pattern did not compile and decode");
        }
    }
}

} // namespace
int main() {
    try {
        HeldInputAndModes();
        RunningPlayerAndGlobalPause();
        CommandsAndReset();
        PendingResetKeepsView();
        MouseEditing();
        TorchInputWithQueuedClicks();
        FormulaInputAndContinuousAim();
        FormulaInputWithSimulationThread();
        HeldMouseRepeatsAndAims();
        HeldMouseCancellation();
        HeldMouseRespectsInventory();
        HeldMouseWithSimulationThread();
        DeviceInput();
        GardenReceiptOrdering();
        GardenStorageDiagnostic();
        CrystalForegroundInput();
        OrdinaryGardenTrail();
        InventoryInput();
        GameMenuBlocksGameplay();
        ConfigureHeldFormulaFromGame();
        ElementBrushInput();
        std::cout << "Pixel input behavior passed\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

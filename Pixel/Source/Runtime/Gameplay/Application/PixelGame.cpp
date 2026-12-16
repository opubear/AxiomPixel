#include "PixelGame.h"
#include "PixelRuntime.h"
#include "Runtime/Render/Wind/LbmDevice.h"
#include "Axiom.h"
#include "Asset/Loaders/AssetLoader.h"
#include "Core/Hash/HashName.h"
#include "DebugUI/ImguiManager.h"
#include "Engine.h"
#include "HAL/Platform/PlatformInterface.h"
#include "InputManager.h"
#include "Runtime/Gameplay/LLM/PseudoLLM.h"
#include "Log/Log.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {
pixel::GameSession CreateSession(pixel::SessionMode mode) {
    if (mode == pixel::SessionMode::Finite) return pixel::GameSession(mode);
    const auto config = pixel::LaunchSettings::FromEnvironment();
    const auto profiles = AssetLoader::LoadContentFile("PlayerProfiles.json");
    return pixel::GameSession(mode, config.Generation, pixel::MonsterCatalog::Parse(AssetLoader::LoadContentFile("Monsters.json")),
        pixel::items::PlayerProfile::Parse({profiles.data(), profiles.size()}, config.PlayerProfile), config.Stream);
}
} // namespace

PixelGame::PixelGame(bool persistent, std::unique_ptr<pixel::llm::LLM> model)
    : PixelGame(persistent ? pixel::SessionMode::Persistent : pixel::SessionMode::Finite, std::move(model)) {}

PixelGame::PixelGame(pixel::SessionMode mode, std::unique_ptr<pixel::llm::LLM> model)
    : Session(CreateSession(mode)),
      Model(model ? std::move(model) : std::make_unique<pixel::llm::PseudoLLM>()),
      ArtAssets(AssetLoader::LoadContentFile),
      DebugUI(mode != pixel::SessionMode::Temporary || Session.GetPlayerProfile().ShowsDevelopmentPanels()),
      Text(std::make_shared<pixel::ui::NativeText>(AxiomPath::GetProjectRoot() / "Content")), Input(Session, Camera, Presentation, UI, Menu, FormulaConfig, {
          [] { GAxiom->RequestClose(); },
          [this] { DebugUI.Toggle(); }, [this] { DebugUI.ToggleFormulaEditor(); }, [] {
              std::array<int, 2> size{};
              GAxiom->Engine->GetPlatform()->GetFramebufferSize(size[0], size[1]);
              return size; }}) {}

void PixelGame::ConfigureEngine(GameEngine &engine) {
    (void)Text->Locale();
    engine.SetRender(CreatePixelRenderSetup(*this));
    engine.GetInput()->RegisterFrameCallback([this](const FrameInput::Event &event) {
        switch (event.Type) {
        case FrameInput::Kind::Clear:
            ClearInputState();
            break;
        case FrameInput::Kind::Key:
            OnKeyEvent(static_cast<Key>(event.Code), event.Scancode,
                       event.Down ? (event.Repeat ? ButtonAction::ACTION_REPEAT : ButtonAction::ACTION_PRESS)
                                  : ButtonAction::ACTION_RELEASE,
                       static_cast<Mod>(event.Mods));
            break;
        case FrameInput::Kind::MouseButton:
            OnMouseButtonEvent(static_cast<MouseButton>(event.Code),
                               event.Down ? ButtonAction::ACTION_PRESS : ButtonAction::ACTION_RELEASE,
                               event.Mods, event.Pointer);
            break;
        case FrameInput::Kind::MouseMove:
            OnMouseMove(static_cast<float>(event.X), static_cast<float>(event.Y));
            OnMouseMoveDelta(static_cast<float>(event.DeltaX), static_cast<float>(event.DeltaY));
            break;
        }
    });
}

MousePointerState PixelGame::CaptureMousePointer() const {
    auto *platform = GAxiom->Engine->GetPlatform();
    MousePointerState pointer;
    glfwGetCursorPos(platform->GetWindows(), &pointer.Position[0], &pointer.Position[1]);
    glfwGetWindowSize(platform->GetWindows(), &pointer.WindowSize[0], &pointer.WindowSize[1]);
    platform->GetFramebufferSize(pointer.FramebufferSize[0], pointer.FramebufferSize[1]);
    return pointer;
}

void PixelGame::OnMouseButtonEvent(MouseButton button, ButtonAction action, int mods) {
    // Direct interface calls have no queued event. Deferred input uses its snapshot above.
    OnMouseButtonEvent(button, action, mods, CaptureMousePointer());
}

void PixelGame::ConfigureDiagnostics(axiom::diagnostics::CaptureSession &session) {
    Diagnostics = &session;
    const auto scenario = Performance.ConfigureFromEnvironment(session.Available());
    Performance.Attach(session);
    if (scenario == "paused" || scenario == "paused-no-wind-visual")
        Session.Control(pixel::NativeCaller::Driver, pixel::api::SetPaused{true});
    if (scenario == "no-wind-visual" || scenario == "paused-no-wind-visual")
        Presentation.WindVisual.Mode = WindVisualMode::Off;
    if (scenario == "field")
        Presentation.DisplayMode = GridDisplayMode::ForceField;
}

void PixelGame::Initialize() {
    Session.InstallLbmCompute(pixel::render::CreateLbmDevice(*GAxiom->Engine->GetRHI()));
    Session.EnableSimulationThread();
    axiom::BindNameThread(axiom::NameDomain::Simulation, Session.SimulationThreadId());
    GAxiom->Engine->GetPlatform()->SetCursorInputMode(true);
    Input.ResetView();
    if (auto *ui = GAxiom->GetDebugUI()) {
        // The native modal owns input while visible. Debug windows retain their
        // visibility settings, but do not paint or capture input over native modals.
        GAxiom->Engine->GetInput()->SetCaptureCallbacks({
            .LatestEventId = [] { return ImguiManager::LatestInputEventId(); },
            .State = [this, ui] {
                const InputCaptureState capture{.Keyboard = !NativeModalOpen() && ImguiManager::WantsKeyboardCapture(),
                    .Mouse = !NativeModalOpen() && ImguiManager::WantsMouseCapture(),
                    .ProcessedEventId = ui->ProcessedInputEventId()};
                if (capture.Mouse)
                    Input.ClearMouseInputState();
                return capture;
            }});
        ui->SetFrameContent([this] {
            if (NativeModalOpen()) return;
            if (const auto mode = DebugUI.Draw(Session, Camera, Presentation, Input, Performance, WorldWill, UI))
                SetControlMode(*mode);
        });
    }
    axiom::Log::Info("{}", pixel::GameInput::ControlsDescription());
}

void PixelGame::Destroy() {
    if (Session.SimulationThreadId() != std::thread::id{})
        axiom::BindNameThread(axiom::NameDomain::Simulation, {});
}

void PixelGame::FrameBegin() {
    Menu.SetUIScale(UI.GetUIScale());
    FormulaConfig.SetUIScale(UI.GetUIScale());
    DebugUI.ApplyUIScale(UI.GetUIScale());
    ProfileSimulation = Diagnostics && Diagnostics->IsCollecting();
    ObservationViews.AdvanceServiceFrame();
    Session.BeginFrame();
    FormulaConfig.Refresh(Session, UI.HeldItem());
    Input.RefreshActionFeedback();
    WorldWill.Service();
    std::array<int, 2> size{};
    GAxiom->Engine->GetPlatform()->GetFramebufferSize(size[0], size[1]);
    Camera.SetFramebufferSize(size);
    Input.UpdateMousePointer(CaptureMousePointer());
    pixel::performance::FrameProfiler::Count(pixel::performance::Counter::FramebufferPixels,
        uint64_t(std::max(0, size[0])) * uint64_t(std::max(0, size[1])));
}

void PixelGame::FrameEnd() {
    if (ProfileSimulation) Session.MergeSimulationMetrics(Diagnostics->Profiler());
    WorldWill.ResolveCompletedActions();
    if (Performance.IsCollecting()) {
        axiom::diagnostics::Scope scope(axiom::diagnostics::Stage(axiom::diagnostics::EngineStage::MemorySample));
        Performance.SetMemoryUsage(Session.GetWorld().GetMemoryUsage());
    }
}

void PixelGame::Tick(float duration) {
    // Engine worker: input/UI and publication are already finished on the main
    // thread. The renderer consumes its own terrain, actor, camera and UI data.
    PIXEL_PROFILE_SCOPE(GameTick);
    if (!std::isfinite(duration) || duration <= 0)
        return;
    Input.UpdateHeldMouse(duration);
    auto input = Input.ConsumePlayerInput();
    if (Performance.WalkForCapture()) input.Horizontal = 1;
    const bool paused = Session.IsPaused();
    PlayerFrame = Session.CapturePlayerPresentation();
    Session.RunFrame(duration, input, [&] {
        PIXEL_PROFILE_SCOPE(PlayerPresentation);
        PlayerFrame.Advance(duration, input);
        Input.UpdateCamera(duration, PlayerFrame.Motion ? &*PlayerFrame.Motion : nullptr, paused);
        // Release the terrain only after both sides join, so its lifetime and
        // the world's retained-buffer accounting never race.
    }, ProfileSimulation);
    PlayerFrame.Terrain.reset();
}

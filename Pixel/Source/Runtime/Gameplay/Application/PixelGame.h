#pragma once
#include "Runtime/Render/Assets/ArtAssets.h"
#include "Runtime/Gameplay/Camera/GameCamera.h"
#include "Dev/Debug/UI/PixelDebugUI.h"
#include "GamePlay/GameInterface.h"
#include "Runtime/Gameplay/GameSession/GameSession.h"
#include "Runtime/Gameplay/LLMView/ViewService.h"
#include "Runtime/Gameplay/LLM/LLM.h"
#include "Runtime/Gameplay/WorldWill/WorldWill.h"
#include "Runtime/System/IO/Input/GameInput.h"
#include "Dev/Debug/Performance/GameProfiler.h"
#include "Runtime/Render/GamePresentation.h"
#include <memory>

// Engine lifecycle adapter and composition root. Each subsystem owns its state.
class PixelGame final : public IGameInterface {
  public:
    using ControlMode = pixel::ControlMode;
    explicit PixelGame(pixel::SessionMode mode = pixel::SessionMode::Temporary, std::unique_ptr<pixel::llm::LLM> model = {});
    explicit PixelGame(bool persistent, std::unique_ptr<pixel::llm::LLM> model = {});
    // Input callbacks capture this composition root; its address remains stable.
    PixelGame(const PixelGame &) = delete;
    PixelGame &operator=(const PixelGame &) = delete;
    void ConfigureDiagnostics(axiom::diagnostics::CaptureSession &session) override;
    void ConfigureEngine(GameEngine &engine) override;
    pixel::GameSession &GetSession() { return Session; }
    const pixel::GameSession &GetSession() const { return Session; }
    pixel::llm::ViewService &GetObservationViews() { return ObservationViews; }
    pixel::will::WorldWill &GetWorldWill() { return WorldWill; }
    pixel::ui::InventoryUI &GetUI() { return UI; }
    pixel::ui::GameMenuUI &GetGameMenu() { return Menu; }
    pixel::ui::FormulaConfigUI &GetFormulaConfig() { return FormulaConfig; }
    bool IsGameMenuOpen() const { return Menu.IsOpen(); }
    float GetSceneScale() const { return Camera.GetSceneScale(); }
    void SetSceneScale(float scale) { Camera.SetSceneScale(scale); }
    float GetUIScale() const { return UI.GetUIScale(); }
    void SetUIScale(float scale) { UI.SetUIScale(scale); Menu.SetUIScale(scale); FormulaConfig.SetUIScale(scale); }
    pixel::ArtAssetStore &GetArtAssets() { return ArtAssets; }
    void SetControlMode(ControlMode mode) { Input.SetControlMode(mode); }
    ControlMode GetControlMode() const { return Input.GetControlMode(); }
    bool IsDevicePlacementEnabled() const { return Input.IsDevicePlacementEnabled(); }
    std::function<void(WorldGridFrame &)> CreateFramePublisher(std::shared_ptr<const pixel::CharacterAssets> characterArt = {},
        std::shared_ptr<const pixel::MonsterAssets> monsterArt = {}) {
        return Presentation.CreateFramePublisher(Session, Camera, std::move(characterArt), &PlayerFrame, std::move(monsterArt),
            [this] { return UI.SelectedBinding() == pixel::items::ItemRef{pixel::items::ItemId::Torch}; });
    }
    const pixel::World &GetWorld() const { return Session.GetWorld(); }
    pixel::GamePresentation &GetPresentation() { return Presentation; }
    const pixel::GamePresentation &GetPresentation() const { return Presentation; }
    GridView2D GetView() const { return Camera.GetView(); }
    void SetView(const GridView2D &view) { Camera.SetView(view); }
    const pixel::Camera2D &GetCamera() const { return Camera.GetCamera(); }
    void Initialize() override;
    void GameBegin() override {}
    void FrameBegin() override;
    void Tick(float duration) override;
    void ClearInputState() override { Input.ClearInputState(); }
    void FrameEnd() override;
    // Persistent fixtures negotiate saving before shutdown; normal games are temporary.
    void GameEnd() override { WorldWill.Close(); Input.ClearInputState(); }
    void Destroy() override;
    void OnKeyEvent(Key key, int scancode, ButtonAction action, Mod mods) override {
        Input.OnKeyEvent(key, scancode, action, mods);
    }
    void OnMouseMove(float x, float y) override { Input.OnMouseMove(x, y); }
    void OnMouseMoveDelta(float x, float y) override { Input.OnMouseMoveDelta(x, y); }
    void OnMouseButtonEvent(MouseButton button, ButtonAction action, int mods) override;
    void OnMouseButtonEvent(MouseButton button, ButtonAction action, int mods, const MousePointerState &pointer) {
        Input.OnMouseButtonEvent(button, action, mods, pointer);
    }

  private:
    bool NativeModalOpen() const { return Menu.IsOpen() || FormulaConfig.IsOpen(); }
    MousePointerState CaptureMousePointer() const;
    pixel::GameSession Session;
    pixel::llm::ViewService ObservationViews{Session};
    std::unique_ptr<pixel::llm::LLM> Model;
    pixel::will::WorldWill WorldWill{Session, *Model};
    pixel::GameCamera Camera;
    pixel::PlayerPresentation PlayerFrame;
    axiom::diagnostics::CaptureSession *Diagnostics = nullptr;
    bool ProfileSimulation = false;
    pixel::GamePresentation Presentation;
    pixel::ArtAssetStore ArtAssets;
    pixel::PixelDebugUI DebugUI;
    pixel::performance::GameProfiler Performance;
    std::shared_ptr<pixel::ui::NativeText> Text;
    pixel::ui::InventoryUI UI{Session.GetPlayerProfile(), Text};
    pixel::ui::GameMenuUI Menu{Text};
    pixel::ui::FormulaConfigUI FormulaConfig{Text};
    pixel::GameInput Input;
};

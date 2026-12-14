#pragma once
#include "Canvas.h"
#include "NativeText.h"
#include "Runtime/Gameplay/FormulaBridge/FormulaConfiguration.h"
#include "Runtime/Gameplay/GameAPI/Actions.h"

namespace pixel {
class GameSession;

namespace ui {
struct FormulaConfigLayout {
    static constexpr int Width = 560, Height = 330;
    static Rect Placement(std::array<int, 2> framebuffer, float uiScale = 1);
    static Rect CloseButton() { return {446, 16, 90, 34}; }
    static Rect PatternButton(size_t index) { return {24.f + 174.f * index, 104, 164, 42}; }
    static Rect ParameterRow(size_t index) { return {24, 180.f + 40.f * index, 512, 34}; }
    static Rect AdjustButton(size_t index, bool increase) {
        return {increase ? 486.f : 374.f, ParameterRow(index).Y, 50, 34};
    }
    static Rect ApplyButton() { return {380, 271, 156, 34}; }
};

class FormulaConfigUI {
  public:
    explicit FormulaConfigUI(std::shared_ptr<NativeText> text = std::make_shared<NativeText>()) : Text(std::move(text)) {}
    bool IsOpen() const { return Opened; }
    void SetUIScale(float scale);
    void Open(const GameSession &session, std::optional<items::ItemRef> held);
    void Close() { Opened = false; }
    void Refresh(const GameSession &session, std::optional<items::ItemRef> held);
    void SelectPattern(size_t index);
    void FocusParameter(size_t index);
    void AdjustParameter(bool increase);
    void Apply(GameSession &session, std::optional<items::ItemRef> held);
    void PointerPress(float x, float y, std::array<int, 2> framebuffer, GameSession &session,
                      std::optional<items::ItemRef> held);
    const Canvas &Paint();

  private:
    struct View {
        std::optional<items::ItemRef> Target;
        uint64_t Version = 0;
        std::optional<FormulaConfiguration> Installed;
        bool Crystal = false;
        size_t Pattern = 0, Parameter = 0;
        FormulaConfiguration Draft;
        api::Reason Availability = api::Reason::None, Result = api::Reason::None;
        bool Applied = false;
        bool operator==(const View &) const = default;
    };

    bool CanApply() const;
    std::shared_ptr<NativeText> Text;
    std::string PaintedLocale;
    bool Opened = false;
    uint64_t Epoch = 0;
    View State;
    std::optional<View> Painted;
    Canvas Image;
};
} // namespace ui
} // namespace pixel

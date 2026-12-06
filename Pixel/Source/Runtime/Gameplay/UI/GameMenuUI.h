#pragma once
#include "Canvas.h"
#include "NativeText.h"
#include <array>

namespace pixel::ui {
struct GameMenuLayout {
    static constexpr int Width = 300, Height = 196;
    static Rect LanguageButton() { return {232, 12, 56, 34}; }
    static Rect ReturnButton() { return {20, 60, 260, 42}; }
    static Rect QuitButton() { return {20, 112, 260, 42}; }
    static Rect Placement(std::array<int, 2> framebuffer, float uiScale = 1);
};

enum class GameMenuAction { None,
                            Language,
                            Return,
                            Quit };

class GameMenuUI {
  public:
    explicit GameMenuUI(std::shared_ptr<NativeText> text = std::make_shared<NativeText>()) : Text(std::move(text)) {}
    void ToggleLanguage() { Text->ToggleLanguage(); }
    bool IsOpen() const { return Open; }
    void Toggle() { Open = !Open; }
    void SetExitBlocked(bool blocked) { ExitBlocked = blocked; }
    float GetUIScale() const { return Image.UIScale; }
    void SetUIScale(float scale);
    GameMenuAction PointerPress(float x, float y, std::array<int, 2> framebuffer, bool primary) const;
    const Canvas &Paint();

  private:
    std::shared_ptr<NativeText> Text;
    std::string PaintedLocale;
    bool Open = false;
    bool ExitBlocked = false;
    bool PaintedExitBlocked = false;
    Canvas Image;
};
} // namespace pixel::ui

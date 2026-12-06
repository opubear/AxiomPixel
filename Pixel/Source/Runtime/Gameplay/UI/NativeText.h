#pragma once
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace axiom::text { class Font; }
namespace pixel::ui {
// Inventory and menu share the selected language and the two sized glyph atlases.
// All mutation and painting take place at joined frame boundaries.
class NativeText {
  public:
    explicit NativeText(std::filesystem::path content = "Content");
    ~NativeText();
    const std::string &Locale() const;
    bool IsChineseLocale() const;
    void ToggleLanguage();
    std::string Label(std::string_view key, std::string_view source);
    axiom::text::Font &Font(int scale);

  private:
    struct Assets;
    Assets &Load() const;
    std::filesystem::path Content;
    mutable std::string Language;
    mutable std::unique_ptr<Assets> Loaded;
};
}

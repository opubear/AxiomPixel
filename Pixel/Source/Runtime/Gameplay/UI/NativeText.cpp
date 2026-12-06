#include "NativeText.h"
#include "Localization/LocalizationCatalog.h"
#include "Render/Text/Font.h"
#include <cstdlib>
#include <optional>
#include <stdexcept>

namespace pixel::ui {
namespace {
bool ValidPosixField(std::string_view field) {
    constexpr std::string_view allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
    return !field.empty() && field.find_first_not_of(allowed) == field.npos;
}

std::string StartupLocale() {
    const char *value = std::getenv("PIXEL_UI_LOCALE");
    if (!value || !*value) return "en";

    // Only remove POSIX decorations. The catalog owns language-tag validation and spelling.
    std::string_view tag(value);
    for (char separator : {'@', '.'}) {
        if (const auto position = tag.find(separator); position != tag.npos) {
            if (!ValidPosixField(tag.substr(position + 1))) return "en";
            tag = tag.substr(0, position);
        }
    }
    return std::string(tag);
}
}

struct NativeText::Assets {
    axiom::localization::LocalizationCatalog Catalog;
    std::optional<axiom::text::Font> Small, Large;
    explicit Assets(const std::filesystem::path &content)
        : Catalog(content / "Localization") {}
};
NativeText::NativeText(std::filesystem::path content) : Content(std::move(content)), Language(StartupLocale()) {}
NativeText::~NativeText() = default;
NativeText::Assets &NativeText::Load() const {
    if (!Loaded) {
        auto assets = std::make_unique<Assets>(Content);
        try {
            assets->Catalog.SetLocale(Language);
        } catch (const std::invalid_argument &) {
            assets->Catalog.SetLocale("en");
        }
        Language = assets->Catalog.GetLocale();
        Loaded = std::move(assets);
    }
    return *Loaded;
}
const std::string &NativeText::Locale() const {
    Load();
    return Language;
}
bool NativeText::IsChineseLocale() const {
    const auto &locale = Locale();
    return locale == "zh" || locale.starts_with("zh-");
}
void NativeText::ToggleLanguage() {
    auto &catalog = Load().Catalog;
    catalog.SetLocale(IsChineseLocale() ? "en" : "zh");
    Language = catalog.GetLocale();
}
std::string NativeText::Label(std::string_view key, std::string_view source) {
    return Load().Catalog.Resolve(axiom::localization::LocalizedString::FromKey(std::string(key), std::string(source)));
}
axiom::text::Font &NativeText::Font(int scale) {
    if (scale != 1 && scale != 2) throw std::invalid_argument("unsupported native UI font size");
    auto &assets = Load();
    auto &font = scale == 1 ? assets.Small : assets.Large;
    if (!font) font.emplace(Content / "Fonts/PixelUI.otf", scale == 1 ? 12 : 20, 512);
    return *font;
}
}

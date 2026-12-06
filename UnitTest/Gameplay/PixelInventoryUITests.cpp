#include "Runtime/Gameplay/UI/InventoryUI.h"
#include "Render/Text/Font.h"
#include <fstream>
#include <iterator>
#include "Runtime/Gameplay/UI/GameMenuUI.h"
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace pixel;
void Require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
api::GameplayObservation Snapshot() {
    api::GameplayObservation snapshot;
    snapshot.Stamp = {"ui-world", 1, 10, 2};
    api::InventoryObservation inventory;
    inventory.ContainerId = 12;
    inventory.Capacity = 4096;
    inventory.Quantity = 1025;
    inventory.Stacks = {{uint32_t(items::ItemId::Soil), 1, 1000, 20}, {uint32_t(items::ItemId::GoldOre), 1, 25, 0}};
    snapshot.Inventories.push_back(inventory);
    return snapshot;
}
void Click(ui::InventoryUI &ui, ui::Rect bounds, std::array<int, 2> size = {1280, 720}) {
    const auto placement = ui::InventoryLayout::Placement(size);
    const float scale = placement.Width / ui::InventoryLayout::Width;
    Require(ui.PointerPress(placement.X + (bounds.X + 24) * scale, placement.Y + (bounds.Y + 24) * scale, size, true),
        "slot did not consume click");
}
void InventoryAndBindings() {
    ui::InventoryUI ui;
    auto snapshot = Snapshot();
    ui.Publish(&snapshot, {12});
    Require(ui.Read().QuickSlots.size() == 7 && ui.Read().BagSlots.size() == 42 && !ui.IsExpanded(), "wrong initial layout");
    Require(ui.Read().QuickSlots[0].Quantity == 1000 && ui.Read().QuickSlots[0].Reserved == 20 && !ui.Read().BagSlots[7].Item,
        "UI did not project owned inventory values");
    ui.SelectQuickSlot(1);
    ui.ToggleInventory();
    Click(ui, ui::InventoryLayout::BagSlot(6));
    Require(ui.Read().QuickSlots[1].Item == items::ItemId::GoldOre && snapshot.Inventories[0].Quantity == 1025,
        "binding duplicated or mutated inventory");
    snapshot.Inventories[0].Stacks[1].Quantity = 0;
    ui.Publish(&snapshot, {12});
    Require(!ui.Read().QuickSlots[1].Item && ui.Read().QuickSlots[0].Quantity == 1000 && ui.IsExpanded(), "depletion moved other slots or closed UI");
    snapshot.Inventories[0].Stacks[1].Quantity = 8;
    ui.Publish(&snapshot, {12});
    Require(ui.Read().QuickSlots[1].Quantity == 8, "binding did not survive depletion");
    snapshot.Stamp.WorldEpoch++;
    ui.Publish(&snapshot, {12});
    Require(!ui.IsExpanded() && ui.Read().Selected == 0 && !ui.Read().QuickSlots[1].Item, "new world retained prior UI state");
    ui.Publish(nullptr, {12});
    Require(ui.Read().Quantity == 0 && !ui.Read().QuickSlots[0].Item, "missing publication retained stale inventory");
}
void LayoutAndCanvas() {
    ui::InventoryUI ui;
    auto snapshot = Snapshot();
    ui.Publish(&snapshot, {12});
    const auto revision = ui.Paint().Revision;
    Require(ui.Paint().Revision == revision, "unchanged UI regenerated canvas");
    const auto alpha = [&](int x, int y) { return std::to_integer<int>(ui.Paint().Pixels[size_t(y * ui::InventoryLayout::Width + x) * 4 + 3]); };
    Require(alpha(0, 0) == 255 && alpha(20, 200) == 0, "closed canvas has no hotbar or covers hidden bag");
    ui.ToggleInventory();
    Require(ui.Paint().Revision > revision && alpha(20, 200) == 255 && alpha(20, 112) == 0, "expanded canvas panels or gap incorrect");
    for (const auto size : {std::array{1280, 720}, std::array{2560, 1440}, std::array{320, 240}, std::array{800, 1200}}) {
        Click(ui, ui::InventoryLayout::QuickSlot(6), size);
        Require(ui.Read().Selected == 6, "DPI-scaled selection failed");
        Click(ui, ui::InventoryLayout::QuickSlot(0), size);
        const auto placement = ui::InventoryLayout::Placement(size);
        Require(placement.X + placement.Width < size[0] && placement.Y + placement.Height < size[1], "panel escapes viewport");
        Require(ui.PointerPress(placement.X + 2, placement.Y + 2, size, false), "panel padding leaked nonprimary click");
    }
    Require(!ui.PointerPress(5, 5, {0, 0}, true) && !ui.PointerPress(std::numeric_limits<float>::quiet_NaN(), 20, {1280, 720}, true),
        "invalid viewport or coordinates accepted");
    Require(ui.CloseInventory() && !ui.CloseInventory(), "close must report whether Escape was consumed");
    Require(!ui.PointerPress(30, 200, {1280, 720}, true), "hidden bag intercepted world click");
}
void ProfileQuickSlotOverrides() {
    auto snapshot = Snapshot();
    auto &bag = snapshot.Inventories.front();
    bag.Quantity = 3;
    bag.Stacks = {{uint32_t(items::ItemId::Stone), 1, 3, 0}};
    const auto manifest = R"({"DefaultProfile":"inherit","Profiles":{
        "inherit":{"StartingInventory":[{"BagSlot":42,"Item":"stone","Quantity":3}]},
        "override":{"StartingInventory":[{"BagSlot":42,"QuickSlot":6,"Item":"stone","Quantity":3}]}
    }})";
    for (const auto name : {"inherit", "override"}) {
        ui::InventoryUI ui(items::PlayerProfile::Parse(manifest, name));
        ui.Publish(&snapshot, {12});
        const auto &view = ui.Read();
        Require(view.BagSlots[41].Item == items::ItemId::Stone && view.QuickSlots[1] == view.BagSlots[41]
            && view.Quantity == 3, "moving a resource in the bag changed its inherited quick binding or quantity");
        if (std::string_view(name) == "override")
            Require(view.QuickSlots[5] == view.BagSlots[41], "a configured quick binding displaced the inherited binding");
        else
            Require(!view.QuickSlots[5].Item, "omitting QuickSlot assigned an extra binding");
    }
}
void MenuLayoutAndCanvas() {
    ui::GameMenuUI menu;
    Require(!menu.IsOpen() && !menu.Paint().Visible, "native menu must start hidden");
    const auto revision = menu.Paint().Revision;
    menu.Toggle();
    Require(menu.Paint().Visible && menu.Paint().Revision == revision, "opening the menu should reuse painted pixels");
    for (const auto size : {std::array{1280, 720}, std::array{2560, 1440}, std::array{320, 240}, std::array{800, 1200}}) {
        for (float scale : {.5f, 1.f, 1.5f, 4.f}) {
            menu.SetUIScale(scale);
            const auto bounds = ui::GameMenuLayout::Placement(size, scale);
            Require(bounds.X >= 0 && bounds.Y >= 0 && bounds.X + bounds.Width <= size[0]
                && bounds.Y + bounds.Height <= size[1], "menu escaped viewport");
            for (const auto action : {ui::GameMenuAction::Return, ui::GameMenuAction::Quit}) {
                const auto button = action == ui::GameMenuAction::Return ? ui::GameMenuLayout::ReturnButton() : ui::GameMenuLayout::QuitButton();
                const float x = bounds.X + (button.X + button.Width / 2) * bounds.Width / ui::GameMenuLayout::Width;
                const float y = bounds.Y + (button.Y + button.Height / 2) * bounds.Height / ui::GameMenuLayout::Height;
                Require(menu.PointerPress(x, y, size, true) == action, "scaled menu button hit disagrees with layout");
                Require(menu.PointerPress(x, y, size, false) == ui::GameMenuAction::None, "nonprimary menu click activated button");
            }
        }
    }
    Require(menu.PointerPress(0, 0, {1280, 720}, true) == ui::GameMenuAction::None
        && menu.PointerPress(100, 100, {0, 0}, true) == ui::GameMenuAction::None, "outside menu click activated a button");
    menu.Toggle();
    Require(!menu.Paint().Visible, "closed menu remained visible");
}

void LocalizedCanvases() {
    auto text = std::make_shared<ui::NativeText>();
    ui::InventoryUI inventory({}, text);
    ui::GameMenuUI menu(text);
    if (text->IsChineseLocale()) text->ToggleLanguage();
    const auto english = inventory.Paint().Pixels;
    constexpr auto copyUnavailable = "pixel.guide.result.Copy.SessionUnavailable";
    Require(text->Label(copyUnavailable, "Untranslated") == "World unavailable. Recover the session before retrying",
            "English copy refusal missing");
    menu.ToggleLanguage();
    Require(text->Label(copyUnavailable, "Untranslated") == "当前世界不可用，恢复后再试", "Chinese copy refusal missing");
    Require(text->Label("pixel.menu.return", "Return") == "返回游戏", "menu did not select Chinese");
    Require(text->Label("pixel.missing", "Fallback") == "Fallback", "missing translation lost its source");
    std::ifstream catalog("Content/Localization/zh.json", std::ios::binary);
    Require(catalog.good(), "Chinese label catalog missing");
    const std::string labels{std::istreambuf_iterator<char>(catalog), {}};
    for (const auto &glyph : text->Font(1).Layout(labels + "中文").Glyphs)
        Require(glyph.GlyphIndex != 0, "bundled font lacks a native label glyph");
    const auto missing = text->Font(1).Layout("🦕");
    Require(!missing.Glyphs.empty() && missing.Glyphs.front().GlyphIndex == 0, "missing glyph has no visible fallback");
    Require(inventory.Paint().Pixels != english, "language switch kept the cached inventory canvas");
    inventory.ToggleGuide(false);
    inventory.SetGuideReceipt(0, "Garden needs a simulation window of at least 128 cells", "Create.LimitExceeded");
    const auto windowRefusal = inventory.Paint().Pixels;
    inventory.SetGuideReceipt(0, "育圃需要至少 128 格的模拟窗口");
    Require(inventory.Paint().Pixels == windowRefusal, "native guide did not paint the translated window refusal");

    const std::string diagnostic = "rename current.txt: target is a directory";
    inventory.SetGuideReceipt(0, "Could not create the garden. Storage error", "Create.StorageFailure", {}, diagnostic);
    const auto diskRefusal = inventory.Paint().Pixels;
    inventory.SetGuideReceipt(0, "育圃创建失败，存储错误", {}, {}, diagnostic);
    Require(inventory.Paint().Pixels == diskRefusal, "storage failure did not paint a Chinese summary");
    inventory.SetGuideReceipt(0, "育圃创建失败，存储错误", {}, {}, "different file read failure");
    Require(inventory.Paint().Pixels != diskRefusal, "storage diagnostic was not visible below the summary");
    inventory.SetGuideReceipt(0);
    inventory.ToggleGuide(false);
    menu.ToggleLanguage();
    Require(inventory.Paint().Pixels == english, "language round trip changed the English layout");
}

void NativeStorageDiagnosticBytes() {
    ui::InventoryUI inventory;
    inventory.ToggleGuide(false);
    // Stray continuation, overlong slash, surrogate, and scalar above U+10FFFF.
    std::string raw = "煤\x80\xC0\xAF\xED\xA0\x80\xF4\x90\x80\x80/path";
    raw.append("\0\x01\x1B\x7F", 4);
    raw += "\r\n\t木棍\rtruncated\xE2\x82";
    inventory.SetGuideReceipt(0, "Storage error", "Create.StorageFailure", {}, raw);
    const auto painted = inventory.Paint().Pixels;
    Require(inventory.Read().GuideDiagnostic == raw, "painting changed the stored OS diagnostic");

    const auto expected = "煤" + std::string(10, '?') + "/path????\n\t木棍\ntruncated??";
    inventory.SetGuideReceipt(0, "Storage error", "Create.StorageFailure", {}, expected);
    Require(inventory.Paint().Pixels == painted, "native diagnostic lost printable text or displayed unsafe bytes");
}

}
int main() {
    try {
        InventoryAndBindings();
        LocalizedCanvases();
        NativeStorageDiagnosticBytes();
        ProfileQuickSlotOverrides();
        LayoutAndCanvas();
        MenuLayoutAndCanvas();
        std::cout << "Inventory UI state, bindings, canvas and scaled hit testing passed\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

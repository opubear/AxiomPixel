#include "InventoryPainter.h"
#include "CanvasPainter.h"
#include "Core/Text/UTF8.h"
#include <algorithm>
#include <string>
#include <string_view>

namespace pixel::ui {
namespace {
using namespace palette;

class Painter : public CanvasPainter {
  public:
    Painter(std::vector<std::byte> &pixels, NativeText &text) : CanvasPainter(pixels, InventoryLayout::Width, InventoryLayout::Height, text) {}

    void Icon(int x, int y, items::ItemId item) {
        if (item == items::ItemId::Torch) {
            Fill(x + 11, y + 8, 5, 17, {118, 67, 37, 255});
            Fill(x + 12, y + 10, 2, 13, {193, 132, 68, 255});
            Fill(x + 8, y + 4, 11, 8, {238, 103, 32, 255});
            Fill(x + 12, y + 1, 4, 10, {255, 186, 67, 255});
            Fill(x + 11, y + 6, 5, 4, {255, 236, 161, 255});
            return;
        }
        if (item == items::ItemId::WoodenStick) {
            for (int i = 0; i < 22; ++i) {
                Fill(x + 3 + i / 2, y + 24 - i, 5, 2, {91, 53, 26, 255});
                Fill(x + 4 + i / 2, y + 24 - i, 2, 1, {192, 139, 73, 255});
            }
            Fill(x + 12, y + 7, 7, 2, {229, 185, 106, 255});
            return;
        }
        Color base{115, 124, 127, 255}, light{179, 186, 177, 255};
        switch (item) {
        case items::ItemId::Soil: base = {113,77,49,255}; light = {177,124,73,255}; break;
        case items::ItemId::Coal: base = {51,58,66,255}; light = {107,117,126,255}; break;
        case items::ItemId::CopperOre: light = {223,139,77,255}; break;
        case items::ItemId::IronOre: light = {201,169,145,255}; break;
        case items::ItemId::TungstenOre: light = {139,194,210,255}; break;
        case items::ItemId::Sand: base = {190,154,87,255}; light = {233,209,151,255}; break;
        case items::ItemId::Clay: base = {133,80,58,255}; light = {186,127,91,255}; break;
        case items::ItemId::Sandstone: base = {160,112,60,255}; light = {218,176,107,255}; break;
        case items::ItemId::Snow: base = {173,204,219,255}; light = {237,246,250,255}; break;
        case items::ItemId::Ice: base = {71,142,172,255}; light = {153,218,231,255}; break;
        case items::ItemId::Wood: base = {91,57,35,255}; light = {151,105,57,255}; break;
        case items::ItemId::Leaves: base = {50,82,37,255}; light = {121,157,65,255}; break;
        case items::ItemId::GoldOre: light = {249,204,75,255}; break;
        default: break;
        }
        Fill(x + 3, y + 21, 23, 3, {8,14,17,255});
        Fill(x + 3, y + 6, 21, 16, base);
        Fill(x + 7, y + 2, 13, 22, base);
        Fill(x + 1, y + 10, 25, 8, base);
        Fill(x + 7, y + 4, 8, 3, light);
        Fill(x + 5, y + 7, 4, 4, light);
        Fill(x + 16, y + 12, 6, 5, light);
        Fill(x + 10, y + 19, 4, 2, light);
        if (item == items::ItemId::Soil) {
            Fill(x + 7, y + 1, 13, 3, {109,151,91,255});
            Fill(x + 3, y + 5, 19, 3, {81,119,70,255});
        }
    }

    void SlotBox(Rect bounds, const Slot &slot, bool selected, std::string_view key = {}) {
        const int x = int(bounds.X), y = int(bounds.Y);
        Box(x, y, 48, 48, selected ? Gold : Border, selected ? Color{49,54,38,255} : Inset);
        Fill(x + 3, y + 3, 42, 1, {47,60,53,255});
        if (slot.Item) {
            Icon(x + 11, y + 9, *slot.Item);
            const auto count = std::to_string(slot.Quantity);
            const int textX = x + 44 - TextWidth(count);
            Fill(textX - 1, y + 31, TextWidth(count) + 2, 13, Inset);
            Text(textX, y + 30, count, TextColor);
            if (slot.Reserved) Fill(x + 4, y + 40, 3, 3, Gold);
        } else {
            Fill(x + 22, y + 22, 4, 4, {40,53,48,255});
        }
        Text(x + 5, y + 5, key, selected ? Gold : Muted);
    }

};

std::string ItemName(Painter &paint, const Slot &slot) {
    if (!slot.Item) return paint.Label("pixel.bag.empty", "Empty slot");
    auto name = std::string(items::Definition(*slot.Item).Name);
    std::replace(name.begin(), name.end(), '_', ' ');
    return paint.Label("pixel.item." + std::string(items::Definition(*slot.Item).Name), name);
}

// Native paths and OS error messages can contain arbitrary bytes. Only this
// display boundary repairs them; the original diagnostic remains in the view.
size_t DiagnosticCharacterBytes(std::string_view bytes) {
    const auto first = static_cast<uint8_t>(bytes.front());
    if (first < 0x80) return (first >= 0x20 && first != 0x7f) || first == '\t' ? 1 : 0;
    if (first < 0xc2 || first > 0xf4) return 0;

    const size_t size = first < 0xe0 ? 2 : (first < 0xf0 ? 3 : 4);
    if (bytes.size() < size) return 0;
    uint32_t scalar = first & (0x7fu >> size);
    for (size_t i = 1; i < size; ++i) {
        const auto next = static_cast<uint8_t>(bytes[i]);
        if ((next & 0xc0) != 0x80) return 0;
        scalar = (scalar << 6) | (next & 0x3f);
    }
    if ((size == 3 && scalar < 0x800) || (size == 4 && scalar < 0x10000)) return 0;
    return axiom::unicode::IsScalar(scalar) ? size : 0;
}

void PaintStorageDiagnostic(Painter &paint, std::string_view detail) {
    for (int y = 178; !detail.empty() && y + 14 <= InventoryLayout::Height; y += 14) {
        std::string line;
        while (!detail.empty() && detail.front() != '\n' && detail.front() != '\r') {
            const size_t previous = line.size();
            const size_t bytes = DiagnosticCharacterBytes(detail);
            if (bytes) line.append(detail.substr(0, bytes));
            else line.push_back('?');
            if (previous && paint.TextWidth(line) > InventoryLayout::Width - 24) {
                line.resize(previous);
                break;
            }
            detail.remove_prefix(bytes ? bytes : 1);
        }
        paint.Text(12, y, line, Muted);
        if (detail.starts_with('\r')) detail.remove_prefix(1);
        if (detail.starts_with('\n')) detail.remove_prefix(1);
    }
}

void PaintGardenGuide(Painter &paint, const InventoryView &view) {
    std::string receipt = view.GuideReceiptKey.empty() ? view.GuideReceipt
        : paint.Label("pixel.guide.result." + view.GuideReceiptKey, view.GuideReceipt);
    if (!view.GuideOperation.empty())
        receipt = paint.Label("pixel.guide.action." + view.GuideOperation, view.GuideOperation) + " - " + receipt;

    paint.Box(0, 120, InventoryLayout::Width, view.GuideHeight(), Border, Panel);
    paint.Text(12, 129, paint.Label("pixel.guide.title", "Force garden    G to close"), Gold);
    if (!view.GardenSurface) {
        paint.Text(12, 144, view.Persistent ? paint.Label("pixel.guide.enter_saved", "Enter saves this world and opens a new garden")
                                            : paint.Label("pixel.guide.enter_temp", "Enter replaces this temporary world"), TextColor);
        paint.Text(12, 160, view.GuideReceipt.empty() ? paint.Label("pixel.guide.cancel", "G to cancel") : receipt, Muted);
        PaintStorageDiagnostic(paint, view.GuideDiagnostic);
    } else {
        paint.Text(12, 146, paint.Label("pixel.guide.stick", "Walk left for a stick. Find the cyan crystal."), TextColor);
        paint.Text(12, 159, paint.Label("pixel.guide.study", "Right-click to inspect. Shift + right-click to copy."), TextColor);
        paint.Text(12, 172, paint.Label("pixel.guide.cast", "Left-click to cast the push from your stick."), TextColor);
        paint.Text(12, 189, paint.Label("pixel.guide.mine", "Right-click to expose the ore strip 2 cells down."), TextColor);
        paint.Text(12, 202, paint.Label("pixel.guide.cost", "Walk to the drops: 4 stone, 2 copper ore and 8 coal."), TextColor);
        paint.Text(12, 215, paint.Label("pixel.guide.build", "Approach the right flower. E builds its emitter."), TextColor);
        paint.Text(12, 228, paint.Label("pixel.guide.fuel", "Ctrl + right-click emitter: add 8 coal. Right-click: run."), TextColor);
        paint.Text(12, 246, paint.Label("pixel.guide.fuel_count", "Fuel") + " " + std::to_string(view.Fuel) + "   "
            + paint.Label("pixel.guide.home_count", "Home") + " " + std::to_string(view.HomeGrowth)
            + " / " + std::to_string(GardenMatureSteps), Gold);
        if (view.HomeGrowth >= GardenMatureSteps) paint.Text(12, 258, paint.Label("pixel.guide.bloom", "Home flower in bloom"), Gold);
        paint.Text(12, 271, receipt, Gold);
        paint.Text(12, 283, view.Persistent ? paint.Label("pixel.guide.saved", "Progress saved on exit") : paint.Label("pixel.guide.temp", "Temporary garden. Progress ends on exit."), Muted);
    }
}
} // namespace

void PaintInventory(const InventoryView &view, std::vector<std::byte> &pixels, NativeText &text) {
    Painter paint(pixels, text);
    paint.Box(0, 0, InventoryLayout::Width, InventoryLayout::HotbarHeight, Border, Panel);
    paint.Fill(0, 0, 3, InventoryLayout::HotbarHeight, Gold);
    std::string calendar = paint.Label("pixel.bag.quick", "Quick slots");
    if (const auto space = view.CalendarLabel.find(' '); space != std::string::npos) {
        const auto season = view.CalendarLabel.substr(0, space);
        calendar = paint.Label("pixel.season." + season, season) + view.CalendarLabel.substr(space);
    }
    paint.Text(12, 9, calendar, TextColor);
    paint.Text(276, 11, view.Expanded ? paint.Label("pixel.bag.close", "Tab close") : paint.Label("pixel.bag.open", "Tab inventory"), Gold);
    for (size_t i = 0; i < view.QuickSlots.size(); ++i)
        paint.SlotBox(InventoryLayout::QuickSlot(i), view.QuickSlots[i], view.Selected == i && view.QuickSlots[i].Reference().has_value(), std::to_string(i + 1));
    const auto &selected = view.QuickSlots[view.Selected];
    paint.Text(140, 90, paint.Label("pixel.guide.shortcut", "G GARDEN"), Gold);
    paint.Text(12, 90, ItemName(paint, selected), selected.Item ? TextColor : Muted);
    if (selected.Item)
        paint.Text(240, 90, paint.Label("pixel.bag.ready", "Ready") + " " + std::to_string(selected.Quantity - selected.Reserved), Muted);
    if (selected.Item == items::ItemId::WoodenStick && selected.Reference()) {
        const auto shortcut = paint.Label("pixel.formula.shortcut", "C Formula");
        paint.Text(384 - paint.TextWidth(shortcut), 90, shortcut, Gold);
    }

    if (view.GuideOpen) PaintGardenGuide(paint, view);
    if (!view.Expanded) return;
    paint.Box(0, 120, InventoryLayout::Width, InventoryLayout::Height - 120, Border, Panel);
    paint.Text(12, 125, paint.Label("pixel.bag.title", "Inventory"), TextColor, 2);
    const auto capacity = std::to_string(view.Quantity) + " / " + std::to_string(view.Capacity);
    paint.Text(384 - paint.TextWidth(capacity), 136, capacity, Muted);
    paint.Fill(12, 153, 372, 1, Border);
    for (size_t i = 0; i < view.BagSlots.size(); ++i)
        paint.SlotBox(InventoryLayout::BagSlot(i), view.BagSlots[i],
            selected.Reference() && view.BagSlots[i].Reference() == selected.Reference());
    paint.Text(12, InventoryLayout::Height - 34, paint.Label("pixel.bag.assign", "Click item to bind / 1-7 select"), Muted);
    paint.Text(12, InventoryLayout::Height - 19, paint.Label("pixel.bag.dismiss", "Tab or Esc to close"), Gold);
}
} // namespace pixel::ui

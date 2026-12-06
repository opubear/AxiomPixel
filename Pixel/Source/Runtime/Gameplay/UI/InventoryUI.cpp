#include "InventoryUI.h"
#include "InventoryPainter.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace pixel::ui {
Rect InventoryLayout::QuickSlot(size_t index) { return {12.f + float(index) * 54, 30, 48, 48}; }
Rect InventoryLayout::BagSlot(size_t index) {
    return {12.f + float(index % Columns) * 54, 162.f + float(index / Columns) * 54, 48, 48};
}
Rect InventoryLayout::Placement(std::array<int, 2> framebuffer, float uiScale) {
    if (!IsValidUIScale(uiScale))
        throw std::invalid_argument("UIScale must be finite and between 0.25 and 4");
    if (framebuffer[0] <= 0 || framebuffer[1] <= 0)
        return {};
    const float base = std::min({2.f, float(framebuffer[0]) / 1280, float(framebuffer[1]) / 720});
    // Keep the complete expanded inventory reachable, even in a small window.
    const float scale = std::min({base * uiScale, float(framebuffer[0]) / (Width + 32),
                                 float(framebuffer[1]) / (Height + 32)});
    return {16 * scale, 16 * scale, Width * scale, Height * scale};
}

InventoryUI::InventoryUI(items::PlayerProfile profile, std::shared_ptr<NativeText> text) : Text(std::move(text)), Profile(std::move(profile)) {
    for (const auto &entry : Profile.StartingInventory())
        BagTypes[entry.BagSlot] = entry.Amount.Item;

    // Other resources keep a fixed display position even while their stack is empty.
    for (const auto &definition : items::Definitions()) {
        if (!definition.BlockMaterial || std::ranges::find(BagTypes, definition.Id) != BagTypes.end()) continue;
        const auto slot = std::find(BagTypes.begin(), BagTypes.end(), std::nullopt);
        if (slot == BagTypes.end()) throw std::logic_error("player bag layout has no room for all resource types");
        *slot = definition.Id;
    }
    ResetBindings();
}

void InventoryUI::SetUIScale(float scale) {
    if (!IsValidUIScale(scale))
        throw std::invalid_argument("UIScale must be finite and between 0.25 and 4");
    Image.UIScale = scale;
}

void InventoryUI::ResetBindings() {
    Bindings.fill(std::nullopt);
    KnownInstances.clear();
    NeedsStartingBindings = true;
    const auto definitions = items::Definitions();
    for (size_t i = 0; i < std::min(Bindings.size(), definitions.size()); ++i)
        Bindings[i] = items::ItemRef{definitions[i].Id};
    View.Selected = 0;
}

void InventoryUI::ToggleInventory() {
    View.GuideOpen = false;
    View.Expanded = !View.Expanded;
}

void InventoryUI::ToggleGuide(bool persistent) {
    View.Expanded = false;
    View.GuideOpen = !View.GuideOpen;
    View.Persistent = persistent;
}
bool InventoryUI::CloseInventory() {
    if (!View.Expanded)
        return false;
    View.Expanded = false;
    return true;
}
void InventoryUI::SelectQuickSlot(size_t index) {
    if (index < View.QuickSlots.size())
        View.Selected = index;
}

void InventoryUI::ProjectBag(const api::InventoryObservation &bag) {
    // Assign the starting layout before projecting pickups, even if the first UI frame arrives late.
    for (const auto &stack : bag.Stacks) {
        if (stack.InstanceId && !stack.OwnedAtWorldStart) continue;
        ProjectStack(stack);
        if (NeedsStartingBindings && stack.InstanceId) KnownInstances.push_back(stack.InstanceId);
    }
    if (NeedsStartingBindings) ApplyStartingBindings();
    for (const auto &stack : bag.Stacks)
        if (stack.InstanceId && !stack.OwnedAtWorldStart) ProjectStack(stack);
}

void InventoryUI::ProjectStack(const api::ItemStackObservation &stack) {
    if (!stack.Quantity) return;
    const auto item = items::ItemId(stack.ItemId);
    size_t slot = BagTypes.size();
    for (size_t i = 0; i < BagTypes.size(); ++i) {
        if (View.BagSlots[i].Item) continue;
        if (BagTypes[i] == item) {
            slot = i;
            break;
        }
        // Unassigned positions hold additional independent tool instances.
        if (stack.InstanceId && !BagTypes[i] && slot == BagTypes.size()) slot = i;
    }
    if (slot == BagTypes.size()) throw std::logic_error("inventory entry has no visible bag slot");
    View.BagSlots[slot] = {item, stack.Quantity, stack.Reserved, stack.InstanceId, stack.FormulaVersion};
}

void InventoryUI::ApplyStartingBindings() {
    for (const auto &entry : Profile.StartingInventory()) {
        const auto &slot = View.BagSlots[entry.BagSlot];
        if (!entry.QuickSlot) continue;
        // Bind a stack even when depleted. A tool always needs its actual owned identity.
        Bindings[*entry.QuickSlot] = items::Definition(entry.Amount.Item).BlockMaterial
            ? std::optional(items::ItemRef{entry.Amount.Item}) : slot.Reference();
    }
    NeedsStartingBindings = false;
}

void InventoryUI::RefreshQuickSlots() {
    View.QuickSlots.fill({});
    for (size_t i = 0; i < Bindings.size(); ++i)
        for (const auto &slot : View.BagSlots)
            if (Bindings[i] && slot.Item && *slot.Item == Bindings[i]->Item && slot.Instance == Bindings[i]->Instance) {
                View.QuickSlots[i] = slot;
                break;
            }
}

bool InventoryUI::PointerPress(float x, float y, std::array<int, 2> framebuffer, bool primary) {
    const auto placement = InventoryLayout::Placement(framebuffer, GetUIScale());
    if (!placement.Width || !std::isfinite(x) || !std::isfinite(y))
        return false;
    x = (x - placement.X) * InventoryLayout::Width / placement.Width;
    y = (y - placement.Y) * InventoryLayout::Height / placement.Height;
    const bool inHotbar = Rect{0, 0, InventoryLayout::Width, InventoryLayout::HotbarHeight}.Contains(x, y);
    const bool inBag = View.Expanded && Rect{0, 120, InventoryLayout::Width, InventoryLayout::Height - 120}.Contains(x, y);
    const bool inGuide = View.GuideOpen && Rect{0, 120, InventoryLayout::Width, float(View.GuideHeight())}.Contains(x, y);
    if (!inHotbar && !inBag && !inGuide)
        return false;
    if (!primary)
        return true;
    for (size_t i = 0; i < View.QuickSlots.size(); ++i)
        if (InventoryLayout::QuickSlot(i).Contains(x, y))
            SelectQuickSlot(i);
    if (inBag)
        for (size_t i = 0; i < View.BagSlots.size(); ++i)
            if (InventoryLayout::BagSlot(i).Contains(x, y) && View.BagSlots[i].Item) {
                Bindings[View.Selected] = View.BagSlots[i].Reference();
                RefreshQuickSlots();
            }
    return true;
}

void InventoryUI::Publish(const api::GameplayObservation *gameplay, items::ContainerId playerBag,
                          const WorldCalendarSnapshot *calendar) {
    View.CalendarLabel.clear();
    if (calendar) {
        const auto twoDigits = [](uint32_t value) { return (value < 10 ? "0" : "") + std::to_string(value); };
        View.CalendarLabel = std::string(SeasonName(calendar->CurrentSeason)) + " " + std::to_string(calendar->DayOfSeason)
            + " / " + twoDigits(calendar->Hour) + ":" + twoDigits(calendar->Minute);
    }
    // A missing publication never reads mutable live inventory as a substitute.
    const bool newWorld = gameplay && (gameplay->Stamp.WorldEpoch != WorldEpoch || gameplay->Stamp.WorldId != WorldId || Container != playerBag);
    if (newWorld) {
        WorldEpoch = gameplay->Stamp.WorldEpoch;
        WorldId = gameplay->Stamp.WorldId;
        Container = playerBag;
        ResetBindings();
        View.Expanded = false;
    }
    View.Epoch = gameplay ? gameplay->Stamp.WorldEpoch : 0;
    View.GardenSurface.reset();
    View.GardenCrystalEnabled = false;
    View.HomeGrowth = View.Fuel = 0;
    if (gameplay && gameplay->Garden) {
        const auto &garden = gameplay->Garden->State;
        View.GardenSurface = garden.SurfaceY;
        View.GardenCrystalEnabled = garden.CrystalEnabled;
        View.HomeGrowth = garden.HomeGrowth;
        const auto device = std::find_if(gameplay->Devices.begin(), gameplay->Devices.end(), [&](const auto &value) {
            return value.Anchor == api::Cell{GardenDeviceX, garden.SurfaceY - 2};
        });
        if (device != gameplay->Devices.end()) View.Fuel = device->Fuel.value_or(0);
    }
    if (newWorld && GuideReceiptEpoch != WorldEpoch) SetGuideReceipt(WorldEpoch);
    View.BagSlots.fill({});
    View.Capacity = View.Quantity = 0;
    if (gameplay) {
        const auto bag = std::find_if(gameplay->Inventories.begin(), gameplay->Inventories.end(),
            [playerBag](const auto &entry) { return entry.ContainerId == playerBag.Value; });
        if (bag != gameplay->Inventories.end()) {
            View.Capacity = bag->Capacity;
            View.Quantity = bag->Quantity;
            ProjectBag(*bag);
            RefreshQuickSlots();
            for (const auto &entry : View.BagSlots) {
                if (!entry.Instance || std::find(KnownInstances.begin(), KnownInstances.end(), entry.Instance) != KnownInstances.end()) continue;
                KnownInstances.push_back(entry.Instance);
                // Newly picked-up tools become reachable immediately. Preserve
                // the occupied held slot whenever an empty quick slot exists.
                auto target = View.Selected;
                if (HeldItem()) {
                    const auto empty = std::find_if(View.QuickSlots.begin(), View.QuickSlots.end(),
                        [](const auto &value) { return !value.Reference(); });
                    if (empty != View.QuickSlots.end()) target = size_t(empty - View.QuickSlots.begin());
                }
                Bindings[target] = entry.Reference();
                View.Selected = target;
                RefreshQuickSlots();
            }
        }
    }
    RefreshQuickSlots();
}

const Canvas &InventoryUI::Paint() {
    if (!Painted || *Painted != View || PaintedLocale != Text->Locale()) {
        PaintInventory(View, Image.Pixels, *Text);
        PaintedLocale = Text->Locale();
        ++Image.Revision;
        Painted = View;
    }
    return Image;
}
} // namespace pixel::ui

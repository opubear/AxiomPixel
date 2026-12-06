#pragma once

#include "Runtime/Gameplay/GameAPI/GameplayObservations.h"
#include "Runtime/Gameplay/Items/Inventory.h"
#include "Runtime/Gameplay/Items/PlayerProfile.h"
#include "UIScale.h"
#include "Canvas.h"
#include "NativeText.h"
#include "Runtime/Simulation/World/Environment/WorldCalendar.h"
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace pixel::ui {
// Logical pixels are shared by painting and hit testing; input supplies its own
// event's framebuffer extent so queued clicks retain their original DPI scale.
struct InventoryLayout {
    static constexpr int Width = 396, Height = 520, HotbarHeight = 108;
    static constexpr size_t Columns = items::PlayerProfile::QuickSlotCount, Rows = 6, SlotCount = Columns * Rows;
    static_assert(SlotCount == items::PlayerProfile::BagSlotCount);
    static Rect QuickSlot(size_t index);
    static Rect BagSlot(size_t index);
    static Rect Placement(std::array<int, 2> framebuffer, float uiScale = 1);
};

struct Slot {
    std::optional<items::ItemId> Item;
    uint32_t Quantity = 0, Reserved = 0;
    uint64_t Instance = 0, FormulaVersion = 0;
    std::optional<items::ItemRef> Reference() const {
        return Item && Quantity > Reserved ? std::optional(items::ItemRef{*Item, Instance}) : std::nullopt;
    }
    bool operator==(const Slot &) const = default;
};

struct InventoryView {
    bool Expanded = false;
    size_t Selected = 0;
    uint32_t Quantity = 0, Capacity = 0;
    std::string CalendarLabel;
    bool GuideOpen = false, Persistent = false;
    uint64_t Epoch = 0;
    std::optional<int64_t> GardenSurface;
    bool GardenCrystalEnabled = false;
    uint32_t HomeGrowth = 0, Fuel = 0;
    std::string GuideReceipt, GuideReceiptKey, GuideOperation, GuideDiagnostic;
    int GuideHeight() const {
        if (!GuideDiagnostic.empty()) return InventoryLayout::Height - 120;
        return GardenSurface ? 182 : 60;
    }
    std::array<Slot, InventoryLayout::Columns> QuickSlots{};
    std::array<Slot, InventoryLayout::SlotCount> BagSlots{};
    bool operator==(const InventoryView &) const = default;
};

class InventoryUI {
  public:
    explicit InventoryUI(items::PlayerProfile profile = {}, std::shared_ptr<NativeText> text = std::make_shared<NativeText>());
    float GetUIScale() const { return Image.UIScale; }
    void SetUIScale(float scale);
    void ToggleInventory();
    bool CloseInventory();
    void ToggleGuide(bool persistent);
    void SetGuideReceipt(uint64_t epoch, std::string message = {}, std::string key = {}, std::string operation = {}, std::string diagnostic = {}) {
        GuideReceiptEpoch = epoch;
        View.GuideReceipt = std::move(message);
        View.GuideReceiptKey = std::move(key);
        View.GuideOperation = std::move(operation);
        View.GuideDiagnostic = std::move(diagnostic);
    }
    bool IsExpanded() const { return View.Expanded; }
    void SelectQuickSlot(size_t index);
    // Coordinates already converted to framebuffer pixels by the input adapter.
    // Every button is consumed over a panel, only left presses change selection.
    bool PointerPress(float x, float y, std::array<int, 2> framebuffer, bool primary);
    void Publish(const api::GameplayObservation *gameplay, items::ContainerId playerBag,
                 const WorldCalendarSnapshot *calendar = nullptr);
    std::optional<items::ItemRef> HeldItem() const { return View.QuickSlots[View.Selected].Reference(); }
    std::optional<items::ItemRef> SelectedBinding() const { return Bindings[View.Selected]; }
    const InventoryView &Read() const { return View; }
    const Canvas &Paint();

  private:
    std::shared_ptr<NativeText> Text;
    std::string PaintedLocale;
    InventoryView View;
    items::PlayerProfile Profile;
    std::array<std::optional<items::ItemId>, InventoryLayout::SlotCount> BagTypes{};
    std::array<std::optional<items::ItemRef>, InventoryLayout::Columns> Bindings;
    std::vector<uint64_t> KnownInstances;
    bool NeedsStartingBindings = true;
    uint64_t WorldEpoch = 0, GuideReceiptEpoch = 0;
    items::ContainerId Container;
    std::string WorldId;
    Canvas Image;
    std::optional<InventoryView> Painted;
    void ResetBindings();
    void ProjectBag(const api::InventoryObservation &bag);
    void ProjectStack(const api::ItemStackObservation &stack);
    void ApplyStartingBindings();
    void RefreshQuickSlots();
};
} // namespace pixel::ui

#include "ItemFrame.h"
#include <bit>

namespace pixel {
namespace {
std::array<float, 4> ResourceColor(items::ItemId id) {
    using items::ItemId;
    switch (id) {
    case ItemId::Soil: return {.40f, .23f, .13f, 1};
    case ItemId::Stone: return {.42f, .44f, .43f, 1};
    case ItemId::Coal: return {.18f, .19f, .22f, 1};
    case ItemId::CopperOre: return {.67f, .31f, .16f, 1};
    case ItemId::IronOre: return {.49f, .47f, .39f, 1};
    case ItemId::TungstenOre: return {.31f, .47f, .57f, 1};
    case ItemId::GoldOre: return {.82f, .61f, .14f, 1};
    case ItemId::Sand: return {.72f, .56f, .29f, 1};
    case ItemId::Clay: return {.52f, .28f, .25f, 1};
    case ItemId::Sandstone: return {.62f, .41f, .26f, 1};
    case ItemId::Snow: return {.81f, .86f, .89f, 1};
    case ItemId::Ice: return {.39f, .67f, .84f, 1};
    case ItemId::Wood: return {.47f, .26f, .12f, 1};
    case ItemId::Leaves: return {.29f, .49f, .18f, 1};
    case ItemId::Torch: return {.79f, .46f, .16f, 1};
    case ItemId::WoodenStick: break;
    }
    throw std::logic_error("missing dropped resource appearance");
}
} // namespace

void BuildItemFrame(std::span<const api::DroppedItemObservation> items, const Camera2D &camera,
                    std::array<int, 2> framebuffer, WorldGridFrame &output) {
    output.ItemDraws.clear();
    if (output.DisplayMode != GridDisplayMode::Materials || framebuffer[0] <= 0 || framebuffer[1] <= 0) return;
    if (!items.empty()) {
        const size_t tools = std::min(items.size(), items::Inventory::MaximumInstancesPerContainer);
        output.ItemDraws.reserve(std::min(MaximumItemDraws, std::bit_ceil(items.size() + tools * (DroppedItemDrawParts - 1))));
    }
    const auto reference = camera.GetWorldPosition().Cell();
    const auto center = camera.RelativeCellsTo(reference);
    const double scaleX = output.View.CellSizePixels[0], scaleY = output.View.CellSizePixels[1];
    for (const auto &item : items) {
        const auto position = WorldPosition::FromCell({item.Location.AnchorCell.X, item.Location.AnchorCell.Y}, item.Location.Offset);
        const auto point = position.RelativeCellsTo(reference);
        const double x = (point[0] - center[0]) * scaleX + framebuffer[0] / 2.0;
        const double y = (point[1] - center[1]) * scaleY + framebuffer[1] / 2.0;
        if (x < -scaleX || y < -scaleY || x > framebuffer[0] + scaleX || y > framebuffer[1] + scaleY) continue;
        if (!item.Item.Instance) {
            constexpr float half = CentimetersToCells(items::DroppedItem::HalfExtent);
            // Keep individual drops legible when the world view is zoomed out.
            output.ItemDraws.push_back({{float(x), float(y), std::max(2.5f, float(half * scaleX)),
                std::max(2.5f, float(half * scaleY))}, ResourceColor(item.Item.Item), 0, true});
            continue;
        }
        // A pale outline keeps the small wooden pickup legible against soil.
        const auto part = [&](double dx, double dy, double rx, double ry, std::array<float, 4> color) {
            output.ItemDraws.push_back({{float(x + dx * scaleX), float(y + dy * scaleY),
                                         float(rx * scaleX), float(ry * scaleY)}, color, item.Item.Instance});
        };
        part(0, 0, .7, .21, {.86f, .66f, .3f, 1});
        part(0, 0, .6, .12, {.32f, .14f, .045f, 1});
        part(.27, -.22, .08, .22, {.53f, .29f, .1f, 1});
    }
}
} // namespace pixel

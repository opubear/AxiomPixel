#include "CanvasPainter.h"
#include "Render/Text/Font.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace pixel::ui {
CanvasPainter::CanvasPainter(std::vector<std::byte> &pixels, int width, int height, NativeText &text)
    : Pixels(pixels), Width(width), Height(height), Assets(text) {
    if (width <= 0 || height <= 0)
        throw std::invalid_argument("canvas dimensions must be positive");
    Pixels.assign(size_t(width) * height * 4, std::byte{});
}

void CanvasPainter::Fill(int x, int y, int width, int height, Color color) {
    for (int row = std::max(0, y); row < std::min(Height, y + height); ++row)
        for (int column = std::max(0, x); column < std::min(Width, x + width); ++column) {
            const auto offset = size_t(row * Width + column) * 4;
            for (size_t c = 0; c < 4; ++c)
                Pixels[offset + c] = std::byte(color[c]);
        }
}

void CanvasPainter::Box(int x, int y, int width, int height, Color edge, Color body) {
    Fill(x, y, width, height, edge);
    Fill(x + 2, y + 2, width - 4, height - 4, body);
}

int CanvasPainter::TextWidth(std::string_view value, int scale) {
    return int(std::ceil(Assets.Font(scale).Layout(value).Width));
}

void CanvasPainter::Text(int x, int y, std::string_view value, Color color, int scale) {
    auto &font = Assets.Font(scale);
    const auto layout = font.Layout(value);
    const int edge = int(font.GetAtlasEdge());
    const auto atlas = font.GetAtlasPixels();
    for (const auto &glyph : layout.Glyphs) {
        const int left = x + int(std::round(glyph.Bounds[0]));
        const int top = y + int(std::round(glyph.Bounds[1]));
        const int u = int(std::lround(glyph.UV[0] * edge)), v = int(std::lround(glyph.UV[1] * edge));
        const int w = int(std::lround((glyph.UV[2] - glyph.UV[0]) * edge));
        const int h = int(std::lround((glyph.UV[3] - glyph.UV[1]) * edge));
        for (int row = std::max(0, -top); row < std::min(h, Height - top); ++row) {
            for (int col = std::max(0, -left); col < std::min(w, Width - left); ++col) {
                const int coverage = std::to_integer<int>(atlas[((v + row) * edge + u + col) * 4 + 3]);
                if (!coverage) continue;
                const int alpha = (coverage * color[3] + 127) / 255;
                auto *dst = Pixels.data() + ((top + row) * Width + left + col) * 4;
                const int oldAlpha = std::to_integer<int>(dst[3]);
                const int out = alpha * 255 + oldAlpha * (255 - alpha);
                if (!out) continue;
                for (int i = 0; i < 3; ++i)
                    dst[i] = std::byte((color[i] * alpha * 255 + std::to_integer<int>(dst[i]) * oldAlpha * (255 - alpha) + out / 2) / out);
                dst[3] = std::byte((out + 127) / 255);
            }
        }
    }
}
} // namespace pixel::ui

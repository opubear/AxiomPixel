#pragma once
#include "Canvas.h"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace pixel::ui {
inline constexpr float MinimumUIScale = .25f;
inline constexpr float MaximumUIScale = 4.f;

constexpr bool IsValidUIScale(float scale) {
    return scale >= MinimumUIScale && scale <= MaximumUIScale;
}

inline Rect CenteredCanvasPlacement(int width, int height, std::array<int, 2> framebuffer, float uiScale) {
    if (!IsValidUIScale(uiScale))
        throw std::invalid_argument("UIScale must be finite and between 0.25 and 4");
    if (framebuffer[0] <= 0 || framebuffer[1] <= 0)
        return {};
    const float base = std::min({2.f, float(framebuffer[0]) / 1280, float(framebuffer[1]) / 720});
    const float scale = std::min({base * uiScale, float(framebuffer[0]) / (width + 32),
                                  float(framebuffer[1]) / (height + 32)});
    return {(framebuffer[0] - width * scale) / 2, (framebuffer[1] - height * scale) / 2,
            width * scale, height * scale};
}
} // namespace pixel::ui

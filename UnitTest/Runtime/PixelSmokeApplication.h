#pragma once

#include "HAL/Platform/PlatformInterface.h"
#include "Runtime/Gameplay/Application/PixelGame.h"
#include "Runtime/Gameplay/Application/PixelApplication.h"
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <string>
#include <string_view>

inline void MovePixelSmokeCursor(PlatformInterface &platform, double targetX, double targetY, std::string_view fixture) {
    auto *window = platform.GetWindows();
    double actualX = 0, actualY = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    do {
        // GLFW ignores cursor warps until the native window becomes focused.
        if (!glfwGetWindowAttrib(window, GLFW_FOCUSED))
            glfwFocusWindow(window);
        platform.PollEvents();
        glfwSetCursorPos(window, targetX, targetY);
        platform.PollEvents();
        glfwGetCursorPos(window, &actualX, &actualY);
        if (std::abs(actualX - targetX) < 1 && std::abs(actualY - targetY) < 1 && glfwGetWindowAttrib(window, GLFW_FOCUSED))
            return;
        platform.WaitEventsTimeout(.01);
    } while (std::chrono::steady_clock::now() < deadline);

    throw std::runtime_error("native cursor did not reach the " + std::string(fixture) + " fixture target: requested "
        + std::to_string(targetX) + "," + std::to_string(targetY) + "; actual " + std::to_string(actualX) + ","
        + std::to_string(actualY) + "; focused=" + std::to_string(glfwGetWindowAttrib(window, GLFW_FOCUSED)));
}

// Uses production game wiring without enabling environment-driven profiling.
class PixelSmokeApplication final : public PixelApplication {
  public:
    explicit PixelSmokeApplication(std::unique_ptr<PixelGame> game, AxiomSetup setup = {false})
        : PendingGame(std::move(game)) {
        Config = GameConfig::Load();
        Configure(setup);
    }

  protected:
    std::unique_ptr<IGameInterface> CreateGame() override { return std::move(PendingGame); }

  private:
    std::unique_ptr<PixelGame> PendingGame;
};

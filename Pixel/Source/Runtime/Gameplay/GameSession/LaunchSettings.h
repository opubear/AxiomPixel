#pragma once
#include "Runtime/Simulation/World/Generation/WorldGenerator.h"
#include <optional>
#include <string>

namespace pixel {
struct StreamOverrides {
    std::optional<uint32_t> WindowEdge;
    std::optional<uint64_t> BudgetBytes;
    static StreamOverrides FromEnvironment();
};

struct LaunchSettings {
    WorldGenerationSettings Generation;
    StreamOverrides Stream;
    std::string PlayerProfile;

    static WorldGenerationSettings ReadGeneration();
    static LaunchSettings FromEnvironment();
};
} // namespace pixel

#include "LaunchSettings.h"
#include <charconv>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <random>
#include <stdexcept>

namespace pixel {
namespace {
std::optional<uint64_t> ReadNumber(const char *name) {
    const char *value = std::getenv(name);
    if (!value || !*value) return {};
    const char *end = value + std::strlen(value);
    while (value != end && std::isspace(static_cast<unsigned char>(*value))) ++value;
    if (value != end && *value == '+') ++value;

    uint64_t number = 0;
    const auto parsed = std::from_chars(value, end, number);
    if (parsed.ec == std::errc::result_out_of_range)
        throw std::out_of_range(std::string("world setting out of range: ") + name);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
        throw std::invalid_argument(std::string("invalid world setting: ") + name);
    return number;
}
}

StreamOverrides StreamOverrides::FromEnvironment() {
    StreamOverrides values;
    if (auto edge = ReadNumber("PIXEL_SIMULATION_WINDOW")) {
        if (*edge > 2048) throw std::invalid_argument("simulation window must not exceed 2048 cells");
        values.WindowEdge = static_cast<uint32_t>(*edge);
    }
    if (auto mib = ReadNumber("PIXEL_WORLD_BUDGET_MIB")) {
        constexpr uint64_t bytesPerMiB = 1024 * 1024;
        if (*mib > UINT64_MAX / bytesPerMiB) throw std::invalid_argument("world budget exceeds supported range");
        values.BudgetBytes = *mib * bytesPerMiB;
    }
    return values;
}

WorldGenerationSettings LaunchSettings::ReadGeneration() {
    WorldGenerationSettings settings;
    settings.Kind = WorldGeneratorKind::Natural;
    if (const char *kind = std::getenv("PIXEL_WORLD_GENERATOR")) {
        if (std::string_view(kind) == "flat") settings.Kind = WorldGeneratorKind::Flat;
        else if (std::string_view(kind) != "natural") throw std::invalid_argument("PIXEL_WORLD_GENERATOR must be flat or natural");
    }
    if (std::getenv("PIXEL_WORLD_SEED")) {
        settings.Seed = ReadNumber("PIXEL_WORLD_SEED").value_or(0);
    } else {
        std::random_device random;
        settings.Seed = (uint64_t(random()) << 32) ^ uint64_t(random());
    }
    settings.Version = settings.Kind == WorldGeneratorKind::Natural ? LatestNaturalGenerationVersion : 1;
    return settings;
}

LaunchSettings LaunchSettings::FromEnvironment() {
    const char *profile = std::getenv("PIXEL_PLAYER_PROFILE");
    return {ReadGeneration(), StreamOverrides::FromEnvironment(), profile ? profile : ""};
}
} // namespace pixel

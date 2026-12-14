#include "FormulaConfiguration.h"
#include "DefaultProcess.h"
#include <algorithm>
#include <charconv>
#include <string>

namespace pixel {
namespace {
constexpr std::array Patterns{
    FormulaPatternDefinition{FormulaPattern::Bolt, "bolt", "Bolt", "Launches one projectile toward your aim.",
        {{{"speed", "Speed (cells/s)", 20, 80, 10, 60}, {"lifetime", "Lifetime (ticks)", 30, 180, 30, 120}}}},
    FormulaPatternDefinition{FormulaPattern::Mining, "mining", "Mining bolt", "Excavates terrain at the impact point.",
        {{{"radius", "Radius (cells)", 1, 3, 1, 2}, {"speed", "Speed (cells/s)", 20, 80, 10, 40}}}},
    FormulaPatternDefinition{FormulaPattern::Volley, "volley", "Volley", "Fires again after the previous bolt ends and the wait elapses.",
        {{{"shots", "Shots", 2, 4, 1, 3}, {"interval", "Wait after a shot (ticks)", 15, 60, 15, 30}}}},
};

constexpr std::string_view ResourcePrefix = "player/config/v1/";

std::string Source(const FormulaConfiguration &configuration) {
    const auto first = std::to_string(configuration.Values[0]);
    const auto second = std::to_string(configuration.Values[1]);
    const std::string header = "formula 2;\nrun ";
    switch (configuration.Pattern) {
    case FormulaPattern::Bolt:
        return header + "bolt(10, speed(" + first + "), ticks(" + second + "));\n";
    case FormulaPattern::Mining:
        return header + "on_hit(bolt(0, speed(" + second + "), ticks(90)), dig(cells(" + first + ")));\n";
    case FormulaPattern::Volley:
        return header + "repeat(" + first + ", ticks(" + second + "), bolt(10, speed(60), ticks(120)));\n";
    }
    return {};
}

bool ValidValues(const FormulaPatternDefinition &pattern, const FormulaConfiguration &configuration) {
    for (size_t i = 0; i < pattern.Parameters.size(); ++i) {
        const auto &parameter = pattern.Parameters[i];
        const int value = configuration.Values[i];
        if (value < parameter.Minimum || value > parameter.Maximum || (value - parameter.Minimum) % parameter.Step != 0)
            return false;
    }
    return true;
}

bool ReadInt(std::string_view token, int &value) {
    const auto end = token.data() + token.size();
    const auto result = std::from_chars(token.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end;
}
} // namespace

FormulaConfiguration FormulaPatternDefinition::Defaults() const {
    return {Pattern, {Parameters[0].Default, Parameters[1].Default}};
}

std::span<const FormulaPatternDefinition> FormulaPatterns() { return Patterns; }

std::optional<formula::process::ProgramArtifact> BuildConfiguredFormula(const FormulaConfiguration &configuration) {
    const auto pattern = std::ranges::find(Patterns, configuration.Pattern, &FormulaPatternDefinition::Pattern);
    if (pattern == Patterns.end() || !ValidValues(*pattern, configuration))
        return std::nullopt;
    auto resource = std::string(ResourcePrefix) + std::string(pattern->Key) + "/"
        + std::to_string(configuration.Values[0]) + "/" + std::to_string(configuration.Values[1]);
    auto result = formula::process::Compile(resource, Source(configuration));
    if (auto *program = std::get_if<formula::process::ProgramArtifact>(&result))
        return std::move(*program);
    return std::nullopt;
}

std::optional<FormulaConfiguration> ReadFormulaConfiguration(const formula::process::ProgramArtifact &program) {
    if (program.Identity() == DefaultPlayerProcess().Identity())
        return Patterns.front().Defaults();
    std::string_view resource = program.Identity().Resource;
    if (!resource.starts_with(ResourcePrefix))
        return std::nullopt;
    resource.remove_prefix(ResourcePrefix.size());
    const auto separator = resource.find('/');
    if (separator == std::string_view::npos)
        return std::nullopt;
    const auto pattern = std::ranges::find(Patterns, resource.substr(0, separator), &FormulaPatternDefinition::Key);
    if (pattern == Patterns.end())
        return std::nullopt;
    const auto values = resource.substr(separator + 1);
    const auto second = values.find('/');
    FormulaConfiguration configuration{pattern->Pattern};
    if (second == std::string_view::npos || !ReadInt(values.substr(0, second), configuration.Values[0])
        || !ReadInt(values.substr(second + 1), configuration.Values[1]) || !ValidValues(*pattern, configuration)
        || program.Source() != Source(configuration))
        return std::nullopt;
    return configuration;
}
} // namespace pixel

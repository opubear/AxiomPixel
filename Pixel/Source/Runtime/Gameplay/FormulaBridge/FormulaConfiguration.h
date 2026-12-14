#pragma once

#include "Formula/Process/Program.h"
#include <array>
#include <optional>
#include <span>
#include <string_view>

namespace pixel {
enum class FormulaPattern { Bolt, Mining, Volley };

struct FormulaConfiguration {
    FormulaPattern Pattern = FormulaPattern::Bolt;
    std::array<int, 2> Values{60, 120};
    bool operator==(const FormulaConfiguration &) const = default;
};

struct FormulaParameter {
    std::string_view Key;
    std::string_view Label;
    int Minimum, Maximum, Step, Default;
};

struct FormulaPatternDefinition {
    FormulaPattern Pattern;
    std::string_view Key, Label, Description;
    std::array<FormulaParameter, 2> Parameters;
    FormulaConfiguration Defaults() const;
};

std::span<const FormulaPatternDefinition> FormulaPatterns();
std::optional<formula::process::ProgramArtifact> BuildConfiguredFormula(const FormulaConfiguration &configuration);
std::optional<FormulaConfiguration> ReadFormulaConfiguration(const formula::process::ProgramArtifact &program);
} // namespace pixel

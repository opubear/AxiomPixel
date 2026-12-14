#include "FormulaConfigUI.h"
#include "CanvasPainter.h"
#include "UIScale.h"
#include "Runtime/Gameplay/GameSession/GameSession.h"
#include "Runtime/Gameplay/Garden/ForceGardenProgram.h"
#include <algorithm>

namespace pixel::ui {
namespace {
using namespace palette;

const items::ItemInstance *FindHeldStick(const GameSession &session, std::optional<items::ItemRef> held) {
    if (!held || held->Item != items::ItemId::WoodenStick)
        return nullptr;
    return session.GetInventory().FindInstance(session.PlayerInventory(), *held);
}

std::string Label(CanvasPainter &paint, std::string_view key, std::string_view source) {
    return paint.Label(std::string("pixel.formula.") + std::string(key), source);
}

std::string PatternName(CanvasPainter &paint, const FormulaPatternDefinition &pattern) {
    return Label(paint, pattern.Key, pattern.Label);
}

void DrawButton(CanvasPainter &paint, Rect rect, std::string_view label, Color border, Color foreground) {
    paint.Box(int(rect.X), int(rect.Y), int(rect.Width), int(rect.Height), border, Inset);
    paint.Text(int(rect.X + (rect.Width - paint.TextWidth(label)) / 2), int(rect.Y + (rect.Height - 14) / 2), label, foreground);
}
} // namespace

Rect FormulaConfigLayout::Placement(std::array<int, 2> framebuffer, float uiScale) {
    return CenteredCanvasPlacement(Width, Height, framebuffer, uiScale);
}

void FormulaConfigUI::SetUIScale(float scale) {
    if (!IsValidUIScale(scale))
        throw std::invalid_argument("UIScale must be finite and between 0.25 and 4");
    Image.UIScale = scale;
}

void FormulaConfigUI::Open(const GameSession &session, std::optional<items::ItemRef> held) {
    Opened = true;
    Epoch = session.WorldEpoch();
    State = {};
    if (const auto *stick = FindHeldStick(session, held); stick && stick->Formula) {
        State.Target = stick->Ref;
        State.Version = stick->FormulaVersion;
        State.Installed = ReadFormulaConfiguration(*stick->Formula);
        State.Crystal = stick->Formula->Identity() == ForceGardenProgram().Identity();
    }
    const auto patterns = FormulaPatterns();
    if (State.Installed) {
        const auto pattern = std::ranges::find(patterns, State.Installed->Pattern, &FormulaPatternDefinition::Pattern);
        State.Pattern = size_t(pattern - patterns.begin());
        State.Draft = *State.Installed;
    } else {
        State.Draft = patterns.front().Defaults();
    }
    Refresh(session, held);
}

void FormulaConfigUI::Refresh(const GameSession &session, std::optional<items::ItemRef> held) {
    if (!Opened)
        return;
    const auto *stick = FindHeldStick(session, held);
    if (Epoch != session.WorldEpoch())
        State.Availability = api::Reason::StaleEpoch;
    else if (!stick || stick->Ref != State.Target)
        State.Availability = api::Reason::InsufficientItems;
    else if (stick->FormulaVersion != State.Version)
        State.Availability = api::Reason::StaleProgram;
    else if (session.IsPaused())
        State.Availability = api::Reason::GamePaused;
    else if (!session.CanEditWorld())
        State.Availability = api::Reason::NotReady;
    else
        State.Availability = api::Reason::None;
}

void FormulaConfigUI::SelectPattern(size_t index) {
    const auto patterns = FormulaPatterns();
    if (index >= patterns.size() || index == State.Pattern)
        return;
    State.Pattern = index;
    State.Parameter = 0;
    State.Draft = State.Installed && State.Installed->Pattern == patterns[index].Pattern
        ? *State.Installed : patterns[index].Defaults();
    State.Result = api::Reason::None;
    State.Applied = false;
}

void FormulaConfigUI::FocusParameter(size_t index) {
    if (index < State.Draft.Values.size())
        State.Parameter = index;
}

void FormulaConfigUI::AdjustParameter(bool increase) {
    const auto &parameter = FormulaPatterns()[State.Pattern].Parameters[State.Parameter];
    auto &value = State.Draft.Values[State.Parameter];
    const int adjusted = std::clamp(value + (increase ? parameter.Step : -parameter.Step), parameter.Minimum, parameter.Maximum);
    if (adjusted == value)
        return;
    value = adjusted;
    State.Result = api::Reason::None;
    State.Applied = false;
}

bool FormulaConfigUI::CanApply() const {
    return State.Target && State.Availability == api::Reason::None && State.Installed != State.Draft;
}

void FormulaConfigUI::Apply(GameSession &session, std::optional<items::ItemRef> held) {
    Refresh(session, held);
    if (!Opened || !CanApply())
        return;
    const auto result = session.ConfigureHeldFormula(Epoch, *State.Target, State.Version, State.Draft);
    State.Result = result.Rejection;
    State.Applied = bool(result);
    if (result) {
        State.Version = result.Program->Version;
        State.Installed = State.Draft;
        State.Crystal = false;
    }
}

void FormulaConfigUI::PointerPress(float x, float y, std::array<int, 2> framebuffer, GameSession &session,
                                   std::optional<items::ItemRef> held) {
    const auto bounds = FormulaConfigLayout::Placement(framebuffer, Image.UIScale);
    if (!Opened || !bounds.Contains(x, y))
        return;
    x = (x - bounds.X) * FormulaConfigLayout::Width / bounds.Width;
    y = (y - bounds.Y) * FormulaConfigLayout::Height / bounds.Height;
    if (FormulaConfigLayout::CloseButton().Contains(x, y)) {
        Close();
        return;
    }
    if (FormulaConfigLayout::ApplyButton().Contains(x, y)) {
        Apply(session, held);
        return;
    }
    for (size_t i = 0; i < FormulaPatterns().size(); ++i)
        if (FormulaConfigLayout::PatternButton(i).Contains(x, y)) {
            SelectPattern(i);
            return;
        }
    for (size_t i = 0; i < State.Draft.Values.size(); ++i)
        if (FormulaConfigLayout::ParameterRow(i).Contains(x, y)) {
            FocusParameter(i);
            if (FormulaConfigLayout::AdjustButton(i, false).Contains(x, y))
                AdjustParameter(false);
            else if (FormulaConfigLayout::AdjustButton(i, true).Contains(x, y))
                AdjustParameter(true);
            return;
        }
}

const Canvas &FormulaConfigUI::Paint() {
    Image.Visible = Opened;
    if (!Opened || (Painted == State && PaintedLocale == Text->Locale()))
        return Image;

    CanvasPainter paint(Image.Pixels, FormulaConfigLayout::Width, FormulaConfigLayout::Height, *Text);
    paint.Box(0, 0, FormulaConfigLayout::Width, FormulaConfigLayout::Height, Border, Panel);
    paint.Fill(0, 0, FormulaConfigLayout::Width, 3, Gold);
    paint.Text(24, 17, Label(paint, "title", "Configure formula"), TextColor, 2);
    DrawButton(paint, FormulaConfigLayout::CloseButton(), Label(paint, "close", "Close"), Border, TextColor);

    const auto patterns = FormulaPatterns();
    if (State.Target) {
        paint.Text(24, 57, paint.Label("pixel.item.wooden_stick", "Wooden stick") + " #"
            + std::to_string(State.Target->Instance) + "   v" + std::to_string(State.Version), TextColor);
        const auto installed = State.Installed
            ? PatternName(paint, *std::ranges::find(patterns, State.Installed->Pattern, &FormulaPatternDefinition::Pattern))
            : State.Crystal ? Label(paint, "crystal", "Crystal formula") : Label(paint, "custom", "Custom formula");
        paint.Text(24, 77, Label(paint, "equipped", "Equipped") + "  " + installed, Muted);
    } else {
        paint.Text(24, 61, Label(paint, "hold", "Select a wooden stick in the hotbar to configure it."), Gold);
    }

    for (size_t i = 0; i < patterns.size(); ++i) {
        const auto color = i == State.Pattern ? Gold : TextColor;
        DrawButton(paint, FormulaConfigLayout::PatternButton(i), std::to_string(i + 1) + "  " + PatternName(paint, patterns[i]),
                   i == State.Pattern ? Gold : Border, color);
    }
    const auto &pattern = patterns[State.Pattern];
    paint.Text(24, 153, Label(paint, std::string(pattern.Key) + ".description", pattern.Description), Muted);
    for (size_t i = 0; i < pattern.Parameters.size(); ++i) {
        const auto &parameter = pattern.Parameters[i];
        const auto row = FormulaConfigLayout::ParameterRow(i);
        const int value = State.Draft.Values[i];
        paint.Box(int(row.X), int(row.Y), int(row.Width), int(row.Height), i == State.Parameter ? Gold : Border, Inset);
        paint.Text(36, int(row.Y) + 10, Label(paint, parameter.Key, parameter.Label), TextColor);
        DrawButton(paint, FormulaConfigLayout::AdjustButton(i, false), "-", Border, value > parameter.Minimum ? TextColor : Muted);
        DrawButton(paint, FormulaConfigLayout::AdjustButton(i, true), "+", Border, value < parameter.Maximum ? TextColor : Muted);
        const auto number = std::to_string(value);
        paint.Text(455 - paint.TextWidth(number) / 2, int(row.Y) + 10, number, Gold);
    }
    DrawButton(paint, FormulaConfigLayout::ApplyButton(), Label(paint, "apply", "Apply to stick"),
               CanApply() ? Gold : Border, CanApply() ? Gold : Muted);
    const auto reason = State.Availability != api::Reason::None ? State.Availability : State.Result;
    if (reason != api::Reason::None) {
        if (State.Target || reason != api::Reason::InsufficientItems) {
            const auto key = api::ReasonName(reason);
            paint.Text(24, 281, Label(paint, std::string("result.") + key, key), Gold);
        }
    } else if (State.Applied) {
        paint.Text(24, 281, Label(paint, "applied", "Applied. Return to the world and left-click to cast."), Gold);
    } else if (CanApply()) {
        paint.Text(24, 281, Label(paint, "pending", "Apply to replace the equipped formula."), Muted);
    }
    paint.Text(24, 309, Label(paint, "keys", "1-3 Select   Arrows Adjust   Enter Apply   Esc Close"), Muted);

    Painted = State;
    PaintedLocale = Text->Locale();
    ++Image.Revision;
    return Image;
}
} // namespace pixel::ui

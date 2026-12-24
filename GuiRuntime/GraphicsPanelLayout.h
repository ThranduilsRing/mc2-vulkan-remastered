// Options > GRAPHICS layout plans (HUD-UI-10.2 owner pick): which row groups go in which column, and the row metrics, per layout variant.
//
// WHAT: today's two-column layout (Current, the shipped default) plus two mock layouts for the owner to choose from:
//   ThreeColumn    DISPLAY | QUALITY + PERFORMANCE | EFFECTS, today's font, slightly tighter row spacing.
//   DenseTwoColumn DISPLAY + PERFORMANCE | QUALITY + EFFECTS, a smaller font and row pitch.
// WHY: the owner asked for every graphics option on one page with the presets on top (owner-directives 2026-11-28); today's main page needs
// about 450 page units in its left column against a 280-unit budget, so the panel scrolls. The plan and its height/width arithmetic are
// header-only so the unit test proves each mock fits without scrolling and no label runs into its control; drawPanel (code/optionsarea.cpp)
// draws from the same plan. Dev selection only: MC2_OPTIONS_LAYOUT=three|dense; unset keeps the shipped layout pixel-identical.
#pragma once
#include "GraphicsPanelModel.h"
#include "../Gates/gamepad_bindings.h"
#include <string_view>

namespace mc2::options::gfxpanel::layout {

enum class Variant { Current, ThreeColumn, DenseTwoColumn };
inline constexpr int kVariantCount = 3;

// Column groups: one per Section, in the same order (rowGroup casts). Pilot, Camera and Game are the CONTROLS page; AccessVisual and AccessControls the ACCESSIBILITY page.
enum class Group { Display, Quality, Effects, Performance, Filtering, Shading, Pilot, Camera, Game, Gamepad, AccessVisual, AccessControls };
inline constexpr const char* kGroupNames[] = {"DISPLAY", "QUALITY", "EFFECTS", "PERFORMANCE", "TEXTURE FILTERING", "SHADING", "PILOT", "CAMERA", "GAME", "GAMEPAD", "VISUAL", "AUDIO AND CONTROLS"};

// Page geometry in page-local units: the tab area is 610 x 297 and drawPanel scales it by kx / ky. Window padding 4 x 2, column gap 8.
inline constexpr float kPageW = 610.f, kPageH = 297.f, kPadX = 4.f, kPadY = 2.f, kColGap = 8.f;
// Resolution, Video card and Display mode (drawn by the screen itself at the top of DISPLAY: they need the display mode list) and the CLASSIC LOOK button row at its end.
inline constexpr int kScreenRows = 5;   // Resolution, Video card, Monitor, Display mode + the CLASSIC LOOK row
// GAMEPAD (CONTROLS page): one row per bindable action, drawn by the screen itself, plus a DEFAULT row.
inline constexpr int kGamepadRows = gos::gamepad::kActionCount + 1;
// Average glyph advance of the UI face ("agency", condensed) in ems; conservative so the width checks err toward clipping.
inline constexpr float kAvgGlyphEm = 0.47f;
// A combo/slider narrower than this cannot show a value plus its arrow.
inline constexpr float kMinControlW = 60.f;

struct Metrics {
    float font;        // UI font size
    float framePadY;   // ImGuiStyleVar_FramePadding.y
    float spacingY;    // ImGuiStyleVar_ItemSpacing.y
    float headerGap;   // the dummy under a section header's rule
    float labelFrac;   // label share of the column width
};
// Current = drawPanel's numbers before HUD-UI-10.2 (keep them: the shipped layout must not move a pixel).
inline constexpr Metrics kMetrics[kVariantCount] = {
    {9.2f, 0.9f, 1.8f, 1.2f, 0.50f},   // Current
    {9.2f, 0.9f, 1.1f, 1.0f, 0.62f},   // ThreeColumn
    {7.4f, 0.5f, 0.5f, 0.8f, 0.52f},   // DenseTwoColumn
};
inline constexpr const Metrics& metrics(Variant v) { return kMetrics[static_cast<int>(v)]; }
inline constexpr float framePitch(const Metrics& m) { return m.font + 2.f * m.framePadY + m.spacingY; }   // one label + control row
inline constexpr float headerPitch(const Metrics& m) { return m.font + m.spacingY + m.headerGap + m.spacingY; }

struct Column {
    Group groups[3];
    int count;
};
struct Plan {
    int columns;
    Column cols[3];
};

inline constexpr Plan plan(Variant v, bool advanced, bool controls = false, bool access = false) {
    if (access)   // ACCESSIBILITY page (every variant): visual | audio and controls
        return {2, {{{Group::AccessVisual}, 1}, {{Group::AccessControls}, 1}, {}}};
    if (controls)   // CONTROLS page (every variant): camera + gamepad | pilot + game
        return {2, {{{Group::Camera, Group::Gamepad}, 2}, {{Group::Pilot, Group::Game}, 2}, {}}};
    if (advanced)   // ADVANCED page: texture filtering | shading in every variant
        return {2, {{{Group::Filtering}, 1}, {{Group::Shading}, 1}, {}}};
    switch (v) {
    case Variant::ThreeColumn:
        return {3, {{{Group::Display}, 1}, {{Group::Quality, Group::Performance}, 2}, {{Group::Effects}, 1}}};
    case Variant::DenseTwoColumn:
        return {2, {{{Group::Display, Group::Performance}, 2}, {{Group::Quality, Group::Effects}, 2}, {}}};
    case Variant::Current:
    default:
        return {2, {{{Group::Display, Group::Quality}, 2}, {{Group::Effects, Group::Performance}, 2}, {}}};
    }
}

// The pilot-mode controls (not pilot videos or the health bar, which are display choices); they sit in Section::Pilot.
inline constexpr bool isPilotControlRow(const Row& row) {
    const std::string_view k = row.key;
    return k == "PilotMode" || k == "PilotAimAssist" || k == "PilotCamera" || k == "PilotSteering" || k == "PilotDisplay";
}

inline constexpr Group rowGroup(const Row& row, Variant) {
    return static_cast<Group>(static_cast<int>(row.section));   // Section and Group share their values
}

// Rows drawn under a group (the screen's own three rows count under DISPLAY). Counts the Trees row even when no tree models are installed.
inline constexpr int rowsIn(Group g, Variant v) {
    int n = g == Group::Display ? kScreenRows : g == Group::Gamepad ? kGamepadRows : 0;
    for (const Row& row : kRows)
        n += rowGroup(row, v) == g ? 1 : 0;
    return n;
}

// Height a column needs, and the height under the presets row (or the ADVANCED title row) that the columns may use.
inline constexpr float columnHeight(const Plan& p, int col, Variant v) {
    const Metrics& m = metrics(v);
    float h = 0.f;
    for (int i = 0; i < p.cols[col].count; ++i)
        h += headerPitch(m) + static_cast<float>(rowsIn(p.cols[col].groups[i], v)) * framePitch(m);
    return h;
}
inline constexpr float columnBudget(Variant v) { return kPageH - 2.f * kPadY - framePitch(metrics(v)); }
inline constexpr bool fitsWithoutScrolling(Variant v, bool advanced, bool controls = false, bool access = false) {
    const Plan p = plan(v, advanced, controls, access);
    for (int c = 0; c < p.columns; ++c)
        if (columnHeight(p, c, v) > columnBudget(v))
            return false;
    return true;
}

inline constexpr float columnWidth(const Plan& p) { return (kPageW - 2.f * kPadX - static_cast<float>(p.columns - 1) * kColGap) / static_cast<float>(p.columns); }
inline constexpr float labelWidth(const Plan& p, Variant v) { return columnWidth(p) * metrics(v).labelFrac; }
inline constexpr float controlWidth(const Plan& p, Variant v) { return columnWidth(p) - labelWidth(p, v); }
inline constexpr float textWidth(std::string_view s, float font) { return static_cast<float>(s.size()) * kAvgGlyphEm * font; }

// Label shown for a row: the mock layouts shorten the one label that cannot fit a third of the page.
inline constexpr const char* shownLabel(const Row& row, Variant v) {
    if (v != Variant::Current && std::string_view(row.key) == "RemasteredBuildings")
        return "Remastered buildings (exp.)";
    return row.label;
}
// Text after a disabled ray-traced checkbox.
inline constexpr const char* unsupportedNote(Variant v) {
    return v == Variant::Current ? "not supported by this graphics card" : "not supported";
}

// Main-page header row (page units): "PRESETS", five preset buttons, the "chosen for your card" note, then ACCESSIBILITY / CONTROLS / ADVANCED
// right-aligned. One shared plan so drawPanel and the unit test cannot drift (the page buttons once overlapped the presets).
inline constexpr float kPresetX0 = 48.f, kPresetW = 40.f, kPresetGap = 4.f, kHdrNoteGap = 6.f, kHdrNoteChars = 20.f;
inline constexpr float kAccW = 100.f, kPageBtnW = 70.f, kPageBtnGap = 4.f;
inline constexpr float kPageContentMaxX = kPageW - kPadX;
struct HdrRect { float x0, x1; };
inline constexpr HdrRect presetRect(int i) { return {kPresetX0 + i * (kPresetW + kPresetGap), kPresetX0 + i * (kPresetW + kPresetGap) + kPresetW}; }
inline constexpr HdrRect noteRect(float font) {
    const float x0 = presetRect(4).x1 + kHdrNoteGap;
    return {x0, x0 + kHdrNoteChars * kAvgGlyphEm * font};
}
inline constexpr float pageButtonsX0() { return kPageContentMaxX - (kAccW + 2.f * kPageBtnW + 2.f * kPageBtnGap); }
inline constexpr HdrRect pageButtonRect(int i) {   // 0 ACCESSIBILITY, 1 CONTROLS, 2 ADVANCED
    const float x0 = i == 0 ? pageButtonsX0() : pageButtonsX0() + kAccW + kPageBtnGap + (i - 1) * (kPageBtnW + kPageBtnGap);
    return {x0, x0 + (i == 0 ? kAccW : kPageBtnW)};
}

// MC2_OPTIONS_LAYOUT token -> variant ("" and anything else: the shipped layout).
inline constexpr Variant parseVariant(std::string_view s) {
    if (s == "three") return Variant::ThreeColumn;
    if (s == "dense") return Variant::DenseTwoColumn;
    return Variant::Current;
}

}  // namespace mc2::options::gfxpanel::layout

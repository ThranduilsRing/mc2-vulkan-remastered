// Options > GRAPHICS layout (HUD-UI-10.2, owner-approved 2026-12-21): a tab strip under the presets row (DISPLAY | QUALITY | EFFECTS | PERFORMANCE,
// one tab per row group) over a single column of rows; only the active tab's rows draw.
// WHY: the owner asked for every graphics option on one page with the presets on top (owner-directives 2026-11-28). The DEFAULT button sits
// inside the 610 x 297 tab area (449,254,150x32): the tab column stops left of it, the main page window leaves it out of its hit-test, and the
// sub-pages end above it. layoutClear proves it for every page; the plan and its height/width arithmetic are header-only so the unit test can.
#pragma once
#include "GraphicsPanelModel.h"
#include "../Gates/gamepad_bindings.h"
#include <algorithm>
#include <string_view>

namespace mc2::options::gfxpanel::layout {

inline constexpr int kTabCount = 4;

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
// One column of rows per tab, tight rows so the biggest tab (EFFECTS) fits.
inline constexpr Metrics kMetrics = {9.2f, 0.65f, 1.1f, 1.0f, 0.42f};
inline constexpr const Metrics& metrics() { return kMetrics; }
inline constexpr float framePitch(const Metrics& m) { return m.font + 2.f * m.framePadY + m.spacingY; }   // one label + control row
inline constexpr float headerPitch(const Metrics& m) { return m.font + m.spacingY + m.headerGap + m.spacingY; }

// Small screens (1558): below 1000 px of drawable height rows grow so a row is at least 24 px, letters 10 px and a check box 20 px.
// 1080 px and up keeps the shipped metrics exactly.
inline constexpr float kReadableBelow = 1000.f, kStockFrom = 1080.f, kSmallRowPx = 28.f;
inline float smallScreenScale(float drawableHeight, float ky) {
    if (drawableHeight >= kStockFrom || ky <= 0.f) return 1.f;
    const float need = kSmallRowPx / (framePitch(kMetrics) * ky);
    const float target = need > 1.f ? need : 1.f;
    if (drawableHeight < kReadableBelow) return target;
    return 1.f + (target - 1.f) * (kStockFrom - drawableHeight) / (kStockFrom - kReadableBelow);
}
inline Metrics metricsFor(float drawableHeight, float ky) {
    const float s = smallScreenScale(drawableHeight, ky);
    if (s == 1.f) return kMetrics;
    Metrics m = kMetrics;
    m.font *= s; m.framePadY *= s; m.spacingY *= s; m.headerGap *= s;
    m.labelFrac = std::min(0.5f, m.labelFrac * s);
    return m;
}

// Audio, Gameplay and Hotkeys pages (1567): their elements keep the authored page units; on a small screen text grows to the size of the
// graphics rows (font 9.2 * the small-screen scale, bright orange), controls and rows to kClickPx whole pixels, and the hotkeys scroll bar to a
// click target. The same arithmetic draws the text (UiDefs_draw.cpp) and moves the rects (optionsarea.cpp), so what is drawn is what is hit.
inline constexpr float kClickPx = 27.f;
inline constexpr unsigned kBrightOrange = 0xffff8a00u;
struct IRect { int x, y, w, h; };
inline int unitsFor(float px, float scale) { return scale > 0.f ? static_cast<int>(px / scale + 0.999f) : 0; }   // page units that cover px pixels
// Font pixels of an authored font size (capped at 12 units: the 14 and 17 unit buttons must not outgrow their boxes) at small-screen scale uiS.
inline int pageFontPx(int fontSize, float sy, float uiS) { return static_cast<int>(static_cast<float>(fontSize < 12 ? fontSize : 12) * sy * uiS * (kMetrics.font / 11.f) + 0.5f); }
// r grown to at least minW x minH page units: dirX -1 grows to the left, +1 to the right, 0 around the middle; always around the vertical middle.
inline IRect growTo(IRect r, int minW, int minH, int dirX = 0) {
    if (r.w < minW) { r.x -= dirX < 0 ? minW - r.w : dirX == 0 ? (minW - r.w) / 2 : 0; r.w = minW; }
    if (r.h < minH) { r.y -= (minH - r.h) / 2; r.h = minH; }
    return r;
}
// Gameplay colour swatches sit 19 page units apart: a grown swatch stops one unit before the next one, so its click area and selection frame stay off it.
inline constexpr int kSwatchPitch = 19;
inline int swatchWidth(int w, int unitW) { return std::min(std::max(w, unitW), kSwatchPitch - 1); }

struct Column {
    Group groups[3];
    int count;
};
struct Plan {
    int columns;
    Column cols[3];
    bool tabs = false;   // single tab column: no group header, width kTabColW
};
// The tab strip's groups, in order.
inline constexpr Group kTabGroups[kTabCount] = {Group::Display, Group::Quality, Group::Effects, Group::Performance};

inline constexpr Plan plan(bool advanced, bool controls = false, bool access = false, int tab = 0) {
    if (access)   // ACCESSIBILITY page: visual | audio and controls
        return {2, {{{Group::AccessVisual}, 1}, {{Group::AccessControls}, 1}, {}}};
    if (controls)   // CONTROLS page: camera + gamepad | pilot + game
        return {2, {{{Group::Camera, Group::Gamepad}, 2}, {{Group::Pilot, Group::Game}, 2}, {}}};
    if (advanced)   // ADVANCED page: texture filtering | shading in
        return {2, {{{Group::Filtering}, 1}, {{Group::Shading}, 1}, {}}};
        return {1, {{{kTabGroups[tab < 0 ? 0 : tab >= kTabCount ? kTabCount - 1 : tab]}, 1}, {}, {}}, true};
}

// The pilot-mode controls (not pilot videos or the health bar, which are display choices); they sit in Section::Pilot.
inline constexpr bool isPilotControlRow(const Row& row) {
    const std::string_view k = row.key;
    return k == "PilotMode" || k == "PilotAimAssist" || k == "PilotCamera" || k == "PilotSteering" || k == "PilotRumble";
}

inline constexpr Group rowGroup(const Row& row) {
    return static_cast<Group>(static_cast<int>(row.section));   // Section and Group share their values
}

// Rows drawn under a group (the screen's own three rows count under DISPLAY). Counts the Trees row even when no tree models are installed.
inline constexpr int rowsIn(Group g) {
    int n = g == Group::Display ? kScreenRows : g == Group::Gamepad ? kGamepadRows : 0;
    for (const Row& row : kRows)
        n += rowGroup(row) == g ? 1 : 0;
    return n;
}

// Height a column needs, and the height under the presets row (or the ADVANCED title row) that the columns may use.
inline constexpr float columnHeight(const Plan& p, int col) {
    const Metrics& m = metrics();
    float h = 0.f;
    for (int i = 0; i < p.cols[col].count; ++i)
        h += (p.tabs ? 0.f : headerPitch(m)) + static_cast<float>(rowsIn(p.cols[col].groups[i])) * framePitch(m);
    return h;
}
// Budget of the panel window that is actually drawn (panelHeight), not the 297-unit tab area.
inline constexpr float columnBudget(bool subpage = false);
inline constexpr bool fitsWithoutScrolling(bool advanced, bool controls = false, bool access = false) {
    const Plan p = plan(advanced, controls, access);
    for (int c = 0; c < p.columns; ++c)
        if (columnHeight(p, c) > columnBudget(advanced || controls || access))
            return false;
    return true;
}

// The tab column stops left of DEFAULT (x 449) with a margin, so it keeps the full panel height.
inline constexpr float kTabColW = 437.f;
inline constexpr float columnWidth(const Plan& p) { return p.tabs ? kTabColW : (kPageW - 2.f * kPadX - static_cast<float>(p.columns - 1) * kColGap) / static_cast<float>(p.columns); }
inline constexpr float labelWidth(const Plan& p) { return columnWidth(p) * metrics().labelFrac; }
inline constexpr float controlWidth(const Plan& p) { return columnWidth(p) - labelWidth(p); }
inline constexpr float textWidth(std::string_view s, float font) { return static_cast<float>(s.size()) * kAvgGlyphEm * font; }

// Text after a disabled ray-traced checkbox.
inline constexpr const char* unsupportedNote() { return "not supported by this graphics card"; }

// Buttons of the page that no row may touch (page-local units, from data/defs/ui/.../mcl_optionsgraphics.fit and mcl_options.fit minus the
// graphics mount offset 95,156): DEFAULT sits INSIDE the 610 x 297 tab area; ACCEPT and CANCEL sit below it.
struct Rect { float x, y, w, h; };
inline constexpr bool overlaps(const Rect& a, const Rect& b) { return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h; }
inline constexpr Rect kDefaultRect{449.f, 254.f, 150.f, 32.f}, kAcceptRect{386.f, 369.f, 176.f, 40.f}, kCancelRect{49.f, 369.f, 176.f, 40.f};
// Height of the ImGui panel window: it ends above DEFAULT on the sub-pages (a page that needs more scrolls inside it) and spans the whole area on the main page.
inline constexpr float panelHeight(bool subpage) { return subpage ? kDefaultRect.y - 2.f : kPageH; }
inline constexpr float columnBudget(bool subpage) { return panelHeight(subpage) - 2.f * kPadY - framePitch(metrics()); }

// Input hole: the part of the panel window that must not capture the mouse. The TABS main page window spans the whole 610 x 297 area, and DEFAULT sits
// inside it, so DEFAULT is left out of what the window hit-tests (it has to receive its own clicks); sub-pages: no hole.
inline constexpr Rect inputHole(bool subpage) { return !subpage ? kDefaultRect : Rect{0.f, 0.f, 0.f, 0.f}; }
// ImGui stores the hole as whole-pixel shorts (SetWindowHitTestHole truncates offset and size), so the hole is rounded OUTWARD to whole pixels around
// the button's screen rect (origin ox,oy = the window's screen position; kx,ky = screen pixels per page unit, independent per axis).
struct PixRect { int x, y, w, h; };   // offset from the window origin, and size, in whole screen pixels
inline float floorf_(float v) { const int i = static_cast<int>(v); return static_cast<float>(v < static_cast<float>(i) ? i - 1 : i); }
inline float ceilf_(float v) { const int i = static_cast<int>(v); return static_cast<float>(v > static_cast<float>(i) ? i + 1 : i); }
inline PixRect holePixels(const Rect& r, float ox, float oy, float kx, float ky, float winX, float winY) {
    const float x0 = floorf_(ox + r.x * kx - winX), y0 = floorf_(oy + r.y * ky - winY);
    const float x1 = ceilf_(ox + (r.x + r.w) * kx - winX), y1 = ceilf_(oy + (r.y + r.h) * ky - winY);
    return {static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)};
}
// True when the panel's mouse-capturing area (window minus hole, hole as one rect: the window splits into at most 4 strips) misses DEFAULT/ACCEPT/CANCEL.
inline constexpr bool inputAreaClear(bool subpage, float scale = 1.f) {
    const Rect win{0.f, 0.f, kPageW * scale, panelHeight(subpage) * scale};
    const Rect h = inputHole(subpage);
    const Rect hole{h.x * scale, h.y * scale, h.w * scale, h.h * scale};
    const Rect strips[4] = {{win.x, win.y, win.w, hole.y}, {win.x, hole.y + hole.h, win.w, win.h - hole.y - hole.h},
                            {win.x, hole.y, hole.x, hole.h}, {hole.x + hole.w, hole.y, win.w - hole.x - hole.w, hole.h}};
    const Rect btn[3] = {kDefaultRect, kAcceptRect, kCancelRect};
    for (const Rect& b : btn) {
        const Rect sb{b.x * scale, b.y * scale, b.w * scale, b.h * scale};
        if (hole.w <= 0.f) { if (overlaps(win, sb)) return false; continue; }   // no hole: the whole window captures
        for (const Rect& st : strips)
            if (st.w > 0.f && st.h > 0.f && overlaps(st, sb)) return false;
    }
    return true;
}

// Every row (and group header) of a plan, laid out unscrolled and clipped to the panel window, against DEFAULT / ACCEPT / CANCEL. The TABS
// strip is checked too, and every TABS tab must fit without scrolling.
inline constexpr bool layoutClear(bool advanced, bool controls = false, bool access = false, float panelH = -1.f) {
    const bool subpage = advanced || controls || access;
    const Metrics& m = metrics();
    const Rect window{0.f, 0.f, kPageW, panelH < 0.f ? panelHeight(subpage) : panelH};
    const auto clear = [&](const Rect& r) {
        const Rect vis{r.x, r.y, r.w, (r.y + r.h > window.h ? window.h : r.y + r.h) - r.y};
        return !overlaps(vis, kDefaultRect) && !overlaps(vis, kAcceptRect) && !overlaps(vis, kCancelRect);
    };
    const int tabs = !subpage ? kTabCount : 1;
    for (int tab = 0; tab < tabs; ++tab) {
        const Plan p = plan(advanced, controls, access, tab);
        const float colW = columnWidth(p);
        for (int c = 0; c < p.columns; ++c) {
            float y = kPadY + framePitch(m) + (p.tabs ? framePitch(m) : 0.f);   // under the presets row (and the tab strip)
            if (p.tabs && !clear(Rect{kPadX, kPadY + framePitch(m), colW, framePitch(m)})) return false;
            for (int i = 0; i < p.cols[c].count; ++i) {
                const float h = (p.tabs ? 0.f : headerPitch(m)) + static_cast<float>(rowsIn(p.cols[c].groups[i])) * framePitch(m);
                if (!clear(Rect{kPadX + static_cast<float>(c) * (colW + kColGap), y, colW, h})) return false;
                if (p.tabs && y + h > window.h - kPadY) return false;   // a tab never scrolls
                y += h;
            }
        }
    }
    return true;
}

// Pixel fit. The renderer does not draw the model's font: GuiRuntime::FindUiFont (GuiRuntime_internal.h normalizeSize/findUiFont) clamps the request
// to 8..48 and snaps it to the nearest atlas size, so at small windows (800x600: ky 0.75, 6.9 px requested) the real font is 8 px and every row is taller
// than the unit model says. uiFontPx mirrors that choice; tabsSpacingScale shrinks the TABS frame padding / item spacing (never the font) until the
// busiest page fits the window in whole pixels. Current always returns 1 (the shipped layout must not move).
inline int uiFontPx(float fontUnits, float ky) {
    const int req = static_cast<int>(fontUnits * ky);
    const int want = req <= 0 ? 16 : std::clamp(req, 8, 48);
    const int sizes[] = {8, 10, 12, 14, 16, 17, 18, 20, 22, 24, 28, 32, 36, 48};
    int best = sizes[0], bestD = want > best ? want - best : best - want;
    for (const int sz : sizes) {
        const int d = want > sz ? want - sz : sz - want;
        if (d < bestD) { bestD = d; best = sz; }
    }
    return best;
}
// Height in pixels of the busiest column of a page (presets row, TABS strip, rows, headers) at spacing scale sc. roundUp: every item rounds up to a whole
// pixel (worst case of ImGui's cursor rounding); otherwise exact plus 1 px (the cursor floors the running position).
inline float pagePixelsNeeded(bool advanced, bool controls, bool access, float ky, float sc, bool roundUp = true) {
    const Metrics& m = metrics();
    const float font = static_cast<float>(uiFontPx(m.font, ky));
    const float frame = font + 2.f * m.framePadY * ky * sc + m.spacingY * ky * sc;
    const float header = font + 2.f * m.spacingY * ky * sc + m.headerGap * ky;
    const auto up = [roundUp](float x) { return roundUp ? ceilf_(x - 0.001f) : x; };
    const int tabs = !(advanced || controls || access) ? kTabCount : 1;
    float worst = 0.f;
    for (int tab = 0; tab < tabs; ++tab) {
        const Plan p = plan(advanced, controls, access, tab);
        for (int c = 0; c < p.columns; ++c) {
            float h = up(frame) * (p.tabs ? 2.f : 1.f);   // presets row (+ the tab strip)
            for (int i = 0; i < p.cols[c].count; ++i)
                h += (p.tabs ? 0.f : up(header)) + static_cast<float>(rowsIn(p.cols[c].groups[i])) * up(frame);
            worst = std::max(worst, h);
        }
    }
    return worst + (roundUp ? 0.f : 1.f);
}
// Pixels the page may use: the panel window (panelHeight * ky) minus the window padding top and bottom.
inline float pageAvailPixels(bool subpage, float ky) { return panelHeight(subpage) * ky - 2.f * kPadY * ky; }
inline float tabsSpacingScale(bool advanced, bool controls, bool access, float ky) {
    const float avail = pageAvailPixels(advanced || controls || access, ky);
    if (pagePixelsNeeded(advanced, controls, access, ky, 1.f, false) <= avail) return 1.f;   // fits as drawn: keep the approved look
    float lo = 0.f, hi = 1.f;
    for (int i = 0; i < 24; ++i) {
        const float mid = 0.5f * (lo + hi);
        (pagePixelsNeeded(advanced, controls, access, ky, mid) <= avail ? lo : hi) = mid;
    }
    return lo;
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

// 1578: unit colours on Options > GAMEPLAY live in the old palette box (page-local 10,125,288,162). The 32 quick swatches are a clean
// 8 x 4 grid, base and stripe are two larger fields, and CUSTOM COLOR opens the wheel panel in the same page-local area (inside the page
// frame and clear of DEFAULT/ACCEPT/CANCEL). The screen draws and hit-tests from these same numbers.
inline constexpr float kOptionsPageH = 409.f;
inline constexpr Rect kUnitColorsRegion{10.f, 148.f, 288.f, 139.f};   // x 10..298, y 148..287
inline constexpr IRect kBaseField{12, 150, 116, 62};
inline constexpr IRect kStripeField{12, 219, 116, 62};
inline constexpr int kSwatchCols = 8, kSwatchRows = 4;
inline constexpr int kSwatchW = 17, kSwatchH = 25, kSwatchGapX = 3, kSwatchGapY = 4;
inline constexpr int kSwatchPitchX = kSwatchW + kSwatchGapX, kSwatchPitchY = kSwatchH + kSwatchGapY;
inline constexpr int kPaletteX = 136, kPaletteY = 150;
inline constexpr IRect swatchRect(int i) {
    return {kPaletteX + (i % kSwatchCols) * kSwatchPitchX, kPaletteY + (i / kSwatchCols) * kSwatchPitchY, kSwatchW, kSwatchH};
}
inline constexpr IRect kCustomButton{136, 266, 157, 20};
inline constexpr IRect kColorPanelTab{16, 150, 62, 16};
inline constexpr int kColorPanelTabStep = 66;
inline constexpr IRect kColorWheel{16, 169, 104, 90};
inline constexpr int kColorControlsX = 128, kColorControlsW = 164, kColorLabelW = 48;
inline constexpr int kColorRowY = 169, kColorRowPitch = 14, kColorHexY = 210;
// The preset row and the ACCESSIBILITY / CONTROLS / ADVANCED group share one line only when both fit with a gap between: the group is
// measured with the presets (each has its own minimum width), and moves to the next row when they cannot.
inline constexpr bool presetRowFitsPageButtons(float presetEndX, float contentMaxX, float groupW, float gap) {
    return presetEndX + gap <= contentMaxX - groupW;
}

// Custom Color rows are kColorRowPitch apart for a frame of the stock text size; larger text grows the pitch by this many page units per row
// (frame height and the 1.5 spacing in pixels, ky = pixels per page unit). The hex row follows three pitches down, the lower controls four.
// The frame height of a slider row as ImGui draws it: the atlas font px times the Text size multiplier (GuiRuntime applies it to the font scale).
inline constexpr float colorFramePx(float fontPx, float textMul, float framePadY, float ky) { return fontPx * textMul + 2.f * framePadY * ky; }
inline constexpr float colorRowGrow(float framePx, float ky) {
    const float grow = (framePx + 1.5f * ky) / ky - static_cast<float>(kColorRowPitch);
    return grow > 0.f ? grow : 0.f;
}
inline constexpr int kColorOldLabelY = 223, kColorSwatchY = 233, kColorSwatchH = 18;
inline constexpr IRect kColorOldSwatch{128, 233, 78, 18}, kColorNewSwatch{214, 233, 78, 18};
inline constexpr IRect kColorOkButton{128, 257, 78, 20}, kColorCancelButton{214, 257, 78, 20};
inline constexpr Rect rectOf(IRect r) { return {static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.w), static_cast<float>(r.h)}; }
inline constexpr bool insideRect(const Rect& inner, const Rect& outer) {
    return inner.x >= outer.x && inner.y >= outer.y && inner.x + inner.w <= outer.x + outer.w && inner.y + inner.h <= outer.y + outer.h;
}
inline constexpr bool unitColorsLayoutClear() {
    const Rect region = kUnitColorsRegion;
    if (!insideRect(region, {0.f, 0.f, kPageW, kOptionsPageH}) || overlaps(region, kDefaultRect) || overlaps(region, kAcceptRect) || overlaps(region, kCancelRect))
        return false;
    if (!insideRect(rectOf(kBaseField), region) || !insideRect(rectOf(kStripeField), region) || !insideRect(rectOf(kCustomButton), region)
        || !insideRect(rectOf(kColorWheel), region) || !insideRect(rectOf(kColorOldSwatch), region) || !insideRect(rectOf(kColorNewSwatch), region)
        || !insideRect(rectOf(kColorOkButton), region) || !insideRect(rectOf(kColorCancelButton), region))
        return false;
    if (overlaps(rectOf(kBaseField), rectOf(kStripeField)) || overlaps(rectOf(kBaseField), rectOf(swatchRect(0))) || overlaps(rectOf(kStripeField), rectOf(kCustomButton)))
        return false;
    for (int i = 0; i < kSwatchCols * kSwatchRows; ++i) {
        const Rect s = rectOf(swatchRect(i));
        if (!insideRect(s, region) || overlaps(s, rectOf(kColorWheel)) || overlaps(s, rectOf(kCustomButton)))
            return false;
    }
    for (int t = 0; t < 2; ++t)
        if (!insideRect(rectOf(IRect{kColorPanelTab.x + t * kColorPanelTabStep, kColorPanelTab.y, kColorPanelTab.w, kColorPanelTab.h}), region))
            return false;
    if (kColorWheel.x + kColorWheel.w >= kColorControlsX || kColorControlsX + kColorControlsW > static_cast<int>(region.x + region.w) - 6)
        return false;
    if (overlaps(rectOf(kColorOldSwatch), rectOf(kColorNewSwatch)) || overlaps(rectOf(kColorOkButton), rectOf(kColorCancelButton)))
        return false;
    if (overlaps(rectOf(kColorOldSwatch), rectOf(kColorOkButton)) || overlaps(rectOf(kColorNewSwatch), rectOf(kColorCancelButton)))
        return false;
    if (kColorRowY + 3 * kColorRowPitch > kColorOldLabelY || kColorHexY >= kColorOldLabelY || kColorSwatchY + kColorSwatchH >= kColorOkButton.y)
        return false;
    return true;
}

}  // namespace mc2::options::gfxpanel::layout

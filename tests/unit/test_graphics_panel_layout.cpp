// HUD-UI-10.2: the Options > GRAPHICS tabs layout (GuiRuntime/GraphicsPanelLayout.h): one tab's rows show without scrolling, no label runs into its
// control, and nothing touches DEFAULT/ACCEPT/CANCEL on any page, at 800x600, 1920x1080 and 4096x2160.
#include "doctest.h"
#include "../../GuiRuntime/GraphicsPanelLayout.h"
#include <string_view>

namespace gp = mc2::options::gfxpanel;
namespace gl = mc2::options::gfxpanel::layout;

namespace {
bool advancedRow(const gp::Row& row) { return row.section == gp::Section::Filtering || row.section == gp::Section::Shading; }
bool controlsRow(const gp::Row& row) { return row.section == gp::Section::Pilot || row.section == gp::Section::Camera || row.section == gp::Section::Game; }
bool accessRow(const gp::Row& row) { return gp::isAccessibilitySection(row.section); }

int columnsHolding(const gl::Plan& p, gl::Group g) {
    int n = 0;
    for (int c = 0; c < p.columns; ++c)
        for (int i = 0; i < p.cols[c].count; ++i)
            n += p.cols[c].groups[i] == g ? 1 : 0;
    return n;
}
}  // namespace

TEST_CASE("graphics layout/every tab fits without scrolling and every main-page row is on exactly one tab") {
    int total = 0;
    for (int tab = 0; tab < gl::kTabCount; ++tab) {
        const gl::Plan p = gl::plan(false, false, false, tab);
        REQUIRE(p.columns == 1);
        CHECK(p.tabs);
        CHECK(gl::columnHeight(p, 0) <= gl::panelHeight(false) - 2.f * gl::kPadY - 2.f * gl::framePitch(gl::metrics()));
        total += gl::rowsIn(gl::kTabGroups[tab]);
    }
    CHECK(total == gl::rowsIn(gl::Group::Display) + gl::rowsIn(gl::Group::Quality) + gl::rowsIn(gl::Group::Effects) + gl::rowsIn(gl::Group::Performance));
    CHECK(gl::plan(false, false, false, 99).cols[0].groups[0] == gl::Group::Performance);   // out of range clamps
    CHECK(gl::fitsWithoutScrolling(true));
    CHECK(gl::fitsWithoutScrolling(false, false, true));
}

TEST_CASE("graphics layout/every row is drawn exactly once") {
    const gl::Plan advanced = gl::plan(true), controls = gl::plan(false, true), access = gl::plan(false, false, true);
        for (const gp::Row& row : gp::kRows) {
            const gl::Group g = gl::rowGroup(row);
            int onMain = 0;   // the main page is spread over its tabs
            for (int tab = 0; tab < gl::kTabCount; ++tab) onMain += columnsHolding(gl::plan(false, false, false, tab), g);
            const int onAdv = columnsHolding(advanced, g), onCtl = columnsHolding(controls, g), onAcc = columnsHolding(access, g);
            CHECK(onMain + onAdv + onCtl + onAcc == 1);
            CHECK(onAdv == (advancedRow(row) ? 1 : 0));
            CHECK(onCtl == (controlsRow(row) ? 1 : 0));
            CHECK(onAcc == (accessRow(row) ? 1 : 0));
        }
        // DISPLAY carries the screen's resolution, card and mode rows on the main page.
        CHECK(columnsHolding(gl::plan(false), gl::Group::Display) == 1);
}

TEST_CASE("graphics layout/the pilot controls live in Section::Pilot on the CONTROLS page ") {
    int pilotRows = 0;
    for (const gp::Row& row : gp::kRows) {
        pilotRows += gl::isPilotControlRow(row) ? 1 : 0;
        if (gl::isPilotControlRow(row)) CHECK(row.section == gp::Section::Pilot);
    }
    CHECK(pilotRows == 4);
    CHECK(gl::rowsIn(gl::Group::Pilot) >= 4);
}

TEST_CASE("graphics layout/no label runs into its control") {
    const gl::Metrics& m = gl::metrics();
    for (int tab = 0; tab < gl::kTabCount; ++tab) {
        const gl::Plan p = gl::plan(false, false, false, tab);
        CHECK(gl::controlWidth(p) >= gl::kMinControlW);
        for (const gp::Row& row : gp::kRows) {
            if (gl::rowGroup(row) != gl::kTabGroups[tab] || advancedRow(row) || controlsRow(row) || accessRow(row)) continue;
            CAPTURE(row.key);
            CHECK(gl::textWidth(row.label, m.font) <= gl::labelWidth(p) - 2.f);
        }
        // The disabled ray-traced note sits after a checkbox inside the control area.
        CHECK(m.font + 2.f * m.framePadY + 4.f + gl::textWidth(gl::unsupportedNote(), m.font) <= gl::controlWidth(p));
    }
}

TEST_CASE("graphics layout/the page buttons do not overlap the presets row") {
    const float font = gl::metrics().font;
    for (int i = 1; i < 5; ++i) CHECK(gl::presetRect(i).x0 >= gl::presetRect(i - 1).x1);
    CHECK(gl::noteRect(font).x0 >= gl::presetRect(4).x1);
    CHECK(gl::noteRect(font).x1 <= gl::pageButtonRect(0).x0);
    CHECK(gl::presetRect(4).x1 <= gl::pageButtonRect(0).x0);
    for (int i = 1; i < 3; ++i) CHECK(gl::pageButtonRect(i).x0 >= gl::pageButtonRect(i - 1).x1);
    CHECK(gl::pageButtonRect(2).x1 <= gl::kPageContentMaxX + 0.001f);
}

TEST_CASE("graphics layout/no row, label or control touches DEFAULT, ACCEPT or CANCEL on any page") {
    CHECK(gl::layoutClear(false));
    CHECK(gl::layoutClear(true));
    CHECK(gl::layoutClear(false, true));
    CHECK(gl::layoutClear(false, false, true));
}

TEST_CASE("graphics layout/the panel's mouse-capturing area never covers DEFAULT, ACCEPT or CANCEL") {
    // 1920x1080 and 4096x2160 UI scales (page 610 wide maps to roughly 0.95x .. 2.0x of a 1280-wide design), plus the extremes between.
    for (const float scale : {0.75f, 1.0f, 1.5f, 1.8f, 2.0f, 2.13f, 3.0f})
        for (const bool subpage : {false, true}) {
            CAPTURE(scale); CAPTURE(subpage);
            CHECK(gl::inputAreaClear(subpage, scale));
        }
}

TEST_CASE("graphics layout/every pixel of DEFAULT is inside the whole-pixel hit-test hole (fractional origins, independent X/Y scales)") {
    // ImGui stores the hole as integer shorts relative to the window; emulate that truncation and click every button edge.
    for (const float ox : {0.f, 0.25f, 0.5f, 0.75f, 100.3f, 351.9f})
        for (const float oy : {0.f, 0.4f, 0.5f, 0.99f, 156.7f, 400.2f})
            for (const float kx : {0.95f, 1.0f, 1.2345f, 2.13f})
                for (const float ky : {0.97f, 1.0f, 1.5f, 2.0001f}) {
                    CAPTURE(ox); CAPTURE(oy); CAPTURE(kx); CAPTURE(ky);
                    const gl::Rect d = gl::kDefaultRect;
                    const gl::PixRect h = gl::holePixels(d, ox, oy, kx, ky, ox, oy);
                    const float bx0 = ox + d.x * kx, by0 = oy + d.y * ky, bx1 = ox + (d.x + d.w) * kx, by1 = oy + (d.y + d.h) * ky;
                    // hole in screen space, as ImGui builds it: Pos + whole-pixel offset, size whole pixels
                    const float hx0 = ox + static_cast<float>(h.x), hy0 = oy + static_cast<float>(h.y);
                    const float hx1 = hx0 + static_cast<float>(h.w), hy1 = hy0 + static_cast<float>(h.h);
                    CHECK(hx0 <= bx0); CHECK(hy0 <= by0); CHECK(hx1 >= bx1); CHECK(hy1 >= by1);
                    // the old truncating hole ended before the button's last pixel for some origins (1920x1080: Y 795 vs 795.6)
                    for (const float fx : {0.f, 0.5f, 1.f}) for (const float fy : {0.f, 0.5f, 1.f}) {
                        const float cx = bx0 + (bx1 - bx0) * fx, cy = by0 + (by1 - by0) * fy;
                        CHECK(cx >= hx0); CHECK(cx <= hx1); CHECK(cy >= hy0); CHECK(cy <= hy1);
                    }
                }
}

TEST_CASE("graphics layout/the old truncated hole missed DEFAULT's bottom edge at 1920x1080") {
    // 1920x1080: page unit ~1.8 px, window origin fractional; the old code passed ImVec2(hole.w * kx, hole.h * ky), which ImGui truncates.
    const float ky = 1.8f, oy = 156.7f * 1.0f;
    const gl::Rect d = gl::kDefaultRect;
    const float bottom = oy + (d.y + d.h) * ky;
    const int oldOff = static_cast<int>(d.y * ky), oldSize = static_cast<int>(d.h * ky);
    CHECK(oy + static_cast<float>(oldOff + oldSize) < bottom);   // RED reference: the old hole ended inside the button
    const gl::PixRect h = gl::holePixels(d, 0.f, oy, 1.f, ky, 0.f, oy);
    CHECK(oy + static_cast<float>(h.y + h.h) >= bottom);
}

TEST_CASE("graphics layout/without the input hole the tabs window swallows DEFAULT (the old tip)") {
    const gl::Rect win{0.f, 0.f, gl::kPageW, gl::panelHeight(false)};
    CHECK(gl::overlaps(win, gl::kDefaultRect));   // why inputHole exists
    const gl::Rect h = gl::inputHole(false);
    CHECK(h.x <= gl::kDefaultRect.x); CHECK(h.y <= gl::kDefaultRect.y);
    CHECK(h.x + h.w >= gl::kDefaultRect.x + gl::kDefaultRect.w); CHECK(h.y + h.h >= gl::kDefaultRect.y + gl::kDefaultRect.h);
}

TEST_CASE("graphics layout/the renderer's clamped font is what the fit check budgets (800x600 front end: ky 0.75)") {
    CHECK(gl::uiFontPx(9.2f, 0.75f) == 8);   // 6.9 px requested, FindUiFont clamps to 8
    CHECK(gl::uiFontPx(9.2f, 1.8f) == 16);
    for (const float ky : {0.75f, 0.8f, 1.0f, 1.2f, 1.8f, 2.0f, 2.13f})
        for (int page = 0; page < 4; ++page) {   // main, advanced, controls, accessibility
            const bool adv = page == 1, ctl = page == 2, acc = page == 3;
            CAPTURE(ky); CAPTURE(page);
            if (ctl) continue;   // CONTROLS scrolls inside its window at every size (the gamepad rows of 1557 alone are taller than the page)
            const float sc = gl::tabsSpacingScale(adv, ctl, acc, ky);
            CHECK(sc > 0.f);
            CHECK(gl::pagePixelsNeeded(adv, ctl, acc, ky, sc, sc < 1.f) <= gl::pageAvailPixels(adv || ctl || acc, ky));   // no scrolling in whole pixels
        }
    // The old model (font 9.2 * ky, no clamp) accepted 800x600 while the real rows need more: RED reference for the finding.
    CHECK(gl::pagePixelsNeeded(false, false, false, 0.75f, 1.f, false) > gl::pageAvailPixels(false, 0.75f));
    CHECK(gl::tabsSpacingScale(false, false, false, 0.75f) < 1.f);
    // 1920x1080 and 4096x2160 keep the approved look (no tightening).
    for (const float ky : {1.8f, 2.0f, 2.13f})
        CHECK(gl::tabsSpacingScale(false, false, false, ky) == 1.f);
}

TEST_CASE("graphics layout/small screens grow rows to readable pixels and keep 1080 unchanged") {
    CHECK(gl::smallScreenScale(1080.f, 1.8f) == 1.f);
    CHECK(gl::smallScreenScale(1440.f, 2.4f) == 1.f);
    const gl::Metrics small = gl::metricsFor(800.f, 1.2f);
    CHECK(gl::framePitch(small) * 1.2f >= 24.f);
    CHECK(gl::uiFontPx(small.font, 1.2f) >= 10);
    CHECK(gl::uiFontPx(small.font, 1.2f) + 2.f * small.framePadY * 1.2f >= 20.f);
    CHECK(gl::metricsFor(1080.f, 1.8f).font == gl::metrics().font);
    CHECK(gl::metricsFor(1440.f, 2.4f).spacingY == gl::metrics().spacingY);
    CHECK(gl::uiFontPx(gl::metricsFor(800.f, 0.75f).font, 0.75f) == gl::uiFontPx(small.font, 1.2f));
    CHECK(small.labelFrac <= 0.5f);
    CHECK(gl::columnWidth(gl::plan(false, false, false, 0)) * (1.f - small.labelFrac) >= gl::columnWidth(gl::plan(false, false, false, 0)) * 0.5f);
}

TEST_CASE("graphics layout/audio, gameplay and hotkeys pages: 27 px click areas, readable font, larger windows untouched (1567)") {
    CHECK(gl::unitsFor(gl::kClickPx, 1.2f) * 1.2f >= gl::kClickPx);
    CHECK(gl::unitsFor(gl::kClickPx, 1.6f) * 1.6f >= gl::kClickPx);
    const gl::IRect lowArrow = gl::growTo({73, 52, 11, 19}, 17, 23, -1), highArrow = gl::growTo({255, 52, 11, 19}, 17, 23, 1);
    CHECK((lowArrow.x + lowArrow.w == 84 && lowArrow.y == 50 && lowArrow.h == 23 && highArrow.x == 255 && highArrow.w == 17));   // grows away from the slider, around the middle
    CHECK(gl::growTo({10, 10, 40, 40}, 17, 23).x == 10);   // never shrinks
    CHECK(gl::pageFontPx(11, 1.2f, gl::smallScreenScale(800.f, 1.2f)) >= 20);
    CHECK(gl::pageFontPx(17, 1.2f, 2.f) == gl::pageFontPx(12, 1.2f, 2.f));   // the 14 / 17 unit fonts are capped at 12 units
    CHECK(gl::smallScreenScale(1080.f, 1.8f) == 1.f);
}

TEST_CASE("graphics layout/grown colour swatch ends before the next at kx 1.28") {
    const int w = gl::swatchWidth(16, gl::unitsFor(gl::kClickPx, 1.28f));
    CHECK(w > 16);
    CHECK(140 + w <= 159);
}

TEST_CASE("graphics layout/unit colours palette and CUSTOM COLOR panel stay inside the page (1578)") {
    CHECK(gl::unitColorsLayoutClear());
    const gl::IRect a = gl::swatchRect(0), b = gl::swatchRect(1), c = gl::swatchRect(gl::kSwatchCols), last = gl::swatchRect(31);
    CHECK(b.x - a.x == gl::kSwatchPitchX);
    CHECK(c.y - a.y == gl::kSwatchPitchY);
    CHECK(last.x + last.w == gl::kPaletteX + gl::kSwatchCols * gl::kSwatchW + (gl::kSwatchCols - 1) * gl::kSwatchGapX);
    const gl::Rect page{0.f, 0.f, gl::kPageW, gl::kOptionsPageH};
    CHECK(gl::insideRect(gl::kUnitColorsRegion, page));
    for (int i = 0; i < gl::kSwatchCols * gl::kSwatchRows; ++i)
        CHECK(gl::insideRect(gl::rectOf(gl::swatchRect(i)), gl::kUnitColorsRegion));
}

TEST_CASE("graphics layout/Custom Color rows grow with the text and the preset row yields to the page buttons") {
    CHECK(gl::colorRowGrow(12.5f * 1.34f, 1.34f) == 0.f);   // stock text: the rows keep their pitch
    const float ky = 1.34f, frame200 = gl::colorFramePx(12.f, 2.f, gl::metrics().framePadY, ky);   // 200% text at 1280x800: the atlas font times the Text size
    CHECK(frame200 > gl::colorFramePx(12.f, 1.f, gl::metrics().framePadY, ky) + 11.f);   // the multiplier reaches the frame the rows are measured against
    const float grow = gl::colorRowGrow(frame200, ky);
    CHECK(grow > 0.f);
    CHECK((frame200 + 1.5f * ky) / ky <= gl::kColorRowPitch + grow + 0.001f);   // a row no longer starts inside the one above
    // 800x600: five presets reach 414 px of a panel whose page buttons start near 274 px
    CHECK_FALSE(gl::presetRowFitsPageButtons(414.f, 500.f, 226.f, 4.f));
    CHECK(gl::presetRowFitsPageButtons(414.f, 800.f, 226.f, 4.f));
}

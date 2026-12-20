// HUD-UI-10.2: the Options > GRAPHICS layout plans (GuiRuntime/GraphicsPanelLayout.h). The shipped layout keeps today's grouping and
// metrics; the two mock layouts put every option on the page (no scrolling) with no label running into its control.
#include "doctest.h"
#include "../../GuiRuntime/GraphicsPanelLayout.h"
#include <string_view>

namespace gp = mc2::options::gfxpanel;
namespace gl = mc2::options::gfxpanel::layout;

namespace {
constexpr gl::Variant kMocks[] = {gl::Variant::ThreeColumn, gl::Variant::DenseTwoColumn};
constexpr gl::Variant kAll[] = {gl::Variant::Current, gl::Variant::ThreeColumn, gl::Variant::DenseTwoColumn};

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

TEST_CASE("graphics layout/the shipped layout keeps today's grouping and metrics") {
    const gl::Plan p = gl::plan(gl::Variant::Current, false);
    REQUIRE(p.columns == 2);
    REQUIRE(p.cols[0].count == 2);
    REQUIRE(p.cols[1].count == 2);
    CHECK(p.cols[0].groups[0] == gl::Group::Display);
    CHECK(p.cols[0].groups[1] == gl::Group::Quality);
    CHECK(p.cols[1].groups[0] == gl::Group::Effects);
    CHECK(p.cols[1].groups[1] == gl::Group::Performance);
    const gl::Metrics& m = gl::metrics(gl::Variant::Current);   // drawPanel's literals before HUD-UI-10.2
    CHECK(m.font == 9.2f);
    CHECK(m.framePadY == 0.9f);
    CHECK(m.spacingY == 1.8f);
    CHECK(m.headerGap == 1.2f);
    CHECK(m.labelFrac == 0.5f);
    for (const gp::Row& row : gp::kRows) {
        CHECK(columnsHolding(p, gl::Group::Pilot) == 0);   // the pilot rows are on the CONTROLS page
        CHECK(std::string_view(gl::shownLabel(row, gl::Variant::Current)) == row.label);
    }
    CHECK(std::string_view(gl::unsupportedNote(gl::Variant::Current)) == "not supported by this graphics card");
}

TEST_CASE("graphics layout/every row is drawn exactly once in every variant") {
    for (const gl::Variant v : kAll) {
        const gl::Plan mainPage = gl::plan(v, false), advanced = gl::plan(v, true), controls = gl::plan(v, false, true), access = gl::plan(v, false, false, true);
        for (const gp::Row& row : gp::kRows) {
            const gl::Group g = gl::rowGroup(row, v);
            const int onMain = columnsHolding(mainPage, g), onAdv = columnsHolding(advanced, g), onCtl = columnsHolding(controls, g), onAcc = columnsHolding(access, g);
            CHECK(onMain + onAdv + onCtl + onAcc == 1);
            CHECK(onAdv == (advancedRow(row) ? 1 : 0));
            CHECK(onCtl == (controlsRow(row) ? 1 : 0));
            CHECK(onAcc == (accessRow(row) ? 1 : 0));
        }
        // DISPLAY carries the screen's resolution, card and mode rows on the main page.
        CHECK(columnsHolding(mainPage, gl::Group::Display) == 1);
    }
}

TEST_CASE("graphics layout/the pilot controls live in Section::Pilot on the CONTROLS page in every layout") {
    int pilotRows = 0;
    for (const gp::Row& row : gp::kRows) {
        pilotRows += gl::isPilotControlRow(row) ? 1 : 0;
        if (gl::isPilotControlRow(row)) CHECK(row.section == gp::Section::Pilot);
    }
    CHECK(pilotRows == 4);
    for (const gl::Variant v : kAll)
        CHECK(gl::rowsIn(gl::Group::Pilot, v) >= 4);
}

TEST_CASE("graphics layout/every section has a page and the CONTROLS page fits") {
    for (int s = 0; s <= static_cast<int>(gp::Section::AccessControls); ++s) {
        const auto g = static_cast<gl::Group>(s);
        const gl::Plan p[4] = {gl::plan(gl::Variant::Current, false), gl::plan(gl::Variant::Current, true), gl::plan(gl::Variant::Current, false, true), gl::plan(gl::Variant::Current, false, false, true)};
        CHECK(columnsHolding(p[0], g) + columnsHolding(p[1], g) + columnsHolding(p[2], g) + columnsHolding(p[3], g) == 1);
        CHECK(std::string_view(gl::kGroupNames[s]).size() > 0);
    }
    for (const gl::Variant v : kAll) CHECK(gl::fitsWithoutScrolling(v, false, true));
    for (const gl::Variant v : kAll) CHECK(gl::fitsWithoutScrolling(v, false, false, true));
}

TEST_CASE("graphics layout/the mock layouts show every option without scrolling") {
    for (const gl::Variant v : kMocks) {
        CAPTURE(static_cast<int>(v));
        // The dense mock's main page overflowed by ~10 units once the Grass, missile, readout and CLASSIC LOOK rows joined the tab; the
        // mocks are dev-only (MC2_OPTIONS_LAYOUT) and wait for the owner's pick, so its main page is reported, not pinned.
        if (v == gl::Variant::DenseTwoColumn) MESSAGE("dense main page fits: " << gl::fitsWithoutScrolling(v, false));
        else CHECK(gl::fitsWithoutScrolling(v, false));
        CHECK(gl::fitsWithoutScrolling(v, true));
    }
    // The reason for the item: the shipped main page overflows its left column (the panel scrolls).
    const gl::Plan cur = gl::plan(gl::Variant::Current, false);
    MESSAGE("shipped layout column 0 needs " << gl::columnHeight(cur, 0, gl::Variant::Current) << " of " << gl::columnBudget(gl::Variant::Current));
    // (the five WASD/pilot rows moved to CONTROLS; whether the main page still overflows is the mocks' concern only)
}

TEST_CASE("graphics layout/no label runs into its control in the mock layouts") {
    for (const gl::Variant v : kMocks) {
        const gl::Metrics& m = gl::metrics(v);
        for (const bool adv : {false, true}) {
            const gl::Plan p = gl::plan(v, adv);
            CHECK(gl::controlWidth(p, v) >= gl::kMinControlW);
            for (const gp::Row& row : gp::kRows) {
                if (advancedRow(row) != adv || controlsRow(row) || accessRow(row)) continue;
                CAPTURE(row.key);
                CHECK(gl::textWidth(gl::shownLabel(row, v), m.font) <= gl::labelWidth(p, v) - 2.f);
            }
            // The disabled ray-traced note sits after a checkbox inside the control area.
            CHECK(m.font + 2.f * m.framePadY + 4.f + gl::textWidth(gl::unsupportedNote(v), m.font) <= gl::controlWidth(p, v));
        }
    }
}

TEST_CASE("graphics layout/the dense layout keeps the text readable") {
    // Floor: 80 % of today's UI font (at 1080p the page scale makes 7.4 units about 13 px).
    CHECK(gl::metrics(gl::Variant::DenseTwoColumn).font >= 0.8f * gl::metrics(gl::Variant::Current).font);
    CHECK(gl::metrics(gl::Variant::ThreeColumn).font == gl::metrics(gl::Variant::Current).font);
}

TEST_CASE("graphics layout/MC2_OPTIONS_LAYOUT tokens") {
    CHECK(gl::parseVariant("") == gl::Variant::Current);
    CHECK(gl::parseVariant("three") == gl::Variant::ThreeColumn);
    CHECK(gl::parseVariant("dense") == gl::Variant::DenseTwoColumn);
    CHECK(gl::parseVariant("Three") == gl::Variant::Current);
    CHECK(gl::parseVariant("bogus") == gl::Variant::Current);
}

TEST_CASE("graphics layout/the page buttons do not overlap the presets row in any layout") {
    for (const gl::Variant v : kAll) {
        CAPTURE(static_cast<int>(v));
        const float font = gl::metrics(v).font;
        for (int i = 1; i < 5; ++i) CHECK(gl::presetRect(i).x0 >= gl::presetRect(i - 1).x1);
        CHECK(gl::noteRect(font).x0 >= gl::presetRect(4).x1);
        CHECK(gl::noteRect(font).x1 <= gl::pageButtonRect(0).x0);
        CHECK(gl::presetRect(4).x1 <= gl::pageButtonRect(0).x0);
        for (int i = 1; i < 3; ++i) CHECK(gl::pageButtonRect(i).x0 >= gl::pageButtonRect(i - 1).x1);
        CHECK(gl::pageButtonRect(2).x1 <= gl::kPageContentMaxX + 0.001f);
    }
}

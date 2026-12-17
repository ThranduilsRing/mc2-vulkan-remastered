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
        CHECK(gl::rowGroup(row, gl::Variant::Current) != gl::Group::Pilot);
        CHECK(std::string_view(gl::shownLabel(row, gl::Variant::Current)) == row.label);
    }
    CHECK(std::string_view(gl::unsupportedNote(gl::Variant::Current)) == "not supported by this graphics card");
}

TEST_CASE("graphics layout/every row is drawn exactly once in every variant") {
    for (const gl::Variant v : kAll) {
        const gl::Plan mainPage = gl::plan(v, false), advanced = gl::plan(v, true);
        for (const gp::Row& row : gp::kRows) {
            const gl::Group g = gl::rowGroup(row, v);
            CHECK(columnsHolding(advancedRow(row) ? advanced : mainPage, g) == 1);
            CHECK(columnsHolding(advancedRow(row) ? mainPage : advanced, g) == 0);
        }
        // DISPLAY carries the screen's resolution, card and mode rows on the main page.
        CHECK(columnsHolding(mainPage, gl::Group::Display) == 1);
    }
}

TEST_CASE("graphics layout/the pilot controls split into PILOT only in the mock layouts") {
    int pilotRows = 0;
    for (const gp::Row& row : gp::kRows)
        pilotRows += gl::isPilotControlRow(row) ? 1 : 0;
    CHECK(pilotRows == 4);
    for (const gl::Variant v : kMocks)
        CHECK(gl::rowsIn(gl::Group::Pilot, v) == 4);
    CHECK(gl::rowsIn(gl::Group::Pilot, gl::Variant::Current) == 0);
}

TEST_CASE("graphics layout/the mock layouts show every option without scrolling") {
    for (const gl::Variant v : kMocks) {
        CAPTURE(static_cast<int>(v));
        CHECK(gl::fitsWithoutScrolling(v, false));
        CHECK(gl::fitsWithoutScrolling(v, true));
    }
    // The reason for the item: the shipped main page overflows its left column (the panel scrolls).
    const gl::Plan cur = gl::plan(gl::Variant::Current, false);
    MESSAGE("shipped layout column 0 needs " << gl::columnHeight(cur, 0, gl::Variant::Current) << " of " << gl::columnBudget(gl::Variant::Current));
    CHECK_FALSE(gl::fitsWithoutScrolling(gl::Variant::Current, false));
}

TEST_CASE("graphics layout/no label runs into its control in the mock layouts") {
    for (const gl::Variant v : kMocks) {
        const gl::Metrics& m = gl::metrics(v);
        for (const bool adv : {false, true}) {
            const gl::Plan p = gl::plan(v, adv);
            CHECK(gl::controlWidth(p, v) >= gl::kMinControlW);
            for (const gp::Row& row : gp::kRows) {
                if (advancedRow(row) != adv) continue;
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

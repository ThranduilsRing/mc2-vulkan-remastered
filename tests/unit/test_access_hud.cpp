// ACCESS-08 low-vision HUD: high-contrast cursor outline (RenderCore/CursorImage.h), thick selection and health bar size (mclib/access_hud.h).
#include "doctest.h"
#include "../../RenderCore/CursorImage.h"
#include "../../mclib/access_hud.h"
#include "../../GuiRuntime/GraphicsPanelModel.h"
#include <cstring>

namespace ma = mc2::access;
namespace gp = mc2::options::gfxpanel;
namespace mo = mc2::options;

TEST_CASE("access hud/cursor outline: white ring then black ring around solid pixels, original pixels kept, padding = 2 rings") {
    // 3x1 image: solid red, half-alpha green (kept, not solid), transparent.
    const std::vector<uint8_t> src = {255, 0, 0, 255,   0, 255, 0, 100,   0, 0, 0, 0};
    int ow = 0, oh = 0;
    const auto out = mc2::outlineCursor(src, 3, 1, 1, ow, oh);
    CHECK(mc2::cursorOutlinePad(1) == 2);
    REQUIRE(ow == 7);
    REQUIRE(oh == 5);
    const auto px = [&](int x, int y) { return &out[(static_cast<size_t>(y) * ow + x) * 4]; };
    CHECK(px(2, 2)[0] == 255); CHECK(px(2, 2)[1] == 0); CHECK(px(2, 2)[3] == 255);   // the red pixel, moved by the padding
    CHECK(px(3, 2)[1] == 255); CHECK(px(3, 2)[3] == 100);                            // the half-alpha pixel copied as is
    CHECK(px(1, 2)[0] == 255); CHECK(px(1, 2)[3] == 255);                            // ring 1 (left of red): white
    CHECK(px(1, 1)[0] == 255);                                                       // diagonal counts (Chebyshev)
    CHECK(px(0, 2)[0] == 0);   CHECK(px(0, 2)[3] == 255);                            // ring 2: black
    CHECK(px(4, 2)[0] == 0);   CHECK(px(4, 2)[3] == 255);                            // two right of red (past the half-alpha pixel): black
    CHECK(px(6, 2)[3] == 0);                                                         // beyond both rings: clear
    CHECK(px(2, 0)[0] == 0);   CHECK(px(2, 0)[3] == 255);                            // two above red: black
}

TEST_CASE("access hud/outline ring follows the cursor size, never below one pixel") {
    CHECK(mc2::cursorOutlineRing(1.0f) == 1);
    CHECK(mc2::cursorOutlineRing(1.5f) == 1);
    CHECK(mc2::cursorOutlineRing(2.0f) == 2);
    CHECK(mc2::cursorOutlineRing(3.0f) == 3);
    CHECK(mc2::cursorOutlineRing(0.0f) == 1);
}

TEST_CASE("access hud/defaults draw the stock HUD: one bracket pass, stock arms, 100% bars") {
    CHECK(ma::selectionPasses(false) == 1);
    CHECK(ma::selectionArmScale(false) == 1.0f);
    CHECK(ma::healthBarScale(0) == 1.0f);
    CHECK(ma::selectionPasses(true) == 3);
    CHECK(ma::selectionArmScale(true) > 1.0f);
    CHECK(ma::healthBarScale(1) == 1.5f);
    CHECK(ma::healthBarScale(2) == 2.0f);
    CHECK(ma::healthBarScale(3) == 1.0f);
    CHECK(ma::healthBarScale(-1) == 1.0f);
    const mo::RenderOptions d;
    CHECK_FALSE(d.cursorOutline);
    CHECK_FALSE(d.thickSelection);
    CHECK(d.healthBarSize == 0);
}

TEST_CASE("access hud/the three rows sit on the ACCESSIBILITY page VISUAL column") {
    for (const char* key : {"CursorOutline", "ThickSelection", "HealthBarSize"}) {
        const gp::Row* found = nullptr;
        for (const auto& row : gp::kRows) if (std::strcmp(row.key, key) == 0) found = &row;
        REQUIRE_MESSAGE(found != nullptr, key);
        CHECK(found->section == gp::Section::AccessVisual);
    }
}

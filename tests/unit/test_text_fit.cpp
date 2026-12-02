// gosRenderer::drawText bounded-region fit math (GameOS/gameos/text_fit.h).
#include "doctest.h"
#include "text_fit.h"

using mc2::textfit::fitLines;

TEST_CASE("text fit: bounded line widths keep their original scale")
{
    CHECK(mc2::textfit::fitWidth(100, 80) == 1.f);
    CHECK(mc2::textfit::fitWidth(100, 100) == 1.f);
    CHECK(mc2::textfit::fitWidth(100, 0) == 1.f);
}

TEST_CASE("text fit: an overwide word fits its region and alignment")
{
    const float scale = mc2::textfit::fitWidth(100, 250);
    CHECK(scale == doctest::Approx(0.4f));
    CHECK(250 * scale == doctest::Approx(100.f));
    CHECK((100 - 250 * scale) / 2 == doctest::Approx(0.f));
    CHECK(mc2::textfit::fitWidth(0, 250) == 0.f);
}

TEST_CASE("text fit: six-digit support RP line stays inside the panel")
{
    // The 1024- and 1920-family layouts share these panel-local X coordinates.
    constexpr int panelLeft = 5, textLeft = 9, panelRight = 211, inset = 2;
    constexpr int compactRpWidth = 196;
    constexpr int wideRpWidth = 230;
    CHECK(mc2::textfit::fitWidth(panelRight - inset - textLeft, compactRpWidth) == 1.f);

    const struct { int width, height; } displays[] = {
        {1920, 1080}, {2560, 1440}, {3840, 2160}, {2000, 1084}, {3440, 1440},
    };
    for (const auto& display : displays) {
        CAPTURE(display.width);
        CAPTURE(display.height);
        const float canvasWidth = std::min(static_cast<float>(display.width), display.height * (16.f / 9.f));
        const float scale = canvasWidth / 1920.f;
        const float offset = (display.width - canvasWidth) / 2.f;
        const float fit = mc2::textfit::fitWidth(panelRight - inset - textLeft, wideRpWidth);
        CHECK(offset + textLeft * scale >= offset + panelLeft * scale);
        CHECK(offset + (textLeft + wideRpWidth * fit) * scale <= offset + panelRight * scale);
    }
}

TEST_CASE("text fit: text that fits is unchanged")
{
    auto f = fitLines(3, 14, 60);
    CHECK(f.pitch == 14); CHECK(f.visibleLines == 3); CHECK_FALSE(f.ellipsize);
    f = fitLines(5, 14, 0);   // no usable region
    CHECK(f.pitch == 14); CHECK(f.visibleLines == 5); CHECK_FALSE(f.ellipsize);
    f = fitLines(1, 14, 5);
    CHECK(f.visibleLines == 1); CHECK_FALSE(f.ellipsize);
}

TEST_CASE("text fit: modest overflow tightens the pitch, never below 85%")
{
    auto f = fitLines(5, 14, 65);   // (65-14)/4 = pitch 12 >= floor 11
    CHECK(f.pitch == 12); CHECK(f.visibleLines == 5); CHECK_FALSE(f.ellipsize);
    CHECK((f.visibleLines - 1) * f.pitch + 14 <= 65);
    f = fitLines(5, 14, 58);        // five lines at floor pitch 11 fit exactly
    CHECK(f.pitch == 11); CHECK(f.visibleLines == 5); CHECK_FALSE(f.ellipsize);
    CHECK((f.visibleLines - 1) * f.pitch + 14 == 58);
    f = fitLines(5, 14, 55);        // five lines would occupy 58 pixels: drop one
    CHECK(f.pitch == 11); CHECK(f.visibleLines == 4); CHECK(f.ellipsize);
    CHECK((f.visibleLines - 1) * f.pitch + 14 <= 55);
}

TEST_CASE("text fit: hard overflow clips to the lines that fit and ellipsizes")
{
    const auto f = fitLines(5, 14, 40);   // floor pitch 11: (40-14)/11+1 = 3 lines
    CHECK(f.pitch == 11); CHECK(f.visibleLines == 3); CHECK(f.ellipsize);
    CHECK((f.visibleLines - 1) * f.pitch + 14 <= 40);
    const auto g = fitLines(4, 14, 14);   // exactly one line of room
    CHECK(g.visibleLines == 1); CHECK(g.ellipsize);
}

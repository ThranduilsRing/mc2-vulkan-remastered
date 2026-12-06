// UI-SCALE-1: the HUD scale transform and its inverse (draw and mouse hit-test share them).
#include "doctest.h"
#include "RenderCore/HudCanvasRemap.h"
#include "Gates/render_options.h"
#include <array>
#include <cmath>

namespace {
struct Screen { int dw, dh; };
// 16:9 box centred horizontally, like gos_ComputeHudCanvasBox.
void box(Screen s, int& bx, int& bw) {
    bw = (s.dh * 16) / 9;
    if (bw > s.dw) bw = s.dw;
    bx = (s.dw - bw) / 2;
}
constexpr std::array<Screen, 4> kScreens{{{1600, 1200}, {2560, 1440}, {3440, 1440}, {5120, 1440}}};
}

TEST_CASE("ui scale: option steps and the stored default") {
    CHECK(mc2::hudUiScaleFactor(1) == doctest::Approx(1.0f));
    CHECK(mc2::hudUiScaleFactor(0) == doctest::Approx(0.75f));
    CHECK(mc2::hudUiScaleFactor(2) == doctest::Approx(1.25f));
    CHECK(mc2::hudUiScaleFactor(3) == doctest::Approx(1.5f));
    CHECK(mc2::hudUiScaleFactor(9) == doctest::Approx(1.0f));
    CHECK(mc2::options::RenderOptions{}.uiScale == 1);   // an options.cfg without the key reads 100%
    CHECK(mc2::kHudBaseScale * mc2::hudUiScaleFactor(1) == doctest::Approx(0.92f));   // 100% is the shipped scale
}

TEST_CASE("ui scale: effective scale never takes the block past the screen width") {
    for (const auto s : kScreens) {
        int bx, bw; box(s, bx, bw);
        for (int step = 0; step < 4; ++step) {
            const float req = mc2::kHudBaseScale * mc2::hudUiScaleFactor(step);
            const float eff = mc2::hudFitScale(req, float(s.dw), float(bw));
            CHECK(eff * bw <= doctest::Approx(float(s.dw)).epsilon(1e-4));
            if (step <= 1) CHECK(eff == doctest::Approx(req));   // 75% and 100% are never clamped
        }
    }
}

TEST_CASE("ui scale: draw then inverse round-trips and hit points match draw points") {
    for (const auto s : kScreens) {
        int bx, bw; box(s, bx, bw);
        const float lw = 800.0f, dw = float(s.dw);
        for (int step = 0; step < 4; ++step) {
            const float eff = mc2::hudFitScale(mc2::kHudBaseScale * mc2::hudUiScaleFactor(step), dw, float(bw));
            // A button authored at x 436..562 of the 800-wide layout: band scale about bottom-centre, then canvas remap.
            for (const float ax : {436.0f, 499.0f, 562.0f}) {
                const float scaled = mc2::hudAnchorForward(ax, lw * 0.5f, eff);
                const float drawn = mc2::hudCanvasRemapX(scaled, lw, dw, float(bx), float(bw));
                const float back = mc2::hudAnchorInverse(mc2::hudCanvasUnmapX(drawn, lw, dw, float(bx), float(bw)), lw * 0.5f, eff);
                CHECK(back == doctest::Approx(ax).epsilon(1e-4));
            }
            const float sh = 600.0f;
            CHECK(mc2::hudRenderedBandTop(sh, eff) == doctest::Approx(sh - 0.4f * sh * eff));
        }
    }
}

TEST_CASE("ui scale: only a non-unit scale changes the HUD") {
    CHECK(mc2::hudScaleActive(0.92f));
    CHECK_FALSE(mc2::hudScaleActive(1.0f));
    CHECK(mc2::hudScaleActive(1.15f));
}

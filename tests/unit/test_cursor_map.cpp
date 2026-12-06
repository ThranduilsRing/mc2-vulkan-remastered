#include "doctest.h"
#include "RenderCore/CursorMap.h"
#include "RenderCore/CursorImage.h"
#include <array>
#include <cmath>
#include <memory>
#include <string>

namespace cursorReload {
namespace mc2 { using czstring = const char*; }
const char* artPath = "art/";
struct { int screenWidth = 1920; } Environment;
int loads = 0;
struct MouseCursorData { void destroy() {} void initCursors(const char*) { ++loads; } };
struct UserInput {
    std::unique_ptr<MouseCursorData> cursors;
    int mouseFrame = 0;
    void syncNativeCursor() {}
    void initMouseCursors(const char*);
};
#define ZoneScopedN(...)
#define gosASSERT(...) CHECK(__VA_ARGS__)
#include "cursor_reload.inc"
#undef gosASSERT
#undef ZoneScopedN
}
TEST_CASE("cursor reload: reuse same art, reload on size, path, name or reset") {
    using namespace cursorReload;
    loads = 0; UserInput input;
    input.initMouseCursors("cursors");
    for (int i = 0; i < 10; ++i) input.initMouseCursors("cursors");
    CHECK(loads == 1);
    Environment.screenWidth = 800; input.initMouseCursors("cursors"); CHECK(loads == 2);
    Environment.screenWidth = 640; input.initMouseCursors("cursors"); CHECK(loads == 2);
    artPath = "mods/"; input.initMouseCursors("cursors"); CHECK(loads == 3);
    input.initMouseCursors("other"); CHECK(loads == 4);
    input.cursors.reset(); input.initMouseCursors("other"); CHECK(loads == 5);
    Environment.screenWidth = 1920; artPath = "art/";
}

TEST_CASE("cursor size: factors, nearest enlarge keeps hard edges and the hotspot pixel") {
    CHECK(mc2::cursorScaleFactor(0) == 1.0f);
    CHECK(mc2::cursorScaleFactor(1) == 1.5f);
    CHECK(mc2::cursorScaleFactor(2) == 2.0f);
    CHECK(mc2::cursorScaleFactor(3) == 3.0f);
    CHECK(mc2::cursorScaleFactor(9) == 1.0f);
    // 2x2 image, one distinct pixel per cell; 3x enlarge: each source pixel becomes a 3x3 block, no new colours.
    const std::vector<uint8_t> src = {1,0,0,255, 2,0,0,255, 3,0,0,255, 4,0,0,255};
    const auto big = mc2::scaleCursorNearest(src, 2, 2, 6, 6);
    REQUIRE(big.size() == 6u * 6u * 4u);
    for (int y = 0; y < 6; ++y)
        for (int x = 0; x < 6; ++x)
            CHECK(big[(y * 6 + x) * 4] == 1 + (y / 3) * 2 + (x / 3));
    // Hotspot pixel (1,1) of the source scales to (3,3), the first pixel of its enlarged block.
    CHECK(big[(3 * 6 + 3) * 4] == 4);
}

TEST_CASE("cursor image: magenta becomes alpha zero and other pixels survive") {
    std::array<uint8_t, 20> pixels{255,0,255,255, 255,0,254,255, 20,30,40,128,
                                  255,0,255,0, 40,50,60,0};
    mc2::keyCursorPixels(pixels);
    CHECK(pixels == std::array<uint8_t,20>{0,0,0,0, 255,0,254,255, 20,30,40,128,
                                         0,0,0,0, 0,0,0,0});
}

TEST_CASE("cursor image: every stock and mod shape maps to its created cursor") {
    std::array<unsigned long, 512> counts{};
    counts.fill(1);
    counts[21] = 4;
    counts[43] = 0; // A nonanimated shape still has one image.
    mc2::CursorShapes<int> cursors;
    int created = 0;
    cursors.create(counts, [&](size_t shape, size_t frame) {
        ++created;
        return static_cast<int>(shape * 10 + frame + 1);
    });
    CHECK(created == 515);
    for (long shape = 0; shape < 512; ++shape)
        CHECK(cursors.get(shape, 0) == shape * 10 + 1);
    CHECK(cursors.get(21, 3) == 214);
    CHECK(cursors.get(21, 4) == 211);
    CHECK(cursors.get(-1, 0) == 0);
    CHECK(cursors.get(512, 0) == 0);
    cursors.create(counts, [](size_t, size_t) { return 0; });
    CHECK(cursors.get(21, 0) == 0); // Software fallback on creation failure.
}

TEST_CASE("cursor map: 800x600 menu centre maps to 4K centre") {
    const auto m = mc2::makeCursorMap(800, 600, 0, 0, 3840, 2160, 3840, 2160, 3840, 2160);
    CHECK(std::fabs(m.x(400) - 1920.0f) < 0.01f);
    CHECK(std::fabs(m.y(300) - 1080.0f) < 0.01f);
    CHECK(std::fabs(m.sx - 4.8f) < 0.001f);
    CHECK(std::fabs(m.sy - 3.6f) < 0.001f);
}

TEST_CASE("cursor map: identity when logical == display") {
    const auto m = mc2::makeCursorMap(1920, 1080, 0, 0, 1920, 1080, 1920, 1080, 1920, 1080);
    CHECK(m.x(123.0f) == doctest::Approx(123.0f));
    CHECK(m.y(456.0f) == doctest::Approx(456.0f));
    CHECK(m.sx == doctest::Approx(1.0f));
}

TEST_CASE("cursor map: letterboxed canvas and display != drawable") {
    // 4:3-ish window 2000x1500 hosting a 2000x1125 canvas at y=187; display is half the drawable.
    const auto m = mc2::makeCursorMap(800, 600, 0, 187, 2000, 1125, 2000, 1500, 1000, 750);
    CHECK(m.x(400) == doctest::Approx(500.0f));
    CHECK(m.y(300) == doctest::Approx((187 + 562.5f) * 0.5f));
}

TEST_CASE("cursor map: the drawn button centre and inside corners map to its authored rect") {
    for (const auto& box : std::array<std::array<int, 6>, 4>{{
        {800, 600, 0, 75, 800, 450},
        {1920, 1080, 0, 0, 1920, 1080},
        {3440, 1440, 440, 0, 2560, 1440},
        {800, 600, 0, 0, 800, 600},
    }}) {
        const auto [dw, dh, bx, by, bw, bh] = box;
        const auto draw = mc2::makeCursorMap(800, 600, bx, by, bw, bh, dw, dh, dw, dh);
        const auto input = mc2::makeCursorMap(1, 1, bx, by, bw, bh, dw, dh, dw, dh);
        for (const auto& point : std::array<std::array<int, 2>, 5>{{
            {499, 396}, {436, 368}, {562, 368}, {436, 425}, {562, 425},
        }}) {
            const auto [x, y] = point;
            CHECK(input.inverseX(draw.x(x)) * 800 == doctest::Approx(x));
            CHECK(input.inverseY(draw.y(y)) * 600 == doctest::Approx(y));
        }
    }
}

#include "RenderCore/EdgePanReach.h"
TEST_CASE("edge pan: strips of a window that hangs off its display are unreachable") {
    // 4096x2160 centred on a 3840x2160 display: 128 px off each side, none top/bottom.
    auto e = mc2::edgePanInsets(-128, 0, 4096, 2160, 0, 0, 3840, 2160);
    CHECK(e.left == doctest::Approx(128.0f));
    CHECK(e.right == doctest::Approx(128.0f));
    CHECK(e.top == doctest::Approx(0.0f));
    CHECK(e.bottom == doctest::Approx(0.0f));
    // The cursor stops at display x=0 = window x=128: that must count as the left edge zone.
    const float screenScrollLeft = 2.0f;
    CHECK(128.0f <= screenScrollLeft + e.left);
    // Fully on-screen window: no insets.
    e = mc2::edgePanInsets(100, 100, 1600, 900, 0, 0, 1920, 1080);
    CHECK(e.left + e.right + e.top + e.bottom == doctest::Approx(0.0f));
}
TEST_CASE("edge pan: an off-screen parked window has no unreachable strips") {
    const auto e = mc2::edgePanInsets(-32000, -32000, 4096, 2160, 0, 0, 3840, 2160);
    CHECK(e.left + e.right + e.top + e.bottom == doctest::Approx(0.0f));
}

// ---- visible area of the window + video panel corner anchor ----
namespace {
// HUD canvas box as gos_ComputeHudCanvasBox gives it: bottom, horizontally centred 16:9 block, full width when narrower.
struct Box { float x, y, w, h; };
Box hudBox(float w, float h) {
    float cw = h * 16.0f / 9.0f, ch = h;
    if (cw > w) { cw = w; ch = w * 9.0f / 16.0f; }
    return { std::floor((w - cw) * 0.5f), h - ch, cw, ch };
}
// Right edge of a panel authored 7 px inside the canvas right edge, after the corner shift, in surface pixels.
float panelRight(float surfW, float surfH, const mc2::VisibleFractions& v) {
    const Box b = hudBox(surfW, surfH);
    const auto s = mc2::videoPanelCornerShift(v, b.x, b.y, b.w, b.h, surfW, surfH);
    return b.x + b.w - 7.0f + s.fx * surfW;
}
}
TEST_CASE("visible rect: window fits the display") {
    const auto v = mc2::visibleWindowFractions(100, 50, 1600, 900, 0, 0, 1920, 1080);
    CHECK(v.left == doctest::Approx(0.0f)); CHECK(v.top == doctest::Approx(0.0f));
    CHECK(v.right == doctest::Approx(1.0f)); CHECK(v.bottom == doctest::Approx(1.0f));
}
TEST_CASE("visible rect: window wider than the display, centred") {
    const auto v = mc2::visibleWindowFractions(-128, 0, 4096, 2160, 0, 0, 3840, 2160);
    CHECK(v.left == doctest::Approx(128.0f / 4096)); CHECK(v.right == doctest::Approx(3968.0f / 4096));
    CHECK(v.top == doctest::Approx(0.0f)); CHECK(v.bottom == doctest::Approx(1.0f));
}
TEST_CASE("visible rect: window wider than the display, left aligned") {
    const auto v = mc2::visibleWindowFractions(0, 0, 4096, 2160, 0, 0, 3840, 2160);
    CHECK(v.left == doctest::Approx(0.0f)); CHECK(v.right == doctest::Approx(3840.0f / 4096));
}
TEST_CASE("visible rect: window partly on a second monitor sees only its own display part") {
    // Display A 0..3840: a 1920 wide window at x=3000 shows 840 px of itself.
    const auto v = mc2::visibleWindowFractions(3000, 100, 1920, 1000, 0, 0, 3840, 2160);
    CHECK(v.left == doctest::Approx(0.0f)); CHECK(v.right == doctest::Approx(840.0f / 1920));
    // Display B 3840..5760: the same kind of window starting at x=3600 shows its right 1680 px.
    const auto w = mc2::visibleWindowFractions(3600, 100, 1920, 1000, 3840, 0, 1920, 1080);
    CHECK(w.left == doctest::Approx(240.0f / 1920)); CHECK(w.right == doctest::Approx(1.0f));
}
TEST_CASE("video panel corner: fully visible windows put the panel at the screen corner") {
    const mc2::VisibleFractions full{ 0, 0, 1, 1 };
    CHECK(panelRight(1920, 1080, full) == doctest::Approx(1920.0f - 7.0f));
    CHECK(panelRight(3840, 2160, full) == doctest::Approx(3840.0f - 7.0f));
    // 4096x2160, all visible: the corner of the 4096 canvas, not the 3840 16:9 block.
    CHECK(panelRight(4096, 2160, full) == doctest::Approx(4096.0f - 7.0f));
    CHECK(panelRight(5120, 2160, full) == doctest::Approx(5120.0f - 7.0f));
    CHECK(panelRight(1080, 1920, full) == doctest::Approx(1080.0f - 7.0f));
    // Tall window: the 16:9 canvas sits at the bottom, the panel goes up to the top of the window.
    const Box b = hudBox(1080, 1920);
    const auto s = mc2::videoPanelCornerShift(full, b.x, b.y, b.w, b.h, 1080, 1920);
    CHECK(s.fy * 1920.0f == doctest::Approx(-b.y));
}
TEST_CASE("video panel corner: 4096x2160 on a 3840x2160 display") {
    const auto centred = mc2::visibleWindowFractions(-128, 0, 4096, 2160, 0, 0, 3840, 2160);
    CHECK(panelRight(4096, 2160, centred) == doctest::Approx(3968.0f - 7.0f));   // visible right edge is 3968
    const auto left = mc2::visibleWindowFractions(0, 0, 4096, 2160, 0, 0, 3840, 2160);
    CHECK(panelRight(4096, 2160, left) == doctest::Approx(3840.0f - 7.0f));
}

// ---- drag-select box vs the mission HUD canvas (ultrawide) ----
#include "RenderCore/HudCanvasRemap.h"
TEST_CASE("hud canvas: a full-space overlay keeps raw mouse pixels at 4:3, 16:9, 21:9, 32:9") {
    const float dims[][2] = { {1600, 1200}, {2560, 1440}, {3440, 1440}, {2560, 1080}, {3840, 1600}, {5120, 1440} };
    for (const auto& d : dims) {
        const Box b = hudBox(d[0], d[1]);
        const float mouseX = d[0] * 0.75f;
        // chrome (not exempt) follows the canvas; for wider-than-16:9 it moves left of the cursor
        const float chromeX = mc2::hudCanvasRemapX(mouseX, d[0], d[0], b.x, b.w);
        const bool wide = d[0] * 9.0f > d[1] * 16.0f * 1.001f;
        if (wide) CHECK(chromeX < mouseX - 1.0f); else CHECK(chromeX == doctest::Approx(mouseX));
        // an exempt call (the drag-select box) is not remapped at any aspect
        CHECK(mc2::hudCallStaysFullSpace(true, true, false));
        CHECK_FALSE(mc2::hudCallStaysFullSpace(true, false, false));
        CHECK(mc2::hudCallStaysFullSpace(false, false, true));
        CHECK_FALSE(mc2::hudCallStaysFullSpace(false, true, false)); // menu canvas remaps everything
    }
}

TEST_CASE("hud canvas: wider than 16:9 is centred, equal flanks, inside the surface") {
    const float dims[][2] = { {3440, 1440}, {2560, 1080}, {3840, 1600}, {5120, 1440}, {2560, 1440}, {1600, 1200} };
    for (const auto& d : dims) {
        const Box b = hudBox(d[0], d[1]);
        const float right = d[0] - (b.x + b.w);
        CHECK(std::fabs(right - b.x) <= 2.0f);   // the float canvas width of 3840x1600 is fractional; production uses ints
        CHECK(b.x >= 0.0f);
        CHECK(b.x + b.w <= d[0] + 0.01f);
    }
}

#include "doctest.h"
#include "Gates/gate_cold.h"
#include "RenderCore/CursorMap.h"
#include "RenderCore/CursorImage.h"
#include "RenderCore/HudCanvasRemap.h"
#include <array>
#include <cmath>
#include <memory>
#include <string>

namespace cursorReload {
namespace mc2 { using czstring = const char*; namespace gate = ::mc2::gate; }
const char* artPath = "art/";
struct { int screenWidth = 1920; } Environment;
int loads = 0;
bool hasFit = false, hasSheet = false, imported = false;
bool fileExists(std::string path) { return path.ends_with(".fit") ? hasFit : hasSheet; }
struct MouseCursorData { void destroy() {} void initCursors(const char*, bool mc1) { ++loads; imported = mc1; } };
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
    ::mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> stock("");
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
    {
        ::mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> campaign("mc1_campaign");
        hasFit = true; input.initMouseCursors("cursors"); CHECK_FALSE(imported);
        hasSheet = true; input.initMouseCursors("cursors"); CHECK(imported);
        input.initMouseCursors("cursors"); CHECK(loads == 7);
    }
    // A return to stock must drop the overrides even if the files are still present.
    input.initMouseCursors("cursors"); CHECK_FALSE(imported); CHECK(loads == 8);
    hasFit = hasSheet = false;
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
TEST_CASE("edge pan: staggered displays do not count the gap as visible") {
    const mc2::ReachRect side[2] = {{1000, 0, 920, 1080}, {1920, 0, 1000, 1080}};
    const mc2::ReachRect box = mc2::spannedDisplayRect(side, 2);
    CHECK((box.x == 1000 && box.w == 1920 && box.h == 1080));
    const mc2::ReachRect stag[2] = {{1000, 0, 920, 1080}, {1920, 540, 1000, 540}};
    const mc2::ReachRect big = mc2::spannedDisplayRect(stag, 2);
    CHECK((big.x == 1000 && big.w == 920 && big.h == 1080));
}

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
    const mc2::HudCanvasRect r = mc2::hudCanvasRect(static_cast<int>(w), static_cast<int>(h));
    return { static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.w), static_cast<float>(r.h) };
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

// ---- drag-select box vs the mission HUD canvas (ultrawide); calls the production canvas code ----
#include "RenderCore/HudCanvasRemap.h"
TEST_CASE("hud canvas: wider than 16:9 is centred and inside the surface; narrower fills the width") {
    const int dims[][2] = { {1600, 1200}, {1920, 1080}, {2560, 1440}, {3440, 1440}, {2560, 1080}, {3840, 1600}, {5120, 1440}, {3840, 1080} };
    for (const auto& d : dims) {
        const mc2::HudCanvasRect r = mc2::hudCanvasRect(d[0], d[1]);
        CHECK(r.x == (d[0] - r.w) / 2);   // reverting the origin to 0 fails here for every wide aspect
        CHECK(r.x >= 0);
        CHECK(r.x + r.w <= d[0]);
        CHECK(r.y == d[1] - r.h);
        if (d[0] * 9 > d[1] * 16) CHECK(r.x > 0); else CHECK(r.x == 0);
    }
}
TEST_CASE("hud canvas: forward then inverse maps a surface point back (4:3, 16:9, 21:9, 32:9)") {
    const int dims[][2] = { {1600, 1200}, {2560, 1440}, {3440, 1440}, {3840, 1080} };
    for (const auto& d : dims) {
        const mc2::HudCanvasRect r = mc2::hudCanvasRect(d[0], d[1]);
        const float dw = static_cast<float>(d[0]), dh = static_cast<float>(d[1]);
        const float lw = 800.0f, lh = 600.0f;   // logical space of the HUD batch
        for (float fx : { 0.0f, 0.25f, 0.5f, 0.9f, 1.0f }) {
            const float x = fx * lw, y = fx * lh;
            const float sx = mc2::hudCanvasRemap(x, lw, dw, static_cast<float>(r.x), static_cast<float>(r.w));
            const float sy = mc2::hudCanvasRemap(y, lh, dh, static_cast<float>(r.y), static_cast<float>(r.h));
            CHECK(mc2::hudCanvasInverse(sx, lw, dw, static_cast<float>(r.x), static_cast<float>(r.w)) == doctest::Approx(x).epsilon(1e-4));
            CHECK(mc2::hudCanvasInverse(sy, lh, dh, static_cast<float>(r.y), static_cast<float>(r.h)) == doctest::Approx(y).epsilon(1e-4));
        }
        // the canvas left/right edge lands on the box edges (centred): left edge of authored space at r.x px
        const float lx = mc2::hudCanvasRemap(0.0f, lw, dw, static_cast<float>(r.x), static_cast<float>(r.w)) * dw / lw;
        CHECK(lx == doctest::Approx(static_cast<float>(r.x)).epsilon(1e-4));
    }
}
TEST_CASE("hud canvas: a call is full-space when exempt or full-drawable; chrome follows the canvas") {
    CHECK(mc2::hudCallStaysFullSpace(true, true, false));      // drag-select box, cursor
    CHECK_FALSE(mc2::hudCallStaysFullSpace(true, false, false)); // HUD chrome
    CHECK(mc2::hudCallStaysFullSpace(false, false, true));
    CHECK_FALSE(mc2::hudCallStaysFullSpace(false, true, false)); // menu canvas remaps everything
}
TEST_CASE("hud canvas: a window wider than its display centres on the visible part") {
    // 4096x2160 surface on a 3840 display, window left-aligned: visible = 0 .. 3840/4096
    const float visR = 3840.0f / 4096.0f;
    const mc2::HudCanvasRect r = mc2::hudCanvasRect(4096, 2160, 0.0f, visR);
    CHECK(r.w == 3840);
    CHECK(r.x == 0);                                  // visible span is exactly the canvas
    CHECK(r.x + r.w <= 3840);                         // nothing hangs off the display
    // 21:9 visible span narrower than the surface: centred inside it, canvas stays fully visible
    const mc2::HudCanvasRect s = mc2::hudCanvasRect(5120, 1440, 0.0f, 3440.0f / 5120.0f);
    CHECK(s.x == (3440 - s.w) / 2);
    CHECK(s.x + s.w <= 3440);
    // a window centred on its display and wider than it: both sides clipped
    const mc2::HudCanvasRect c = mc2::hudCanvasRect(5120, 1440, 840.0f / 5120.0f, 4280.0f / 5120.0f);
    CHECK(c.x == 840 + (3440 - c.w) / 2);
    CHECK(c.x >= 840);
    CHECK(c.x + c.w <= 4280);
}

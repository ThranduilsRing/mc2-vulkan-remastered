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

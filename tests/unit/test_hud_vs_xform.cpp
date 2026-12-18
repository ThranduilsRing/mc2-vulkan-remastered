// SHADERIZE-05: the deferred HUD flush transform must equal the CPU vertex passes it replaces, bit for bit.
#include "doctest.h"
#include "GameOS/gameos/hud_vs_xform.h"
#include "RenderCore/HudCanvasRemap.h"
#include <bit>
#include <cstdint>

TEST_CASE("hud vs xform: deferred transform equals the sequential vertex passes bit for bit") {
    const float xs[] = {0.0f, 0.37f, 13.5f, 640.25f, 1919.9f, 3071.123f};
    const float ys[] = {0.0f, 0.91f, 77.7f, 540.5f, 1079.3f, 2159.99f};
    const float s = 0.92f, ax = 960.0f, ay = 1080.0f, fx = 0.7312f, fy = 0.9871f, lx = 211.37f, ly = 4.19f, ox = 33.3f, oy = 7.7f, iy = 0.4375f;
    for (uint32_t flags = 0; flags < 16; ++flags) {
        mc2::HudVsXform t;
        t.flags = flags; t.s = s; t.ax = ax; t.ay = ay; t.fx = fx; t.fy = fy; t.lx = lx; t.ly = ly; t.ox = ox; t.oy = oy; t.iy = iy;
        for (float x0 : xs) for (float y0 : ys) {
            float x = x0, y = y0;
            if (flags & mc2::HudVsXform::kScale) { x = mc2::hudAnchorForward(x, ax, s); y = mc2::hudAnchorForward(y, ay, s); }
            if (flags & mc2::HudVsXform::kCanvas) { x = x * fx + lx; y = y * fy + ly; }
            if (flags & mc2::HudVsXform::kPost) { x += ox; y += oy; }
            if (flags & mc2::HudVsXform::kInk) y += iy;
            CHECK(std::bit_cast<uint32_t>(mc2::hudXformX(t, x0)) == std::bit_cast<uint32_t>(x));
            CHECK(std::bit_cast<uint32_t>(mc2::hudXformY(t, y0)) == std::bit_cast<uint32_t>(y));
        }
    }
    const mc2::HudVsXform id;
    CHECK(id.identity());
    CHECK(mc2::hudXformX(id, 12.5f) == 12.5f);
}

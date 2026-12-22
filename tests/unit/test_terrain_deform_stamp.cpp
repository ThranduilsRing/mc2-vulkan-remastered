// MODDING-11.3: the impact-crater stamp for the visual height bake (GameOS/gameos/terrain_deform_stamp.h), ported from
// glsl-studies terrain/lib/11_impact_crater.glsl. Shape, compactness, scaling, band limit, grid layout and the toy's parser.
#include "doctest.h"

#include <cmath>
#include <limits>
#include <string_view>
#include <vector>

#include "../../GameOS/gameos/terrain_deform_stamp.h"

using namespace mc2deform;

namespace {

Crater crater(float radius, float depth, uint32_t seed = 0) {
    Crater c;
    c.radius = radius; c.depth = depth; c.seed = seed;
    return c;
}

struct Ring { float lo = 1e30f, hi = -1e30f, mean = 0.0f; };
Ring ring(const Crater& c, float r, float spacing) {
    Ring out;
    const int n = 720;
    for (int a = 0; a < n; ++a) {
        const float t = float(a) * 6.2831853f / float(n);
        const float o = offset(c, c.cx + r * c.radius * std::cos(t), c.cy + r * c.radius * std::sin(t), spacing);
        out.lo = std::min(out.lo, o); out.hi = std::max(out.hi, o); out.mean += o / float(n);
    }
    return out;
}

}  // namespace

TEST_CASE("terrain_deform_stamp: hash and noise follow the study") {
    // Hoskins hash13 on vec2 as the study writes it, in float like the GPU: references rounded to float after every operation
    // (the double-precision values drift by ~1e-3 from the fract amplifying rounding: 0.496627, 0.924439, 0.837821, 0.755808).
    CHECK(study::hash(0.0f, 0.0f) == 0.0f);
    CHECK(study::hash(1.0f, 0.0f) == doctest::Approx(0.49663543701171875).epsilon(1e-6));
    CHECK(study::hash(0.0f, 1.0f) == doctest::Approx(0.9244384765625).epsilon(1e-6));
    CHECK(study::hash(3.0f, -2.0f) == doctest::Approx(0.83837890625).epsilon(1e-6));
    CHECK(study::hash(-5.0f, 7.0f) == doctest::Approx(0.7568359375).epsilon(1e-6));
    // Value noise interpolates the lattice hashes and stays in [0, 1].
    CHECK(study::noise(3.0f, -2.0f) == doctest::Approx(study::hash(3.0f, -2.0f)));
    for (int i = 0; i < 400; ++i) {
        const float v = study::noise(float(i) * 0.37f - 40.0f, float(i) * -0.61f + 13.0f);
        CHECK(v >= 0.0f);
        CHECK(v <= 1.0f);
    }
    // Band limit: a cell of four or more samples is kept whole, two or fewer is gone, and a faded term sits at its mean.
    CHECK(study::keep(0.25f, 1.0f) == 1.0f);
    CHECK(study::keep(0.5f, 1.0f) == 0.0f);
    CHECK(study::keep(1.0f, 1.0f) == 0.0f);
    CHECK(study::noiseL(1.3f, 2.7f, 1.0f, 1.0f) == 0.5f);
    CHECK(study::noiseL(1.3f, 2.7f, 0.01f, 1.0f) == study::noise(1.3f, 2.7f));
}

TEST_CASE("terrain_deform_stamp: crater profile (floor, terraces, rim, apron)") {
    const Crater c = crater(640.0f, 180.0f);
    // Flat floor at -D; at bake spacing (32 wu) every faded grain term sits at its mean, so the floor is exactly flat.
    CHECK(offset(c, 0.0f, 0.0f, 32.0f) == doctest::Approx(-180.0f).epsilon(1e-4));
    for (float r : {0.05f, 0.1f, 0.2f}) {
        const Ring coarse = ring(c, r, 32.0f), fine = ring(c, r, 0.5f);
        CHECK(coarse.lo == doctest::Approx(-180.0f).epsilon(1e-3));
        CHECK(coarse.hi == doctest::Approx(-180.0f).epsilon(1e-3));
        CHECK(fine.lo >= -1.02f * 180.0f);   // fine sampling keeps the study's 1.4 m breccia grain
        CHECK(fine.hi <= -0.98f * 180.0f);
    }
    // The terraces climb the wall: the ring mean rises monotonically from the floor to the rim.
    float prev = -1e30f;
    for (float r = 0.3f; r <= 1.0f; r += 0.1f) {
        const float m = ring(c, r, 32.0f).mean;
        CHECK(m > prev);
        prev = m;
    }
    // The uplifted rim stands well above the old ground, but under the floor depth.
    const Ring rimRing = ring(c, 1.0f, 32.0f);
    CHECK(rimRing.mean > 0.3f * 180.0f);
    CHECK(rimRing.hi < 1.0f * 180.0f);
    CHECK(rimRing.lo > 0.0f);
    // The ejecta apron falls away outside the rim and is gone by r = 2.6 (the taper).
    float apronPrev = 1e30f;
    for (float r = 1.1f; r <= 2.5f; r += 0.2f) {
        const float m = ring(c, r, 32.0f).mean;
        CHECK(m < apronPrev);
        CHECK(m >= -0.01f * 180.0f);
        apronPrev = m;
    }
    const Ring edge = ring(c, 2.55f, 32.0f);
    CHECK(std::fabs(edge.hi) < 0.01f * 180.0f);
    CHECK(std::fabs(edge.lo) < 0.01f * 180.0f);
}

TEST_CASE("terrain_deform_stamp: compact, linear in amount and depth, scales with radius") {
    const Crater c = crater(400.0f, 100.0f);
    const float r = reach(c);
    CHECK(r == doctest::Approx(2.6f * 281.0f / 255.0f * 400.0f));
    for (int a = 0; a < 64; ++a) {
        const float t = float(a) * 0.0981748f;
        CHECK(offset(c, r * std::cos(t), r * std::sin(t), 32.0f) == 0.0f);
        CHECK(offset(c, 1.5f * r * std::cos(t), 1.5f * r * std::sin(t), 32.0f) == 0.0f);
    }
    Crater half = c, none = c, over = c, deep = c;
    half.amount = 0.5f; none.amount = 0.0f; over.amount = 3.0f; deep.depth = 200.0f;
    for (float x = -900.0f; x <= 900.0f; x += 37.0f) {
        const float y = 0.3f * x - 40.0f;
        const float full = offset(c, x, y, 32.0f);
        CHECK(offset(half, x, y, 32.0f) == doctest::Approx(0.5f * full).epsilon(1e-5));
        CHECK(offset(none, x, y, 32.0f) == 0.0f);
        CHECK(offset(over, x, y, 32.0f) == doctest::Approx(full).epsilon(1e-5));
        CHECK(offset(deep, x, y, 32.0f) == doctest::Approx(2.0f * full).epsilon(1e-5));
        // Twice the radius at twice the spacing is the same crater twice as wide (depth kept).
        const Crater wide = crater(800.0f, 100.0f);
        CHECK(offset(wide, 2.0f * x, 2.0f * y, 64.0f) == doctest::Approx(full).epsilon(1e-3).scale(100.0f));
    }
}

TEST_CASE("terrain_deform_stamp: seeds vary the rim, keep the floor") {
    const Crater a = crater(640.0f, 180.0f, 0), b = crater(640.0f, 180.0f, 7), a2 = crater(640.0f, 180.0f, 0);
    int differ = 0;
    for (int i = 0; i < 90; ++i) {
        const float t = float(i) * 0.0698132f, x = 640.0f * std::cos(t), y = 640.0f * std::sin(t);
        CHECK(offset(a, x, y, 32.0f) == offset(a2, x, y, 32.0f));   // deterministic
        if (std::fabs(offset(a, x, y, 32.0f) - offset(b, x, y, 32.0f)) > 1.0f) ++differ;
    }
    CHECK(differ > 30);
    CHECK(offset(b, 0.0f, 0.0f, 32.0f) == doctest::Approx(-180.0f).epsilon(1e-3));
    CHECK(ring(b, 1.0f, 32.0f).mean > 0.3f * 180.0f);
}

TEST_CASE("terrain_deform_stamp: grid stamp writes its rectangle only, rows run north to south") {
    const int side = 65;
    const float spacing = 32.0f, ox = -1024.0f, oy = 1024.0f;
    std::vector<float> grid(size_t(side) * side, 5.0f);
    Crater c = crater(180.0f, 60.0f);
    c.cx = 300.0f; c.cy = 200.0f;
    const Rect rc = stamp(grid.data(), side, ox, oy, spacing, c);
    REQUIRE_FALSE(rc.empty());
    int minI = -1, minJ = -1;
    float minV = 1e30f;
    for (int j = 0; j < side; ++j)
        for (int i = 0; i < side; ++i) {
            const float v = grid[size_t(j) * side + i];
            const bool inside = i >= rc.x0 && i <= rc.x1 && j >= rc.y0 && j <= rc.y1;
            if (!inside) CHECK(v == 5.0f);
            else CHECK(v == doctest::Approx(5.0f + offset(c, ox + i * spacing, oy - j * spacing, spacing)));
            if (v < minV) { minV = v; minI = i; minJ = j; }
        }
    // The floor sits under the crater centre: column (300 + 1024) / 32 = 41.4, row (1024 - 200) / 32 = 25.75.
    CHECK(std::abs(minI - 41) <= 1);
    CHECK(std::abs(minJ - 26) <= 1);
    CHECK(minV == doctest::Approx(5.0f - 60.0f).epsilon(0.02));
    // Every sample the crater changes is inside the rectangle (the rectangle covers the reach).
    const float rr = reach(c);
    CHECK(ox + rc.x0 * spacing <= c.cx - rr + spacing);
    CHECK(ox + rc.x1 * spacing >= std::min(c.cx + rr, ox + (side - 1) * spacing) - spacing);
    // Nothing to write: the grid is untouched.
    std::vector<float> flat(size_t(side) * side, 5.0f);
    Crater off = c;
    off.amount = 0.0f;
    CHECK(stamp(flat.data(), side, ox, oy, spacing, off).empty());
    for (float v : flat) CHECK(v == 5.0f);
    Crater away = c;
    away.cx = 9000.0f;
    CHECK(stamp(flat.data(), side, ox, oy, spacing, away).empty());
}

TEST_CASE("terrain_deform_stamp: fine bake from coarse uses the hi-res shader's triangles") {
    CHECK(fineSide(9) == 33);
    CHECK(fineSide(1) == 0);
    // A plane survives exactly.
    const int side = 3, V = fineSide(side);
    std::vector<float> coarse(side * side), fine(size_t(V) * V);
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) coarse[y * side + x] = 2.0f * x + 3.0f * y + 1.0f;
    fineFromCoarse(coarse.data(), side, fine.data());
    for (int fy = 0; fy < V; ++fy)
        for (int fx = 0; fx < V; ++fx)
            CHECK(fine[size_t(fy) * V + fx] == doctest::Approx(2.0f * fx / 4.0f + 3.0f * fy / 4.0f + 1.0f));
    // A twisted cell tells the split apart: h00 = 0, h10 = 2, h01 = 0, h11 = 4. Bilinear would give 1.875 at (.75, .25).
    const float twist[4] = {0.0f, 2.0f, 0.0f, 4.0f};
    std::vector<float> f2(25);
    fineFromCoarse(twist, 2, f2.data());
    CHECK(f2[1 * 5 + 3] == doctest::Approx(2.0f));   // u = .75, v = .25 (v < u): h00 + (h10 - h00) u + (h11 - h10) v
    CHECK(f2[3 * 5 + 1] == doctest::Approx(1.0f));   // u = .25, v = .75 (v >= u): h00 + (h11 - h01) u + (h01 - h00) v
    CHECK(f2[0] == 0.0f);
    CHECK(f2[4] == 2.0f);
    CHECK(f2[20] == 0.0f);
    CHECK(f2[24] == 4.0f);
}

TEST_CASE("terrain_deform_stamp: toy flag parser") {
    Crater c;
    REQUIRE(parseCrater("crater:100,-50,255").has_value());
    c = *parseCrater("crater:100,-50,255");
    CHECK(c.cx == 100.0f);
    CHECK(c.cy == -50.0f);
    CHECK(c.radius == 255.0f);
    CHECK(c.depth == doctest::Approx(72.0f));
    CHECK(c.seed == 0u);
    CHECK(c.amount == 1.0f);
    REQUIRE(parseCrater("crater:1,2,3,4,5").has_value());
    c = *parseCrater("crater:1,2,3,4,5");
    CHECK(c.depth == 4.0f);
    CHECK(c.seed == 5u);
    for (const char* bad : {"crater:1,2", "crater:1,2,0", "cone:1,2,3", "crater:1,2,3,", "crater:1,2,3,4,5,6", "crater:1,2,3,-1",
                            "crater:", "crater:a,b,c", "crater:1,2,3,4,-5", ""}) {
        CAPTURE(bad);
        CHECK_FALSE(parseCrater(bad).has_value());
    }
    CHECK_FALSE(parseCrater(std::string_view{}).has_value());
}

TEST_CASE("terrain_deform_stamp: parser rejects nonfinite, huge and inexact seed inputs; stamp survives huge coordinates") {
    Crater c;
    for (const char* bad : {"crater:nan,0,100", "crater:inf,0,100", "crater:0,0,inf", "crater:0,0,100,nan", "crater:1e30,0,100", "crater:0,0,1e30",
                            "crater:0,0,100,10,1.5", "crater:0,0,100,10,16777218", "crater:0,0,100,10,4294967296", "crater:0,0,100,10,inf",
                            "crater:0,0,100,10,nan", "crater:0,0,100,10,5,"}) {
        CAPTURE(bad);
        CHECK_FALSE(parseCrater(bad).has_value());
    }
    REQUIRE(parseCrater("crater:0,0,100,10,16777216").has_value());
    c = *parseCrater("crater:0,0,100,10,16777216");
    CHECK(c.seed == 16777216u);
    std::vector<float> grid(17 * 17, 0.0f);
    Crater far;
    far.cx = 1.0e30f; far.cy = -1.0e30f; far.radius = 100.0f; far.depth = 10.0f;
    CHECK(stamp(grid.data(), 17, 0.0f, 0.0f, 32.0f, far).empty());   // far off the grid: nothing written, no int overflow
    far.radius = 1.0e30f;
    CHECK_NOTHROW(stamp(grid.data(), 17, 0.0f, 0.0f, 32.0f, far));   // grid-covering reach clamps to the grid (no int overflow)
    far.cx = std::numeric_limits<float>::quiet_NaN(); far.radius = 100.0f;
    CHECK(stamp(grid.data(), 17, 0.0f, 0.0f, 32.0f, far).empty());
}

// tests/unit/test_beam_vfx.cpp
// Procedural laser beam: texture-name profile mapping, flag packing round trip, soft-cap geometry, thin-ribbon widening.
#include "doctest.h"
#include "../../GameOS/gameos/beam_vfx.h"

using namespace mc2::beam_vfx;

TEST_CASE("beam profile ids follow the stock sprites, mod sprites stay classic") {
    CHECK(profileForTexture("fx_laser01") == 1);
    CHECK(profileForTexture("FX_Laser02.tga") == 2);
    CHECK(profileForTexture("effects/fx_laser03") == 3);
    CHECK(profileForTexture("fx_laser04") == 4);
    CHECK(profileForTexture("fx_hpgbeam") == 0);
    CHECK(profileForTexture("fx_laser0") == 0);
    CHECK(profileForTexture(nullptr) == 0);
}

TEST_CASE("beam payload survives the blend word and vertex flags") {
    const uint32_t payload = packPayload(2, 3.25f, 28.0f, 1.0f);   // pulse laser: 28 units per period, phase 0.25
    const uint32_t flags = vertexFlags(blendWord(payload));
    CHECK((flags & kBeamFlag) != 0);
    CHECK(((flags >> 13) & 7u) == 2u);
    CHECK(((flags >> 16) & 255u) == 64u);
    CHECK((flags >> 24) == 28u);
    CHECK((blendWord(payload) & 255) == 5);
    CHECK(((packPayload(1, -0.5f, 100.0f, 15.0f) >> 3) & 255u) == 128u);   // negative scroll wraps to a positive phase
}

TEST_CASE("beam geometry: soft caps, tint gradient, indices in range") {
    float edge[2][2][2][3] = {};
    // Ribbon 0 horizontal, ribbon 1 vertical; start at x=0, end at x=100, half width 2.
    for (int r = 0; r < 2; ++r)
        for (int e = 0; e < 2; ++e)
            for (int s = 0; s < 2; ++s) {
                edge[r][e][s][0] = e ? 100.0f : 0.0f;
                edge[r][e][s][1 + r] = s ? 2.0f : -2.0f;
            }
    const float a[3] = {1, 1, 1}, b[3] = {1, 0, 0};
    Geometry g{};
    build(g, edge, a, b);
    CHECK(g.color[0][3] == 1.0f);
    CHECK(g.color[2][3] == 1.0f);
    CHECK(g.color[4][3] == 1.0f);
    CHECK(g.color[6][3] == 0.0f);
    CHECK(g.uv[2][0] == doctest::Approx(0.4f));     // the muzzle cap is a tenth of a beam width
    CHECK(g.uv[6][0] == doctest::Approx(100.0f));
    CHECK(g.color[6][1] == doctest::Approx(0.0f));  // end tint reached at the end
    CHECK(g.uv[1][1] > 0.99f);
    for (unsigned short i : g.index) CHECK(i < kVerts);
}

TEST_CASE("thin ribbons widen to the minimum and fade; wide ones are untouched") {
    // Orthographic: clip.x = render x * 0.01 (render x = -MC2 x), w = 1.
    float mvp[16] = {};
    mvp[0] = 0.01f; mvp[5] = 0.01f; mvp[10] = 1.0f; mvp[15] = 1.0f;
    float w0[3] = {10.0f, 0.0f, 0.0f}, w1[3] = {-10.0f, 0.0f, 0.0f};   // 0.2 clip = 192 px at 1920
    CHECK(clampSection(w0, w1, mvp, 1920, 1080, 6.0f) == 1.0f);
    float t0[3] = {0.1f, 0.0f, 0.0f}, t1[3] = {-0.1f, 0.0f, 0.0f};    // 0.002 clip = 1.92 px
    const float f = clampSection(t0, t1, mvp, 1920, 1080, 6.0f);
    CHECK(f == doctest::Approx(1.92f / 6.0f).epsilon(0.01));
    CHECK(t0[0] - t1[0] == doctest::Approx(0.2f * 6.0f / 1.92f).epsilon(0.01));
    float z0[3] = {0.0f, 0.0f, 0.0f}, z1[3] = {0.0f, 0.0f, 0.0f};      // edge-on: carried by the crossed ribbon
    CHECK(clampSection(z0, z1, mvp, 1920, 1080, 6.0f) == 0.0f);
}

#include "../../GameOS/gameos/ppc_arcs.h"

TEST_CASE("ppc arcs: indices in range, arcs deterministic per travelled slice, core fades at both ends") {
    using namespace mc2::ppc_arcs;
    const float head[3] = {100, 50, 20}, tail[3] = {60, 50, 20}, rgb[3] = {0.2f, 0.4f, 1.0f};
    static Mesh a, b;
    buildArcs(a, head, tail, 12, 140, 2, 20, 1u, rgb);
    buildArcs(b, head, tail, 12, 140, 2, 20, 1u, rgb);
    CHECK(a.numVerts == kArcVerts);
    CHECK(a.numIndices == kArcIndices);
    for (unsigned i = 0; i < a.numIndices; ++i) CHECK(a.index[i] < a.numVerts);
    for (unsigned i = 0; i < a.numVerts; ++i) CHECK(a.position[i][0] == b.position[i][0]);
    const float head2[3] = {101, 50, 20};   // same jitter slice (step 20): the arcs only translate, no re-roll
    static Mesh c;
    buildArcs(c, head2, tail, 12, 140, 2, 20, 1u, rgb);
    CHECK(c.position[5][1] == doctest::Approx(a.position[5][1]).epsilon(0.5));
    buildCore(c, head, tail, 16, 120, rgb);
    CHECK(c.numVerts == kCoreVerts);
    CHECK(c.color[0][3] == 0.0f);
    CHECK(c.color[2][3] == 1.0f);
    CHECK(c.color[4][3] == doctest::Approx(0.9f));
    CHECK(c.color[6][3] == 0.0f);   // trail end
    const float same[3] = {1, 2, 3};
    buildArcs(c, same, same, 1, 1, 1, 1, 0u, rgb);
    CHECK(c.numVerts == 0);   // degenerate bolt draws nothing
}

TEST_CASE("beam flecks: bounded, deterministic, slide along the beam, seamless at the phase wrap") {
    using namespace mc2::beam_vfx;
    float edge[2][2][2][3] = {};
    for (int r = 0; r < 2; ++r)
        for (int e = 0; e < 2; ++e)
            for (int sd = 0; sd < 2; ++sd) {
                edge[r][e][sd][0] = e ? 400.0f : 0.0f;
                edge[r][e][sd][1 + r] = (sd ? 1.0f : -1.0f);
            }
    const float rgb[3] = {1, 0.3f, 0.1f};
    static FleckMesh a, b, c;
    buildFlecks(a, edge, rgb, rgb, 0.25f, 5u);
    buildFlecks(b, edge, rgb, rgb, 0.25f, 5u);
    CHECK(a.numVerts > 0);
    CHECK(a.numVerts <= kFleckVerts);
    CHECK(a.numIndices <= kFleckIndices);
    for (unsigned i = 0; i < a.numIndices; ++i) CHECK(a.index[i] < a.numVerts);
    for (unsigned i = 0; i < a.numVerts; ++i) CHECK(a.position[i][0] == b.position[i][0]);
    buildFlecks(c, edge, rgb, rgb, 0.0f, 5u);
    float s0 = 0, s1 = 0;
    for (unsigned i = 0; i < a.numVerts; ++i) { s0 += a.position[i][0]; s1 += c.position[i][0]; }
    CHECK(s0 != doctest::Approx(s1));   // they moved
}

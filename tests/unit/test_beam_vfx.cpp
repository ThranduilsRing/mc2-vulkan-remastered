// tests/unit/test_beam_vfx.cpp
// Procedural laser beam: texture-name profile mapping, flag packing round trip, tube geometry and foreshortening, thin-ribbon widening.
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
    // Energy grain: one speck per tube radius, to the nearer power of two; none without a tube (PPC).
    CHECK(((packPayload(1, 0.0f, 10.0f, 1.0f, 1.0f) >> 19) & 3u) == 0u);    // 10 radii to a period: 16 cells
    CHECK(((packPayload(1, 0.0f, 20.0f, 1.0f, 1.0f) >> 19) & 3u) == 0u);    // 20: 16 cells (nearer than 32)
    CHECK(((packPayload(1, 0.0f, 40.0f, 1.0f, 1.0f) >> 19) & 3u) == 1u);    // 40: 32 cells
    CHECK(((packPayload(1, 0.0f, 128.0f, 1.0f, 0.5f) >> 19) & 3u) == 3u);   // 256 radii to a period: 128 cells (capped)
    CHECK(((packPayload(1, 0.0f, 1.0f, 1.0f, 1.0f) >> 19) & 3u) == 0u);     // never below 16
    CHECK(((packPayload(6, 0.0f, 0.0f, 0.0f) >> 19) & 3u) == 0u);
    CHECK(((vertexFlags(blendWord(packPayload(1, 0.0f, 40.0f, 1.0f, 1.0f))) >> 10) & 3u) == 1u);   // code rides flag bits 10..11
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

TEST_CASE("beam tube: four ribbons turned around the axis, tapered far end, each ribbon marked with its foreshortening") {
    using namespace mc2::beam_vfx;
    float edge[2][2][2][3] = {};
    for (int r = 0; r < 2; ++r)
        for (int e = 0; e < 2; ++e)
            for (int sd = 0; sd < 2; ++sd) {   // beam along +x, horizontal ribbon in y, vertical ribbon in z, half width 1
                edge[r][e][sd][0] = e ? 400.0f : 0.0f;
                edge[r][e][sd][1 + r] = (sd ? 1.0f : -1.0f);
            }
    const float a[3] = {1, 1, 1}, b[3] = {1, 0, 0};
    static Tube t;
    buildTube(t, edge, a, b, 3.0f);
    CHECK(t.numVerts == kTubeVerts);
    CHECK(t.numIndices == kTubeIndices);
    for (unsigned i = 0; i < t.numIndices; ++i) CHECK(t.index[i] < t.numVerts);
    CHECK(t.position[0][1] == doctest::Approx(-3.0f * kTubeSpan));
    CHECK(t.position[1][1] == doctest::Approx(3.0f * kTubeSpan));          // ribbon 0: horizontal, kTubeSpan radii half-wide
    CHECK(t.position[8][1] == doctest::Approx(-3.0f * kTubeSpan * 0.707107f));   // ribbon 1: turned 45 degrees around the axis
    CHECK(t.position[8][2] == doctest::Approx(-3.0f * kTubeSpan * 0.707107f));
    CHECK(t.position[16][1] == doctest::Approx(0.0f));
    CHECK(t.position[16][2] == doctest::Approx(-3.0f * kTubeSpan));   // ribbon 2: vertical
    CHECK(t.position[6][0] == doctest::Approx(400.0f));
    CHECK(t.position[6][1] == doctest::Approx(0.0f));
    CHECK(t.position[6][2] == doctest::Approx(0.0f));       // far end tapers to the axis
    CHECK(t.color[6][1] == doctest::Approx(0.0f));          // end tint reached at the end
    buildTube(t, edge, a, b, 0.0f);
    CHECK(t.numVerts == 0);                                // degenerate tube draws nothing
    buildTube(t, edge, a, b, 3.0f);
    float mvp[16] = {};   // viewed along z: clip = (0.01 x, 0.01 y, z); the horizontal ribbon is face-on, the vertical one edge-on
    mvp[0] = 0.01f; mvp[5] = 0.01f; mvp[10] = 1.0f; mvp[15] = 1.0f;
    float position[kTubeVerts * 3], foreshorten[kTubeVerts / 2];
    for (unsigned i = 0; i < kTubeVerts; ++i)
        for (int k = 0; k < 3; ++k) position[i * 3 + k] = t.position[i][k];
    std::fill_n(foreshorten, kTubeVerts / 2, 0.5f);
    tubeForeshorten(foreshorten, position, kTubeVerts, mvp, 1920, 1920);
    CHECK((position[4] - position[1]) * 9.6f == doctest::Approx(6.0f * kTubeSpan * 9.6f));   // wide enough on screen: not widened
    for (unsigned s = 0; s + 1 < kSections; ++s) {
        CHECK(foreshorten[s] == doctest::Approx(1.0f));                  // face-on: its projected width over its face-on width
        CHECK(foreshorten[kSections + s] == doctest::Approx(0.707107f)); // the two 45-degree ribbons
        CHECK(foreshorten[2 * kSections + s] == doctest::Approx(0.0f));  // edge-on
        CHECK(foreshorten[3 * kSections + s] == doctest::Approx(0.707107f));
    }
    CHECK(foreshorten[3] == doctest::Approx(1.0f));                    // the zero-width tip: face-on by convention
    // A distant beam: a cross-section under kMinTubePx face-on is widened about the axis to that width; the foreshortening is unchanged.
    mvp[0] = 0.0001f; mvp[5] = 0.0001f;   // the face-on half-width is now 3 * kTubeSpan * 0.096 = 0.75 px
    tubeForeshorten(foreshorten, position, kTubeVerts, mvp, 1920, 1920);
    const float pxPerUnit = 0.0001f * 0.5f * 1920.0f;
    for (unsigned s = 0; s + 1 < kSections; ++s) {
        CHECK((position[s * 6 + 4] - position[s * 6 + 1]) * pxPerUnit == doctest::Approx(kMinTubePx).epsilon(0.001));               // ribbon 0 (y): its full width
        CHECK((position[(kSections + s) * 6 + 5] - position[(kSections + s) * 6 + 2]) * pxPerUnit == doctest::Approx(kMinTubePx * 0.707107f).epsilon(0.01));   // ribbon 1 (45 degrees), z
        CHECK(position[s * 6 + 4] + position[s * 6 + 1] == doctest::Approx(0.0f));   // still centred on the axis
        CHECK(foreshorten[kSections + s] == doctest::Approx(0.707107f));
    }
}

TEST_CASE("beam flecks: bounded, deterministic, slide along the beam, one camera-facing quad per spark") {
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
    buildFlecks(a, edge, rgb, rgb, 0.25f, 5u, 2.0f);
    buildFlecks(b, edge, rgb, rgb, 0.25f, 5u, 2.0f);
    CHECK(a.numVerts > 0);
    CHECK(a.numVerts % 4 == 0);
    CHECK(a.numVerts <= kFleckVerts);
    CHECK(a.numIndices == a.numVerts / 4 * 6);
    for (unsigned i = 0; i < a.numIndices; ++i) CHECK(a.index[i] < a.numVerts);
    for (unsigned i = 0; i < a.numVerts; ++i) {
        CHECK(a.position[i][0] == b.position[i][0]);
        CHECK(a.position[i][0] == a.position[i ^ 1u][0]);   // a spark's four vertices share its centre
        CHECK(std::abs(a.uv[i][0]) >= 0.6f);                // signed corner x times the size factor
        CHECK(std::abs(a.uv[i][0]) <= 1.5f);
        CHECK(std::abs(a.uv[i][1]) >= 1.0f);                // signed corner y times 1 + distance from the muzzle / 256
        CHECK(std::abs(a.uv[i][1]) <= 1.0f + 400.0f / 256.0f);
        CHECK(a.position[i][0] >= 0.0f);
        CHECK(a.position[i][0] < 400.0f);
        CHECK(std::abs(a.position[i][1]) <= 2.5f);          // at most kFleckLat tube radii across the beam
    }
    buildFlecks(c, edge, rgb, rgb, 0.0f, 5u, 2.0f);
    float s0 = 0, s1 = 0;
    for (unsigned i = 0; i < a.numVerts; ++i) { s0 += a.position[i][0]; s1 += c.position[i][0]; }
    CHECK(s0 != doctest::Approx(s1));   // they moved
    const uint32_t flags = vertexFlags(blendWord(fleckPayload(2.4375f, 4u)));
    CHECK(((flags >> 13) & 7u) == 7u);
    CHECK(((flags >> 16) & 255u) == 39u);   // quad half-size in 1/16 world units
    CHECK(((flags >> 24) & 7u) == 4u);      // the beam's profile id
}

TEST_CASE("beam grains: one per radius along the beam, thinned and dimmed to the screen so they never stack") {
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
    buildFlecks(a, edge, rgb, rgb, 0.25f, 5u, 2.0f);
    CHECK(a.numVerts == 200u * 4u);   // 400 units at kFleckSpacing radii of 2
    float top = 0.0f;
    for (unsigned i = 0; i < a.numVerts; ++i) top = std::max(top, a.color[i][3]);
    float mvp[16] = {};   // viewed along z: clip = (0.01 x, 0.02 y, z): the beam is 3840 px long on 1920, a grain 32 px tall
    mvp[0] = 0.01f; mvp[5] = 0.02f; mvp[10] = 1.0f; mvp[15] = 1.0f;
    buildFlecks(b, edge, rgb, rgb, 0.25f, 5u, 2.0f, mvp, 1920.0f, 1080.0f);
    CHECK(b.numVerts == a.numVerts);
    float dim = 0.0f;
    for (unsigned i = 0; i < b.numVerts; ++i) dim = std::max(dim, b.color[i][3]);
    CHECK(dim < top);   // grains 19 px apart and 32 px wide lose the overlapping share
    mvp[0] = 0.0001f; mvp[5] = 0.0001f;   // the same beam 38 px long: one grain per kFleckSpacingPx, never fewer than 16
    buildFlecks(c, edge, rgb, rgb, 0.25f, 5u, 2.0f, mvp, 1920.0f, 1080.0f);
    CHECK(c.numVerts == 16u * 4u);
}

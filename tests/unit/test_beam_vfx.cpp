// tests/unit/test_beam_vfx.cpp
// Procedural laser beam: texture-name profile mapping, flag packing round trip, tube geometry and foreshortening, thin-ribbon widening.
#include "doctest.h"
#include "../../GameOS/gameos/beam_vfx.h"
#include "../../GameOS/gameos/vfx_tube_soa.h"

using namespace mc2::beam_vfx;

TEST_CASE("beam profile ids follow the stock sprites, mod sprites stay classic") {
    CHECK(profileForTexture("fx_laser01") == 1);
    CHECK(profileForTexture("FX_Laser02.tga") == 2);
    CHECK(profileForTexture("fx_laser01.custom") == 0);
    CHECK(profileForTexture("fx_laser01.custom.tga") == 0);
    CHECK(profileForTexture("effects/fx_laser03") == 3);
    CHECK(profileForTexture("fx_laser04") == 4);
    CHECK(profileForTexture("fx_hpgbeam") == 0);
    CHECK(profileForTexture("fx_laser0") == 0);
    CHECK(profileForTexture(std::string_view()) == 0);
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
    // The seed rides payload bits 19..20 and flag bits 10..11; a wider seed is cut to two bits.
    CHECK(((packPayload(1, 0.0f, 100.0f, 15.0f, 2u) >> 19) & 3u) == 2u);
    CHECK(((packPayload(1, 0.0f, 100.0f, 15.0f, 7u) >> 19) & 3u) == 3u);
    CHECK(((packPayload(6, 0.0f, 0.0f, 0.0f) >> 19) & 3u) == 0u);   // PPC: no seed
    CHECK(((vertexFlags(blendWord(packPayload(1, 0.0f, 40.0f, 1.0f, 2u))) >> 10) & 3u) == 2u);
    CHECK((vertexFlags(blendWord(packPayload(1, 0.0f, 40.0f, 1.0f, 2u))) & 15u) == 0u);   // the seed never leaks into the low flag bits
}

TEST_CASE("beam seed: two bits from the muzzle position, stable for a muzzle that moves within its cell") {
    const float a[3] = {100.0f, 2400.0f, 520.0f}, b[3] = {101.9f, 2400.4f, 521.4f}, c[3] = {-800.0f, 2480.0f, 527.0f};
    CHECK(beamSeed(a) == beamSeed(b));
    CHECK(beamSeed(a) < 4u);
    unsigned seen = 0u;
    CHECK(beamSeed(c) < 4u);
    for (uint32_t i = 0; i < 400u; ++i) { const float p[3] = {100.0f + 2.0f * static_cast<float>(i), 2400.0f, 520.0f}; seen |= 1u << beamSeed(p); }
    CHECK(seen == 15u);   // all four slices occur along a row of muzzles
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
#include "../../mclib/math/glm_config.h"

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
    CHECK(c.color[2 * kBodySteps + 2][3] == doctest::Approx(0.9f));
    CHECK(c.color[2 * kCoreSections - 2][3] == 0.0f);   // trail end
    const float same[3] = {1, 2, 3};
    buildArcs(c, same, same, 1, 1, 1, 1, 0u, rgb);
    CHECK(c.numVerts == 0);   // degenerate bolt draws nothing
}

TEST_CASE("ppc arcs: the width of an arc on screen is limited near the eye") {
    using namespace mc2::ppc_arcs;
    const float rgb[3] = {0.2f, 0.4f, 1.0f}, eye[3] = {0, 0, 0};
    static Mesh m;
    for (float dist : {3.0f, 10.0f, 40.0f, 400.0f}) {
        const float head[3] = {dist + 20, 0, 0}, tail[3] = {dist, 0, 0};   // the stock bolt flying away from the eye
        buildArcs(m, head, tail, 1.3f, 44, 1, 6, 1u, rgb, eye);
        REQUIRE(m.numVerts == kArcVerts);
        for (unsigned i = 0; i < m.numVerts; i += 2) {
            float w = 0, mid[3];
            for (int a = 0; a < 3; ++a) { w += (m.position[i + 1][a] - m.position[i][a]) * (m.position[i + 1][a] - m.position[i][a]); mid[a] = 0.5f * (m.position[i][a] + m.position[i + 1][a]); }
            const float d = std::sqrt(mid[0] * mid[0] + mid[1] * mid[1] + mid[2] * mid[2]);
            CHECK(std::sqrt(w) <= kMaxArcAngle * d * 1.5f + 1e-4f);   // the spiral offset moves a point off the axis by at most its own (also scaled) radius
        }
    }
}

TEST_CASE("ppc bolt: the core keeps its limit past the eye, the flash shrinks near it, from 15 m on nothing changes") {
    using namespace mc2::ppc_arcs;
    const float rgb[3] = {0.2f, 0.4f, 1.0f}, gun[3] = {0, 0, 0}, head[3] = {60, 0, 0}, tail[3] = {40, 0, 0};   // the stock 20 unit bolt
    static Mesh core, arcs, core0, arcs0;
    const float near_[3] = {25, 6, 4}, far_[3] = {30, 75, 0};
    buildBolt(core, arcs, head, tail, gun, rgb, near_);
    REQUIRE(core.numVerts == kCoreVerts);
    for (unsigned i = 0; i < core.numVerts; i += 2) {
        const glm::vec3 a(core.position[i][0], core.position[i][1], core.position[i][2]), b(core.position[i + 1][0], core.position[i + 1][1], core.position[i + 1][2]);
        CHECK(glm::length(b - a) <= kMaxCoreAngle * glm::length(0.5f * (a + b) - glm::vec3(near_[0], near_[1], near_[2])) + 1e-4f);
    }
    buildBolt(core, arcs, head, tail, gun, rgb, far_);
    buildBolt(core0, arcs0, head, tail, gun, rgb);
    for (unsigned i = 0; i < kCoreVerts; ++i) for (int a = 0; a < 3; ++a) CHECK(core.position[i][a] == core0.position[i][a]);
    bool same = true;
    for (unsigned i = 0; i < kArcVerts; ++i) for (int a = 0; a < 3; ++a) same = same && arcs.position[i][a] == arcs0.position[i][a];
    CHECK(same);
    const float longHead[3] = {100, 0, 0};   // a mod's 100 unit bolt
    buildBolt(core, arcs, longHead, gun, gun, rgb, far_);
    buildBolt(core0, arcs0, longHead, gun, gun, rgb);
    for (unsigned i = 0; i < kCoreVerts; ++i) CHECK(core.position[i][2] == core0.position[i][2]);
    CHECK(flashScale(near_, near_) == 0.0f);
    CHECK(flashScale(far_, head) == 1.0f);
    const float eye15[3] = {15, 0, 0};
    CHECK(flashScale(eye15, gun) == doctest::Approx(0.2f));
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

TEST_CASE("SHADERIZE-01 tube ribbon flags and op equal the CPU repack's per-vertex word") {
    for (int blend = 0; blend < 4096 * 4; ++blend) {
        for (int untextured = 0; untextured < 2; ++untextured) {
            const unsigned mode = static_cast<unsigned>(blend) & 255u;
            const bool beam = (blend & kBeamBlendBit) != 0;
            uint32_t old;   // gos_particle_bridge_tube.cpp appendRibbon before the SoA path
            if (beam) old = VfxGeometryTube | VfxGeometryUntextured | 512u | vertexFlags(blend);
            else old = VfxGeometryTube | (mode == 2 ? VfxGeometryOneOne : 0u) | ((blend & 256) != 0 ? 16u : 0u) |
                       (mode == 4 || mode == 5 ? 512u : 0u) | (mode == 3 ? 1024u : 0u) | (untextured ? VfxGeometryUntextured : 0u) |
                       ((blend & (2048 | 512)) == 2048 ? 2048u : 0u);
            REQUIRE(mc2vfx::tubeRibbonFlags(blend, untextured != 0) == old);
        }
    }
    const int laser = kBeamBlendBit | (1 << 10), ppc = kBeamBlendBit | (6 << 10);
    CHECK(mc2vfx::tubeRibbonOp(laser, 32) == VfxTubeOpLaserTube);
    CHECK(mc2vfx::tubeRibbonOp(ppc, 32) == VfxTubeOpPpcClamp);
    CHECK(mc2vfx::tubeRibbonOp(laser, 31) == VfxTubeOpPlain);   // odd-count beam passes through
    CHECK(mc2vfx::tubeRibbonOp(2, 32) == VfxTubeOpPlain);       // non-beam
}

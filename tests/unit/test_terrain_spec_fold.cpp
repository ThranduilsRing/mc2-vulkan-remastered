// PERF-54 B F2: exact per-frame fold of the main-view terrain spec key (terrain_spec_fold.h). Offline, game-free.
// RED (production path): an ELIGIBLE frame (no drawn patch near cement or the shore) must select the key with useCement /
// shorelineOn / shorelineHasMask zeroed; on base there is no fold and the key keeps them. Unsafe-fold mutations are separate cases:
// a frame with one cement patch or one shoreline patch must NOT fold that feature, and unknown data never folds.
#include "doctest.h"
#include "../../GameOS/gameos/terrain_spec_fold.h"
#include "../../GameOS/gameos/vulkan_terrain_spec_key.h"
#include "../../RenderCore/gpu_abi/GpuTerrainFrameUBO.h"
#include <vector>

using namespace mc2::terrain;

namespace {
constexpr int32_t kSide = 33;  // 32 cells per edge
constexpr float kWater = 0.0f;

struct Fixture {
    std::vector<uint32_t> cement = std::vector<uint32_t>(kSide * kSide, 0u);
    std::vector<float> height = std::vector<float>(kSide * kSide, 2000.0f);  // far above the water everywhere
    SpecFoldMap map() const { return buildSpecFoldMap(kSide, cement.data(), cement.size(), height.data(), height.size(), nullptr, 0); }
};

TerrainFrameUBO shippingUbo() {
    TerrainFrameUBO u{};
    u.colormapReady = u.detailReady = 2;
    u.useCement = u.useTransitionMask = u.lightingEnabled = u.enableShadows = u.detailEnabled = 1;
    u.shorelineOn = 2; u.shorelineHasMask = 1; u.shorelineWaterElev = kWater;
    u.concreteDetail = 3;
    return u;
}

FoldPatch patchAt(int32_t x, int32_t y, int32_t q = 4) { return {x, y, x + q, y + q, 1, 0, 0.0f}; }
float affected() { return shoreAffectedHeight(16.0f, 5.0f, 4.0f); }  // the shipping wet/foam/jitter defaults

// The production order run.cpp uses: flags over the drawn patches -> chooseFold -> key over the folded key inputs.
TerrainSpecKey mainKey(const SpecFoldMap& m, const std::vector<FoldPatch>& drawn, bool gateOn, const TerrainFrameUBO& u) {
    const auto choice = chooseFold(foldFlagsForFrame(m, drawn, u.shorelineWaterElev, affected()), gateOn, true);
    return terrainSpecKey(foldedKeyInputs(u, choice), false);
}
}  // namespace

TEST_CASE("terrain_spec_fold/an eligible frame selects the zeroed cement and shoreline constants") {
    Fixture fx;
    const auto u = shippingUbo();
    const auto key = mainKey(fx.map(), {patchAt(2, 2), patchAt(20, 20)}, true, u);
    const auto v = key.values();
    CHECK(v[1] == 0);   // useCement
    CHECK(v[10] == 0);  // shorelineOn
    CHECK(v[11] == 0);  // shorelineHasMask
    auto expect = u; expect.useCement = 0; expect.shorelineOn = 0; expect.shorelineHasMask = 0;
    CHECK(key == terrainSpecKey(expect, false));
    CHECK(key != terrainSpecKey(u, false));
}

TEST_CASE("terrain_spec_fold/gate off, reflection view and an empty frame never fold") {
    Fixture fx;
    const auto u = shippingUbo();
    CHECK(mainKey(fx.map(), {patchAt(2, 2)}, false, u) == terrainSpecKey(u, false));
    const auto flags = foldFlagsForFrame(fx.map(), std::vector<FoldPatch>{patchAt(2, 2)}, kWater, affected());
    CHECK_FALSE(chooseFold(flags, true, false).any());
    CHECK_FALSE(chooseFold(FrameFoldFlags{}, true, true).any());
}

TEST_CASE("terrain_spec_fold/one drawn cement patch keeps cement (mutation: always fold)") {
    Fixture fx;
    fx.cement[22 + 22 * kSide] = 0x80000001u;  // inside the second patch
    const auto key = mainKey(fx.map(), {patchAt(2, 2), patchAt(20, 20)}, true, shippingUbo());
    CHECK(key.values()[1] == 1);
    CHECK(key.values()[10] == 0);  // the shoreline still folds independently
}

TEST_CASE("terrain_spec_fold/a cement word just outside the patch still blocks (neighbour / diagonal reads)") {
    Fixture fx;
    fx.cement[7 + 7 * kSide] = 0x80000001u;  // patch (2,2)-(6,6): diagonal neighbour of the corner vertex
    CHECK(patchMayReadCement(fx.map(), patchAt(2, 2)));
    Fixture far;
    far.cement[30 + 30 * kSide] = 0x80000001u;
    CHECK_FALSE(patchMayReadCement(far.map(), patchAt(2, 2)));
}

TEST_CASE("terrain_spec_fold/one drawn shoreline patch keeps the shoreline (mutation: always fold)") {
    Fixture fx;
    for (int y = 20; y <= 24; ++y)
        for (int x = 20; x <= 24; ++x) fx.height[x + y * kSide] = kWater + 5.0f;  // a beach
    const auto key = mainKey(fx.map(), {patchAt(2, 2), patchAt(20, 20)}, true, shippingUbo());
    CHECK(key.values()[10] == 2);
    CHECK(key.values()[11] == 1);
    CHECK(key.values()[1] == 0);   // cement still folds
}

TEST_CASE("terrain_spec_fold/the coast-dry mottle band keeps high flat ground near water") {
    // horiz >= aboveW * 4/3 where the mottle is non-zero, GM_COAST_DRY_WU = 400: ground 250 wu above the water can still be mottled.
    Fixture fx;
    for (auto& h : fx.height) h = kWater + 250.0f;
    CHECK(patchMayReadShore(fx.map(), patchAt(2, 2), kWater, affected()));
    for (auto& h : fx.height) h = kWater + 400.0f;
    CHECK_FALSE(patchMayReadShore(fx.map(), patchAt(2, 2), kWater, affected()));
}

TEST_CASE("terrain_spec_fold/skirts pull the patch down toward the water") {
    Fixture fx;
    for (auto& h : fx.height) h = kWater + 400.0f;
    auto p = patchAt(2, 2);
    CHECK_FALSE(patchMayReadShore(fx.map(), p, kWater, affected()));
    p.skirtDepth = 200.0f;
    CHECK(patchMayReadShore(fx.map(), p, kWater, affected()));
}

TEST_CASE("terrain_spec_fold/unknown data never folds") {
    Fixture fx;
    const auto none = buildSpecFoldMap(kSide, nullptr, 0, nullptr, 0, nullptr, 0);
    CHECK(patchMayReadCement(none, patchAt(2, 2)));
    CHECK(patchMayReadShore(none, patchAt(2, 2), kWater, affected()));
    // A cement buffer that is not whole planes, a NaN height and a displaced patch without the visual bake.
    const auto odd = buildSpecFoldMap(kSide, fx.cement.data(), fx.cement.size() - 1, fx.height.data(), fx.height.size(), nullptr, 0);
    CHECK(patchMayReadCement(odd, patchAt(2, 2)));
    fx.height[3 + 3 * kSide] = std::numeric_limits<float>::quiet_NaN();
    CHECK(patchMayReadShore(fx.map(), patchAt(2, 2), kWater, affected()));
    Fixture disp;
    auto p = patchAt(2, 2); p.visualMode = 2;
    CHECK(patchMayReadShore(disp.map(), p, kWater, affected()));
    CHECK(patchMayReadShore(disp.map(), patchAt(2, 2), std::numeric_limits<float>::quiet_NaN(), affected()));
}

TEST_CASE("terrain_spec_fold/the visual bake can lower a displaced patch into the shore band") {
    Fixture fx;
    for (auto& h : fx.height) h = kWater + 400.0f;
    const int32_t vside = (kSide - 1) * 4 + 1;
    std::vector<float> visual(static_cast<size_t>(vside) * vside, kWater + 400.0f);
    visual[10 + 10 * vside] = kWater + 2.0f;  // vertex (2.5, 2.5): inside patch (2,2)-(6,6)
    const auto m = buildSpecFoldMap(kSide, fx.cement.data(), fx.cement.size(), fx.height.data(), fx.height.size(), visual.data(), vside);
    REQUIRE(m.visualKnown);
    auto p = patchAt(2, 2); p.visualMode = 2;
    CHECK(patchMayReadShore(m, p, kWater, affected()));
}

TEST_CASE("terrain_spec_fold/census counts every drawn patch") {
    Fixture fx;
    fx.cement[3 + 3 * kSide] = 0x80000001u;
    for (int y = 20; y <= 24; ++y)
        for (int x = 20; x <= 24; ++x) fx.height[x + y * kSide] = kWater + 1.0f;
    const auto f = foldFlagsForFrame(fx.map(), std::vector<FoldPatch>{patchAt(2, 2), patchAt(20, 20), patchAt(12, 2)}, kWater, affected());
    CHECK(f.patches == 3);
    CHECK(f.cementPatches == 1);
    CHECK(f.shorePatches == 1);
}

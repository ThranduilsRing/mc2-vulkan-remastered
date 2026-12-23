// tests/unit/test_shadow_bake_math.cpp
// The static shadow bake's footprint and reach math: the mask layout, the sun clamp, the caster reach, the shadow footprint a caster can touch, the
// per-tile caster window (it must hold every receiver of the tile and every caster that can shadow one) and the window matrix.
#include "doctest.h"
#include "gameos/shadow_bake_math.h"
#include "gameos/shadow_dirty_tiles.h"
#include "RenderCore/GpuResidencyPolicy.h"
#include "../../shaders/vulkan/include/shadow_bake_common.glsl"

#include <algorithm>
#include <cstring>

#include <cmath>

using namespace mc2shadow;

namespace {
// Keep these regression tests compilable on origin/main: fall back to its actual global-ground
// footprint queue when the shared planner API is absent, rather than failing at compilation.
struct TestHeights { float min, max; };
template <class Basis>
auto boundsForTest(const Basis& basis, Vec3 lo, Vec3 hi) {
    if constexpr (requires { makeCasterBounds(basis, lo, hi); }) return makeCasterBounds(basis, lo, hi);
    else {
        struct Bounds { Vec3 lo, hi; LightBox light; bool accepted = true; };
        return Bounds{lo, hi, lightBox(basis, lo, hi)};
    }
}
template <class B>
std::vector<SubTile> globalGroundTiles(const MaskLayout& m, Vec3 sun, float ground, float tanT,
                                     const std::vector<B>& before, const std::vector<B>& after) {
    DirtyQueue queue;
    queue.reset(m.texels / kSubTileTexels);
    for (const auto* side : {&before, &after})
        for (const auto& b : *side) {
            auto r = shadowFootprint(b.lo, b.hi, sun, (std::min)(ground, b.lo.z), tanT);
            const float grow = 24 * m.texelWorld;
            r = {r.x0 - grow, r.y0 - grow, r.x1 + grow, r.y1 + grow};
            queue.add(subTilesForRect(m, r, 0));
        }
    return queue.take(queue.size());
}
template <class B, class Heights>
std::vector<SubTile> changedTilesForTest(const MaskLayout& m, const LightBasis& basis, float top, float tanT, float globalMin,
                                       const std::vector<B>& before, const std::vector<B>& after,
                                       const std::vector<B>& current, Heights heights) {
    if constexpr (requires { dirtyCasterTiles(m, basis, top, tanT, std::span<const B>(before), std::span<const B>(after),
                                              std::span<const B>(current), heights); })
        return dirtyCasterTiles(m, basis, top, tanT, before, after, current, heights);
    else return globalGroundTiles(m, basis.toward, globalMin, tanT, before, after);
}
// Independent oracle: the selection arithmetic from planRegion on origin/main.
template <class B>
bool plannerDraws(const MaskLayout& m, const LightBasis& basis, Rect r, TestHeights h, float top, float tanT, const B& b) {
    const auto w = casterWindow(basis, r, h.min, h.max, top, tanT);
    const float ray = ((std::max)(top, h.max) - h.min) / (std::max)(basis.toward.z, 0.05f);
    const auto needed = neededWindowRect(w, ray, tanT, m.texelWorld);
    const float pad = (2 * penumbraWorld(ray, tanT) + 4 + w.texelWorld) / (std::max)(basis.toward.z, 0.05f);
    const Rect receivers{r.x0 - pad, r.y0 - pad, r.x1 + pad, r.y1 + pad};
    return casterInWindow(b.light, w) && needed.overlaps({b.light.lx0, b.light.ly0, b.light.lx1, b.light.ly1}) &&
        b.hi.z >= h.min && receivers.overlaps(shadowFootprint(b.lo, b.hi, basis.toward, h.min, 0));
}
template <class P> void discardForTest(std::vector<P>& changes, uint64_t through) {
    if constexpr (requires { discardIncludedChanges(changes, through); }) discardIncludedChanges(changes, through);
}
template <class V>
bool heightTouchesForTest(Rect r, V lo, V hi, V sun, float oldMin, float newMin) {
    if constexpr (requires { heightChangeTouchesRegion(r, lo, hi, sun, oldMin, newMin, 0.0f, 0.0f); })
        return heightChangeTouchesRegion(r, lo, hi, sun, oldMin, newMin, 0, 0);
    else return r.overlaps(shadowFootprint(lo, hi, sun, -10000, 0));   // origin/main's distant valley
}
}

TEST_CASE("shadow bake: plateau tower queues less than half the global-valley footprint") {
    const auto m = maskLayout(257, 16384, 4, 8192);
    const auto basis = lightBasis(clampSunAltitude({1, 0, 0.1f}, 15));
    const float tanT = std::tan(kSunAngularRadiusDeg * 0.01745329252f);
    const auto tower = boundsForTest(basis, {8000, 4000, 10000}, {8100, 4100, 10400});
    const std::vector before{tower};
    const auto after = std::vector{boundsForTest(basis, {8000, 4000, 10000}, {8100, 4100, 10010})};
    const auto heights = [](SubTile, Rect r) { return r.x1 < -10000 && r.y1 < -10000 ? TestHeights{0, 0} : TestHeights{10000, 10000}; };
    const auto legacy = globalGroundTiles(m, basis.toward, 0, tanT, before, after);
    const auto queued = changedTilesForTest(m, basis, 10400, tanT, 0, before, after, after, heights);
    size_t drawn = 0;
    for (int y = 0; y < m.texels / kSubTileTexels; ++y)
        for (int x = 0; x < m.texels / kSubTileTexels; ++x) {
            const SubTile tile{x, y};
            const auto r = subTileRegionWorld(m, tile);
            if (!plannerDraws(m, basis, r, heights(tile, r), 10400, tanT, tower)) continue;
            ++drawn;
            CHECK(std::find(queued.begin(), queued.end(), tile) != queued.end());
        }
    REQUIRE(drawn > 0);
    CHECK(legacy.size() > 2 * drawn);   // reproduce the cited overdraw on the old queue
    CHECK(2 * queued.size() < legacy.size());   // RED on origin/main: still queues the whole valley sweep
}

TEST_CASE("shadow bake: old and new shapes retain low-sun map-edge and crater receiver tiles") {
    const auto m = maskLayout(65, 4096, 4, 2048);
    const float tanT = std::tan(kSunAngularRadiusDeg * 0.01745329252f);
    for (const Vec3 sun : {Vec3{1, 0, 0.001f}, Vec3{-1, 1, 0.1f}, Vec3{0, 0, 1}}) {
        const auto basis = lightBasis(sun);
        const auto old = boundsForTest(basis, {3800, -100, -500}, {4096, 100, 700}); // tallest prop on lowest ground, at east edge
        const auto next = boundsForTest(basis, {-4096, -100, -500}, {-3800, 100, -450});
        const std::vector before{old}, after{next};
        for (const float ground : {-500.0f, -900.0f}) {   // test again after a crater, using the refreshed lower ground
            const auto heights = [ground](SubTile, Rect) { return TestHeights{ground, ground}; };
            auto queued = changedTilesForTest(m, basis, 700, tanT, -900, before, after, after, heights);
            for (int y = 0; y < m.texels / kSubTileTexels; ++y)
                for (int x = 0; x < m.texels / kSubTileTexels; ++x) {
                    const SubTile tile{x, y};
                    const auto r = subTileRegionWorld(m, tile);   // apron and soft-border taps are part of the oracle
                    if (plannerDraws(m, basis, r, heights(tile, r), 700, tanT, old) || plannerDraws(m, basis, r, heights(tile, r), 700, tanT, next))
                        CHECK(std::find(queued.begin(), queued.end(), tile) != queued.end());
                }
        }
    }
}

TEST_CASE("shadow bake: a removed off-scissor tallest caster still invalidates the local search ceiling") {
    const auto m = maskLayout(65, 4096, 4, 2048);
    const auto basis = lightBasis({0, 0, 1});
    const float tanT = std::tan(kSunAngularRadiusDeg * 0.01745329252f);
    const SubTile tile{8, 8};
    const auto r = subTileRegionWorld(m, tile);
    // In the 2048-world-unit window but beyond its needed receiver/scissor rectangle.
    const auto tall = boundsForTest(basis, {r.x0 + 1400, r.y0 + 1400, 0}, {r.x0 + 1450, r.y0 + 1450, 100});
    const std::vector before{tall};
    auto after = before; after.clear();
    const auto heights = [](SubTile, Rect) { return TestHeights{0, 0}; };
    CHECK_FALSE(plannerDraws(m, basis, r, {0, 0}, 100, tanT, tall));
    const auto queued = changedTilesForTest(m, basis, 100, tanT, 0, before, after, after, heights);
    CHECK(std::find(queued.begin(), queued.end(), tile) != queued.end());
}

TEST_CASE("shadow bake: height-patch cutoffs preserve later changes in both mask copies") {
    struct P { int x0, y0, x1, y1; uint64_t serial; };
    std::vector<P> store{{1, 2, 3, 4, 10}, {5, 6, 7, 8, 11}}, mirror, unused;
    auto normal = claimHeightPatches<P>(false, unused, &mirror, [&] { auto out = store; store.clear(); return out; });
    discardForTest(normal, 10);
    auto treeFree = claimHeightPatches<P>(true, mirror, nullptr, [&] { return unused; });
    discardForTest(treeFree, 9);   // captured earlier than the main mask
    REQUIRE(normal.size() == 1); CHECK(normal[0].serial == 11);
    CHECK(treeFree.size() == 2);
    discardForTest(treeFree, 10);
    REQUIRE(treeFree.size() == 1); CHECK(treeFree[0].serial == 11);
}

TEST_CASE("shadow bake: height patch reaches the lower old or new ground without reaching a distant valley") {
    const Vec3 sun = normalized({1, 0, 1}), lo{0, 0, 100}, oldTop{10, 10, 200};
    const Rect receiver{-195, 0, -190, 10};
    CHECK(heightTouchesForTest(receiver, lo, oldTop, sun, 100, 0));   // crater's lower new receiver
    CHECK(heightTouchesForTest(receiver, lo, oldTop, sun, 0, 100));   // raised ground must clear the old shadow
    CHECK_FALSE(heightTouchesForTest({-1000, 0, -990, 10}, lo, oldTop, sun, 100, 0));
}

TEST_CASE("shadow bake: mc2_01 shore blob is local bank occlusion") {
    // blob-2 diagnostic snapshots, saved_205644 pixel (488,216), owner_lowwide (488,420).
    // Height grid: 397^2 @ 32 wu, water 350; sun is the actual altitude-clamped bake input.
    const float horizontal = std::hypot(0.443912417f, 0.658127189f);
    const float tanAltitude = 0.608120441f / horizontal;
    const float cone = kTerrainConeScale * std::tan(kSunAngularRadiusDeg * 0.01745329252f) / (horizontal * horizontal);
    struct Sample { float receiver, blocker, distance, ray, visibility; };
    const Sample samples[] = {
        // Catmull-Rom bake: both bookmarks reach umbra on the second sample.
        {361.807077f, 368.839285f, 7.359198f, 367.944550f, 0.0f},
        {361.072248f, 368.540864f, 7.967225f, 367.675496f, 0.0f},
        // Actual fine triangles also block the centre ray, but retain part of the sun disk.
        {362.424713f, 381.189973f, 22.082154f, 379.840625f, 0.205886f},
        {361.946045f, 381.057217f, 22.690181f, 379.827732f, 0.239193f},
        // Farther up the same ray the bank clears the entire cone.
        {361.807077f, 405.588520f, 99.595286f, 438.601494f, 1.0f},
    };
    for (const auto& sample : samples) {
        const float ray = bakeTerrainRayHeight(sample.receiver, sample.distance, tanAltitude);
        CHECK(ray == doctest::Approx(sample.ray).epsilon(0.000001));
        CHECK(bakeTerrainMarchVisibility(ray, sample.blocker, sample.distance, cone)
              == doctest::Approx(sample.visibility).epsilon(0.001));
    }
    CHECK(samples[2].blocker - samples[2].ray > 1.3f);
    CHECK(samples[3].blocker - samples[3].ray > 1.2f);
}

TEST_CASE("GPU residency: physical headroom, preset ceiling and overlap admission") {
    using namespace RenderCore;
    CHECK(gpuBudget(512*gpuMiB,512*gpuMiB)==384*gpuMiB);   // 256 MiB margin, capped at a quarter of a 512 MiB heap (128 MiB)
    CHECK(gpuBudget(2048*gpuMiB,UINT64_MAX)==1792*gpuMiB);  // 256 MiB absolute margin
    CHECK(gpuBudget(256*gpuMiB,512*gpuMiB)==192*gpuMiB);   // margin capped at a quarter of a small heap
    CHECK(gpuBudget(16*gpuMiB,512*gpuMiB)==12*gpuMiB);
    CHECK(gpuBudget(24*1024*gpuMiB,UINT64_MAX)==24*1024*gpuMiB-24*1024*gpuMiB/10); // large heaps keep 10%
    // Device-local heap availability: discrete 4/6/8 GiB with and without VK_EXT_memory_budget, and UMA.
    for (uint64_t g : {4ull, 6ull, 8ull}) {
        const uint64_t heap = g*1024*gpuMiB;
        CHECK(gpuHeapAvailable(heap, 0, 0, false, false)==heap/2);                    // no extension: heap/2
        CHECK(gpuBudget(gpuHeapAvailable(heap, 0, 0, false, false), UINT64_MAX) < heap/2);
        CHECK(gpuHeapAvailable(heap, heap-heap/8, heap/8, true, false)==heap-heap/4); // extension: budget minus usage
        CHECK(gpuHeapAvailable(heap, heap, 0, false, true)==heap/4);                  // UMA caps further
        CHECK(gpuHeapAvailable(heap, heap, 0, true, true)==heap/4);
    }
    CHECK(gpuHeapAvailable(4096*gpuMiB, 1024*gpuMiB, 2048*gpuMiB, true, false)==0);   // over-committed
    CHECK(gpuBudget(gpuHeapAvailable(4096*gpuMiB, 0, 0, false, false), 8192*gpuMiB) + 0 >= 1536*gpuMiB); // 4 GiB card still gets >=1.5 GiB
    CHECK(gpuBudget(24*1024*gpuMiB,512*gpuMiB)==512*gpuMiB);
    CHECK(gpuResidencyPolicy(0).total==8192*gpuMiB);
    CHECK(gpuResidencyPolicy(0).textureUpload >= 96*gpuMiB); // HD 630 frame ring, including flight copies
    CHECK(gpuResidencyPolicy(0).vegetation==0);
    // GTX 1050 Ti mc2_01: the old 1 GiB cap refused the prop VBO while its staging copy was live.
    const auto mediumBudget = gpuBudget(3442*gpuMiB, gpuResidencyPolicy(1).total);
    CHECK(mediumBudget < 3442*gpuMiB);
    CHECK(gpuFits(mediumBudget,725062512,0,422984688));
    CHECK_FALSE(gpuFits(1024*gpuMiB,725062512,0,422984688));
    CHECK(gpuResidencyPolicy(2).total==8192*gpuMiB);
    CHECK(textureUploadCap(gpuResidencyPolicy(2),2,7*1024*gpuMiB)>=2*172*gpuMiB);   // a 24 GB card admits the 16K BC6H HDRI (171 MiB + staging)
    CHECK(textureUploadCap(gpuResidencyPolicy(1),1,7*1024*gpuMiB)==gpuResidencyPolicy(1).textureUpload);   // lower tiers keep the fixed preset
    CHECK(textureUploadCap(gpuResidencyPolicy(2),2,512*gpuMiB)==256*gpuMiB);   // a small card never goes below the floor
    CHECK(gpuFits(512,400,80,32));
    CHECK_FALSE(gpuFits(512,400,80,33));
    CHECK_FALSE(gpuFits(512,513,0,1));
    CHECK_FALSE(gpuFits(512,400,UINT64_MAX,1));
    CHECK_FALSE(gpuFits(512,400,0,UINT64_MAX));
}

namespace {
Vec3 sunAt(float altDeg, float azDeg) {
    const float a = altDeg * 0.01745329252f, z = azDeg * 0.01745329252f;
    return {std::cos(a) * std::cos(z), std::cos(a) * std::sin(z), std::sin(a)};
}
}  // namespace

TEST_CASE("shadow bake: mask layout is max(target, span / cap) in whole tiles") {
    // mc2_01-sized: 101 vertices -> 12,800 wu at the 1.5 wu target.
    MaskLayout m = maskLayout(101, 101 * 64.0f, 1.5f, 12288);
    CHECK(m.span == doctest::Approx(12800.0f));
    CHECK(m.texels % kTileTexels == 0);
    CHECK(m.texelWorld <= 1.5f);
    CHECK(m.texelWorld > 1.4f);
    CHECK(m.tilesPerSide * kTileTexels == m.texels);
    CHECK(m.originX == doctest::Approx(-101 * 64.0f));
    // A 900-cell map (1 cell = 128/3 wu, 301 vertices) hits the cap: 38,400 wu / 12,288 = 3.125 wu.
    MaskLayout big = maskLayout(301, 301 * 64.0f, 1.5f, 12288);
    CHECK(big.texels == 12288);
    CHECK(big.texelWorld == doctest::Approx(3.125f));
    // The design table's 1024 cells (128/3 wu each: 43,690 wu, 342 vertices) also hits the cap: 24 x 24 tiles at about 3.56 wu.
    MaskLayout editorMax = maskLayout(342, 342 * 64.0f, 1.5f, 12288);
    CHECK(editorMax.texels == 12288);
    CHECK(editorMax.tilesPerSide == 24);
    CHECK(editorMax.texelWorld == doctest::Approx(43648.0f / 12288.0f));
    // Its tile window still fits the 4096 caster window (the window texel grows past 0.5 wu instead of clipping casters).
    const LightBasis lb = lightBasis(sunAt(15.0f, 45.0f));
    const Window ew = casterWindow(lb, tileRegionWorld(editorMax, 23, 23), 0.0f, 400.0f, 600.0f, std::tan(kSunAngularRadiusDeg * 0.01745329252f));
    CHECK(ew.texels == kWindowMaxTexels);
    CHECK(ew.texelWorld > kWindowTexelWorld);
    CHECK(ew.texelWorld < 1.5f);
    // The owner's editor maps: 1024 cells of 128 wu (1025 vertices, about 131 km) still fit the cap, at about 10.7 wu a texel, and the tile
    // window grows its texel past 0.5 wu instead of clipping casters.
    MaskLayout big1k = maskLayout(1025, 1025 * 64.0f, 1.5f, 12288);
    CHECK(big1k.texels == 12288);
    CHECK(big1k.tilesPerSide == 24);
    CHECK(big1k.texelWorld == doctest::Approx(131072.0f / 12288.0f));
    const Window w1k = casterWindow(lightBasis(sunAt(15.0f, 45.0f)), tileRegionWorld(big1k, 12, 12), 0.0f, 800.0f, 1200.0f,
                                    std::tan(kSunAngularRadiusDeg * 0.01745329252f));
    CHECK(w1k.texels == kWindowMaxTexels);
    CHECK(w1k.texelWorld < 4.0f);
    // A different map size is a different layout, so a cooked mask of one never loads for the other.
    CHECK(maskLayout(1024, 1024 * 64.0f, 1.5f, 12288).span != big1k.span);
    // No terrain, no mask.
    CHECK(maskLayout(1, 0.0f, 1.5f, 12288).texels == 0);
}

TEST_CASE("shadow bake: the sun clamp keeps the azimuth and lifts the altitude to the minimum") {
    const Vec3 horizon = clampSunAltitude({1.0f, 0.0f, 0.0f}, 15.0f);
    CHECK(horizon.z == doctest::Approx(std::sin(15.0f * 0.01745329252f)));
    CHECK(horizon.y == doctest::Approx(0.0f));
    CHECK(horizon.x > 0.9f);
    const Vec3 high = sunAt(60.0f, 30.0f);
    const Vec3 kept = clampSunAltitude(high, 15.0f);
    CHECK(kept.x == doctest::Approx(high.x));
    CHECK(kept.z == doctest::Approx(high.z));
}

TEST_CASE("shadow bake: reach is h * cot(altitude), at most 3.73 h at the 15 degree clamp") {
    CHECK(reachWorld(10.0f, sunAt(45.0f, 0.0f)) == doctest::Approx(10.0f).epsilon(1e-4));
    CHECK(reachWorld(10.0f, sunAt(15.0f, 77.0f)) == doctest::Approx(37.32f).epsilon(1e-3));
    CHECK(reachWorld(10.0f, sunAt(90.0f, 0.0f)) == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(penumbraWorld(100.0f, std::tan(2.0f * 0.01745329252f)) == doctest::Approx(3.492f).epsilon(1e-3));
}

TEST_CASE("shadow bake: a caster's footprint covers where its top lands, away from the sun") {
    // Sun in the east at 45 degrees: a 20 wu tall box throws its shadow 20 wu west.
    const Rect r = shadowFootprint({0.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 20.0f}, sunAt(45.0f, 0.0f), 0.0f, 0.0f);
    CHECK(r.x0 == doctest::Approx(-20.0f).epsilon(1e-3));
    CHECK(r.x1 == doctest::Approx(2.0f));
    CHECK(r.y0 == doctest::Approx(0.0f));
    CHECK(r.y1 == doctest::Approx(2.0f));
    // A penumbra widens it on every side.
    const Rect soft = shadowFootprint({0.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 20.0f}, sunAt(45.0f, 0.0f), 0.0f, 0.05f);
    CHECK(soft.x0 < r.x0);
    CHECK(soft.y1 > r.y1);
}

TEST_CASE("shadow bake: the tile window holds every receiver and every caster that can shadow one") {
    const MaskLayout m = maskLayout(101, 101 * 64.0f, 1.5f, 12288);
    const float tanT = std::tan(kSunAngularRadiusDeg * 0.01745329252f);
    for (float alt : {15.0f, 35.0f, 70.0f}) {
        const Vec3 sun = sunAt(alt, 123.0f);
        const LightBasis b = lightBasis(sun);
        const Rect region = tileRegionWorld(m, 3, 5);
        const float hMin = 10.0f, hMax = 60.0f, top = 160.0f;
        const Window w = casterWindow(b, region, hMin, hMax, top, tanT);
        float mtx[16];
        windowMatrix(b, w, mtx);
        CHECK(w.texels <= kWindowMaxTexels);
        CHECK(w.texelWorld >= kWindowTexelWorld);
        // Receivers land inside the window, between its depth planes.
        for (int c = 0; c < 8; ++c) {
            const Vec3 p{(c & 1) ? region.x1 : region.x0, (c & 2) ? region.y1 : region.y0, (c & 4) ? hMax : hMin};
            const Vec3 q = applyMatrix(mtx, p);
            CHECK(std::fabs(q.x) < 1.0f);
            CHECK(std::fabs(q.y) < 1.0f);
            CHECK(q.z > 0.0f);
            CHECK(q.z < 1.0f);
            // The highest caster on this receiver's ray is in the window too, nearer the sun (smaller depth).
            const float ray = (top - p.z) / sun.z;
            const Vec3 caster{p.x + sun.x * ray, p.y + sun.y * ray, p.z + sun.z * ray};
            const Vec3 cq = applyMatrix(mtx, caster);
            CHECK(cq.x == doctest::Approx(q.x).epsilon(1e-3));
            CHECK(cq.y == doctest::Approx(q.y).epsilon(1e-3));
            CHECK(cq.z >= 0.0f);
            CHECK(cq.z < q.z);
            // Its light box is binned to the window.
            CHECK(casterInWindow(lightBox(b, {caster.x - 1, caster.y - 1, caster.z - 30}, {caster.x + 1, caster.y + 1, caster.z}), w));
        }
        // A caster far beside the tile is not.
        CHECK_FALSE(casterInWindow(lightBox(b, {region.x1 + 5000, region.y1 + 5000, 0}, {region.x1 + 5010, region.y1 + 5010, 50}), w));
    }
}

TEST_CASE("shadow bake: needed rect covers every PCSS read") {
    const float tanT = std::tan(kSunAngularRadiusDeg * 0.01745329252f);
    for (float alt : {15.0f, 35.0f, 70.0f}) for (float top : {20.0f, 160.0f, 1200.0f}) for (float maskTexel : {1.5f, 16.0f}) {
        const auto b = lightBasis(sunAt(alt, 123.0f));
        const Rect region{-200, -100, 200, 100};
        const auto w = casterWindow(b, region, 0, 20, top, tanT);
        const float ray = top / b.toward.z;
        const auto r = neededWindowRect(w, ray, tanT, maskTexel);
        for (int c = 0; c < 8; ++c) {
            const auto q = toLight(b, {(c & 1) ? region.x1 : region.x0, (c & 2) ? region.y1 : region.y0, (c & 4) ? 20.0f : 0.0f});
            float radius = (std::max)(ray * tanT, 1.5f * w.texelWorld);
            for (int d = 0; d <= 200; ++d) {
                const float distance = ray * d / 200.0f;
                radius = (std::max)(radius, distance * tanT * (1 + 2 * (1 - std::clamp(distance / 200, 0.0f, 1.0f))));
            }
            radius = (std::max)(radius, 0.75f * maskTexel) + w.texelWorld;
            CHECK(r.x0 <= q.x - radius); CHECK(r.x1 >= q.x + radius);
            CHECK(r.y0 <= q.y - radius); CHECK(r.y1 >= q.y + radius);
        }
    }
}

TEST_CASE("shadow bake: neighbouring tiles share the window texel grid") {
    const MaskLayout m = maskLayout(101, 101 * 64.0f, 1.5f, 12288);
    const LightBasis b = lightBasis(sunAt(30.0f, 40.0f));
    const Window a = casterWindow(b, tileRegionWorld(m, 2, 2), 0.0f, 40.0f, 120.0f, 0.03f);
    const Window c = casterWindow(b, tileRegionWorld(m, 3, 2), 0.0f, 40.0f, 120.0f, 0.03f);
    REQUIRE(a.texelWorld == c.texelWorld);
    const float shift = (c.lx0 - a.lx0) / a.texelWorld;
    CHECK(shift == doctest::Approx(std::round(shift)).epsilon(1e-4));
}

TEST_CASE("shadow bake dirty tiles: a footprint covers its sub-tiles plus one of margin, clipped to the mask") {
    const MaskLayout m = maskLayout(101, 101 * 64.0f, 1.5f, 12288);
    const float st = static_cast<float>(kSubTileTexels) * m.texelWorld;
    // A rect inside sub-tile (3, 4): 3x3 sub-tiles with the margin.
    const float x = m.originX + 3.5f * st, y = m.originYNorth - 4.5f * st;
    const auto tiles = subTilesForRect(m, {x - 1.0f, y - 1.0f, x + 1.0f, y + 1.0f});
    CHECK(tiles.size() == 9);
    CHECK(std::find(tiles.begin(), tiles.end(), SubTile{3, 4}) != tiles.end());
    // The map corner clips the margin.
    CHECK(subTilesForRect(m, {m.originX, m.originYNorth - 1.0f, m.originX + 1.0f, m.originYNorth}).size() == 4);
    // Off the map: nothing.
    CHECK(subTilesForRect(m, {m.originX - 5000.0f, 0.0f, m.originX - 4000.0f, 10.0f}).empty());
    // A sub-tile's region is its texels plus the apron on every side.
    const Rect r = subTileRegionWorld(m, {0, 0});
    CHECK(r.x1 - r.x0 == doctest::Approx(static_cast<float>(kSubTileTexels + 2 * kTileApron) * m.texelWorld));
}

TEST_CASE("shadow bake dirty tiles: the queue keeps each sub-tile once, in order, under a budget") {
    DirtyQueue q;
    q.reset(8);
    CHECK(q.add({{1, 1}, {2, 1}, {1, 1}}) == 2);
    CHECK(q.add({{2, 1}, {3, 3}, {9, 9}}) == 1);   // a repeat and an out-of-range tile are dropped
    CHECK(q.size() == 3);
    const auto first = q.take(2);
    REQUIRE(first.size() == 2);
    CHECK(first[0] == SubTile{1, 1});
    CHECK(first[1] == SubTile{2, 1});
    CHECK(q.add({{1, 1}}) == 1);   // taken tiles can be queued again
    CHECK(q.take(4).size() == 2);
    CHECK(q.empty());
}

#include "shadow_quality.h"
TEST_CASE("Shadow preset dimensions bound potato resident memory") {
    using namespace mc2shadow;
    const auto p=qualityForLevel(0), m=qualityForLevel(1), h=qualityForLevel(2);
    CHECK(p.mapSide==2048); CHECK(p.windowSide==2048); CHECK(p.maskCap==4096);
    CHECK(m.maskTarget==2.0f); CHECK(m.maskCap==8192); CHECK(h.maskTarget==1.5f);
    CHECK(qualityForLimit(2,8192).level==1);
    CHECK(qualityForLimit(2,8192).maskCap==8192);
    CHECK(qualityForLimit(2,2048).maskCap==2048);
    CHECK(qualityForLimit(2,2048).mapSide==2048);
    const uint64_t resident=uint64_t(p.maskCap)*p.maskCap*2/3+uint64_t(p.mapSide)*p.mapSide*4;
    CHECK(resident<=32*1024*1024);
    const auto basis=lightBasis({1,0,1});
    const auto window=casterWindow(basis,{-256,-256,256,256},0,100,200,0.03f,p.windowSide);
    CHECK(window.texels==2048); CHECK(window.texelWorld>0);
}

TEST_CASE("Shadow quality live apply: Medium/High switch live, Low needs a restart (PERF-09)") {
    using namespace mc2shadow;
    static_assert(liveShadowDecision(2,2)==LiveShadowDecision::None);
    static_assert(liveShadowDecision(2,1)==LiveShadowDecision::Apply);
    static_assert(liveShadowDecision(1,2)==LiveShadowDecision::Apply);
    static_assert(liveShadowDecision(2,0)==LiveShadowDecision::NeedsRestart);
    static_assert(liveShadowDecision(0,1)==LiveShadowDecision::NeedsRestart);
    const int startOption=shadowQualityOption();
    const uint32_t startGen=shadowQualityGeneration();
    const auto& medium=adoptShadowQuality(1);
    CHECK(shadowQualityOption()==1); CHECK(medium.level==1); CHECK(shadowQuality().maskCap==8192);
    CHECK(shadowQualityGeneration()==startGen+1);
    adoptShadowQuality(2);
    CHECK(shadowQuality().level==2); CHECK(shadowQuality().maskCap==12288);
    CHECK(shadowQualityGeneration()==startGen+2);
    adoptShadowQuality(startOption);   // leave the process-wide state as the other cases found it
    CHECK(shadowQualityOption()==startOption);
}

TEST_CASE("shadow bake dirty tiles: aborted batches requeue until uploads commit") {
    DirtyQueue q; q.reset(4); q.add({{0, 0}, {1, 1}});
    for (int failure = 0; failure < 3; ++failure) {
        { DirtyBatch aborted(q, 2); CHECK(aborted.tiles.size() == 2); CHECK(q.empty()); }
        CHECK(q.size() == 2);
    }
    { DirtyBatch uploaded(q, 2); uploaded.commit(); }
    CHECK(q.empty());
}

TEST_CASE("shadow bake: heights are bounded by mask resolution and preserve a planar surface") {
    std::vector<float> visual(17 * 17);
    for (int y = 0; y < 17; ++y) for (int x = 0; x < 17; ++x) visual[y * 17 + x] = float(x + 2 * y);
    const auto grid = maskHeightGrid(visual, 17, 4);
    REQUIRE(grid.size() == 25);
    for (int y = 0; y < 5; ++y) for (int x = 0; x < 5; ++x) CHECK(grid[y * 5 + x] == float(4 * x + 8 * y));
}

TEST_CASE("shadow bake: caster and receiver share the lowered visual crest") {
    constexpr int side = 17;
    std::vector<float> visual(side * side);
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x)
        visual[y * side + x] = x < 8 ? 0.0f : 128.0f;
    const auto caster = maskHeightGrid(visual, side, side - 1, true);
    const auto receiver = maskHeightGrid(visual, side, 8, true);
    CHECK(caster[8 * side + 8] == doctest::Approx(96.0f));
    CHECK(caster[8 * side + 7] == doctest::Approx(32.0f));
    CHECK(caster[8 * side + 12] == 128.0f);
    for (int y = 0; y < 9; ++y) for (int x = 0; x < 9; ++x)
        CHECK(receiver[y * 9 + x] == caster[(y * 2) * side + x * 2]);
    // Coarse fallback is untouched, and flat authored slabs stay byte-exact.
    CHECK(maskHeightGrid(visual, side, side - 1) == visual);
    std::fill(visual.begin(), visual.end(), 123.0f);
    CHECK(maskHeightGrid(visual, side, side - 1, true) == visual);
    const std::vector<float> coarse(5 * 5, 23.0f);
    const auto border = maskHeightGrid(visual, side, side - 1, true, coarse);
    CHECK(border[0] == 23.0f);
    CHECK(border[8 * side + 8] == 123.0f);
    CHECK(border[8 * side + 4] == doctest::Approx(73.0f));
    const auto halfway = maskHeightGrid(visual, side, side - 1, true, coarse, 0.5f);
    CHECK(halfway[8 * side + 8] == doctest::Approx(73.0f));
    CHECK(maskHeightGrid(visual, side, side - 1, true, coarse, 0.0f) == std::vector<float>(side * side, 23.0f));
}

TEST_CASE("GPU residency: vegetation thins by stride instead of refusing") {
    using namespace RenderCore;
    // mc2_03 at the default quality: 2.5M instances, ~30k regions in the packed model (16 B instances): about 48 MiB resident.
    const auto q2 = gpuResidencyPolicy(2);
    CHECK(q2.vegetation == vegetationResidentCeiling);   // the upload's own 160 MiB ceiling is the policy
    // A partial survivor word still consumes one uint in each of the three frame slots.
    CHECK(vegetationBytes(32, 0) - vegetationBytes(31, 0) == 24);
    CHECK(vegetationBytes(33, 0) - vegetationBytes(32, 0) == 36);
    CHECK(vegetationBytes(2512462, 30000) < 60 * gpuMiB);
    CHECK(vegetationStride(2512462, 30000, q2.vegetation, 2000 * gpuMiB) == 1);
    CHECK(vegetationStride(9000000, 40000, q2.vegetation, 2000 * gpuMiB) == 1);   // mc2_01 meadow field fits whole
    // a dense mod past the 160 MiB ceiling thins by stride instead of losing every instance
    const uint32_t sDense = vegetationStride(14000000, 40000, q2.vegetation, 2000 * gpuMiB);
    CHECK(sDense > 1);
    CHECK(vegetationBytes((14000000 + sDense - 1) / sDense, 40000) <= q2.vegetation);
    // quality 1 (32 MiB ceiling) thins rather than refuses; the thinned population fits.
    const auto q1 = gpuResidencyPolicy(1);
    const uint32_t s1 = vegetationStride(2512462, 30000, q1.vegetation, 2000 * gpuMiB);
    CHECK(s1 > 1);
    const uint64_t n = (2512462 + s1 - 1) / s1;
    const uint64_t r1 = n < 30000 ? n : 30000;
    CHECK(vegetationBytes(n, r1) <= q1.vegetation);
    // a tight live headroom thins too (staging counts); potato (ceiling 0) never fits.
    CHECK(vegetationStride(2512462, 30000, q2.vegetation, 60 * gpuMiB) > 1);
    CHECK(vegetationStride(2512462, 30000, gpuResidencyPolicy(0).vegetation, 2000 * gpuMiB) == 0);
}

TEST_CASE("q2 ledger admits the 16384x8192 BC6H HDRI mip chain plus its staging copy; the edge is the case the sky island degrades on") {
    using namespace RenderCore;
    const auto q2 = gpuResidencyPolicy(2);
    const uint64_t mip0 = 16384ull * 8192ull;          // BC6H: 1 byte per texel
    const uint64_t chain = mip0 + mip0 / 3;            // full mip chain, about 4/3 of mip 0
    const uint64_t budget = gpuBudget(24 * 1024 * gpuMiB, q2.total);
    // vulkan_sky_island.cpp admits the image, then the staging buffer, through the OwnedImage/OwnedBuffer ledger (gpuFits).
    CHECK(gpuFits(budget, 0, 0, chain));
    CHECK(gpuFits(budget, 0, chain, chain));
    // Headroom for the image but not image + staging: the staging refusal must take the 1x1 dummy path, not fail the island.
    const uint64_t live = budget - chain - chain / 2;
    CHECK(gpuFits(budget, live, 0, chain));
    CHECK_FALSE(gpuFits(budget, live, chain, chain));
}

TEST_CASE("shadow bake: a lowered ridge keeps its old reach (terrain edit == fresh load)") {
    std::vector<float> grid(9 * 9, 0.0f);
    grid[4 + 4 * 9] = 1024.0f;   // the old ridge, still in the baked snapshot
    CHECK(heightPatchOldTop(grid, 9, 1, 3, 3, 5, 5) == doctest::Approx(1024.0f));
    CHECK(heightPatchOldTop(grid, 9, 1, 0, 0, 2, 2) == doctest::Approx(0.0f));
    std::vector<float> fine(33 * 33, 0.0f);
    fine[16 + 16 * 33] = 512.0f;   // 4x finer grid: coarse vertex 4 maps to fine 16
    CHECK(heightPatchOldTop(fine, 33, 4, 4, 4, 4, 4) == doctest::Approx(512.0f));
}

TEST_CASE("shadow bake: both bake products see a height patch") {
    struct P { int x0, y0, x1, y1; };
    std::vector<P> store{{1, 2, 3, 4}}, mirror;
    auto take = [&] { std::vector<P> o; o.swap(store); return o; };
    const auto normal = claimHeightPatches<P>(false, mirror, &mirror, take);
    CHECK(normal.size() == 1);
    std::vector<P> unused;
    const auto treeFree = claimHeightPatches<P>(true, mirror, nullptr, [&] { return unused; });
    REQUIRE(treeFree.size() == 1);
    CHECK(treeFree[0].x1 == 3);
    CHECK(mirror.empty());
}

TEST_CASE("shadow bake: a failed bake is retried with unchanged inputs") {
    BakeRetryGate gate;
    CHECK_FALSE(gate.blocked(7, 7, 10));
    gate.fail(7, 7, 10);
    CHECK(gate.blocked(7, 7, 11));
    CHECK_FALSE(gate.blocked(8, 7, 11));                      // changed inputs ask again at once
    CHECK_FALSE(gate.blocked(7, 7, 10 + kBakeRetryEpochs));   // unchanged inputs ask again after the backoff
    gate.clear();
    CHECK_FALSE(gate.blocked(7, 7, 11));
}

TEST_CASE("shadow bake: late alpha changes the bake key input") {
    CHECK(bakeAlphaMode(true, false, false) != bakeAlphaMode(true, true, false));
    CHECK(bakeAlphaMode(false, false, false) == bakeAlphaMode(false, true, false));
    CHECK(bakeAlphaMode(true, false, true) == 0);
}

TEST_CASE("shadow bake: a one-frame alpha dropout does not change the bake key input") {
    uint32_t held = 0;
    held = holdAlphaMode(held, bakeAlphaMode(true, false, false));   // opaque fallback
    held = holdAlphaMode(held, bakeAlphaMode(true, true, false));    // alpha arrives: key changes once
    const uint32_t withAlpha = held;
    held = holdAlphaMode(held, bakeAlphaMode(true, false, false));   // residency drops the array for a frame
    CHECK(held == withAlpha);
    held = holdAlphaMode(held, bakeAlphaMode(true, true, false));
    CHECK(held == withAlpha);
}

TEST_CASE("shadow bake: a held alpha key never bakes opaque while the array is down") {
    CHECK(deferBakeForAlpha(2u, true, false, false, true));
    CHECK_FALSE(deferBakeForAlpha(2u, true, true, false, true));    // array back: bake proceeds
    CHECK_FALSE(deferBakeForAlpha(1u, true, false, false, true));   // never reached alpha: the opaque fallback is the key
    CHECK_FALSE(deferBakeForAlpha(2u, true, false, true, true));    // map has no alpha array
    CHECK_FALSE(deferBakeForAlpha(2u, false, false, false, true));  // no casters
}

TEST_CASE("shadow bake: a cold bake with the array down keys as opaque, not as the held alpha mode") {
    CHECK_FALSE(deferBakeForAlpha(2u, true, false, false, false));  // nothing published: bake, do not leave the map unshadowed
    CHECK(keyAlphaMode(2u, 1u, false) == 1u);                       // cold: the opaque fallback keeps its own key
    CHECK(keyAlphaMode(2u, 1u, true) == 2u);                        // published: the held key stands
    CHECK(keyAlphaMode(2u, 2u, false) == 2u);                       // array present: alpha key
    CHECK(keyAlphaMode(0u, 0u, false) == 0u);
}

TEST_CASE("shadow bake: a dirty batch is retired after a full frame ring") {
    CHECK(incRetireEpochs(3) >= 3);
}

TEST_CASE("shadow island: a 1x1 placeholder never serves a real map request") {
    CHECK_FALSE(parkedShadowIslandServes(1, true, 4096));
    CHECK(parkedShadowIslandServes(1, true, 1));
    CHECK(parkedShadowIslandServes(2048, false, 4096));
    CHECK_FALSE(parkedShadowIslandServes(4096, false, 2048));
}

namespace {
// A field with cliffs (so the visual cliff filter fires) over a coarse grid; the visual fine grid is 4x denser.
void checkRegionRecompute(bool visual, int px0, int py0, int px1, int py1, float blend) {
    const int cs = 17, fs = (cs - 1) * 4 + 1;
    std::vector<float> coarse(cs * cs), fine(fs * fs);
    for (int y = 0; y < cs; ++y) for (int x = 0; x < cs; ++x) coarse[y * cs + x] = float((x * 37 + y * 11) % 29) * 6.0f;
    for (int y = 0; y < fs; ++y) for (int x = 0; x < fs; ++x) fine[y * fs + x] = float((x * 13 + y * 7) % 23) * 9.0f + ((x / 6 + y / 5) % 2 ? 60.0f : 0.0f);
    const int side = visual ? fs : cs;
    const std::span<const float> fineSrc(fine);
    auto grid = maskHeightGrid(visual ? fineSrc : std::span<const float>(coarse), side, side - 1, visual, coarse, blend);
    for (int y = py0; y <= py1; ++y) for (int x = px0; x <= px1; ++x) coarse[y * cs + x] += 40.0f + float(x + y);
    const auto source = visual ? fineSrc : std::span<const float>(coarse);
    const auto full = maskHeightGrid(source, side, side - 1, visual, coarse, blend);
    maskHeightRegion(grid, source, side, visual, coarse, blend, heightPatchTexels(px0, py0, px1, py1, side, visual));
    CHECK(grid.size() == full.size());
    CHECK(std::memcmp(grid.data(), full.data(), full.size() * sizeof(float)) == 0);
}
}  // namespace

TEST_CASE("shadow bake: a region recompute is bit-identical to the full height grid") {
    checkRegionRecompute(false, 5, 6, 9, 8, 1.0f);
    checkRegionRecompute(false, 0, 0, 16, 16, 1.0f);
    checkRegionRecompute(true, 5, 6, 9, 8, 1.0f);
    checkRegionRecompute(true, 5, 6, 9, 8, 0.6f);
    checkRegionRecompute(true, 0, 0, 3, 3, 1.0f);
    checkRegionRecompute(true, 13, 12, 16, 16, 0.6f);
    checkRegionRecompute(true, 8, 8, 8, 8, 1.0f);
}

TEST_CASE("shadow bake: the edit tracker is exact only when every patch was claimed") {
    HeightEditTracker t;
    t.reset(10);
    CHECK(t.exactFor(10));
    t.add(4, 5, 6, 7); t.add(2, 9, 3, 12);
    CHECK_FALSE(t.exactFor(10));
    CHECK(t.exactFor(12));
    CHECK_FALSE(t.exactFor(13));   // a patch the store counted but nobody claimed: recompute in full
    CHECK((t.x0 == 2 && t.y0 == 5 && t.x1 == 6 && t.y1 == 12));
    t.reset(12);
    CHECK((t.exactFor(12) && !t.any));
}

TEST_CASE("GPU residency: every shadow quality admits the stock mission working set") {
    using namespace RenderCore;
    // load_end live_bytes on the 7900 XTX (lane 1000, E:/mc2-live/proofs/1000-low-shadow-memory/green): Low 1044 MiB (mc2_01) and
    // 1172 MiB (mc2_24) with the terrain cache, 530 MiB without it; Medium 1517 / 1684 MiB. The release check saw ~2.1 GB in a normal
    // mission. 2304 MiB is above all of them. A policy floor, not a guarantee on devices with less physical memory.
    constexpr uint64_t stockMissionBytes = 2304 * gpuMiB;
    for (int quality = 0; quality != 3; ++quality) {
        CHECK(gpuResidencyPolicy(quality).total >= stockMissionBytes);
        CHECK(gpuBudget(24 * 1024 * gpuMiB, gpuResidencyPolicy(quality).total) >= stockMissionBytes);
    }
}

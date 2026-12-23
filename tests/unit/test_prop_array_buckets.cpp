// PROP-ARRAY-BUCKETS: the static-prop alpha-ON albedo group splits into size-bucket arrays (offline, header-only).
#include "doctest.h"
#include "GameOS/gameos/prop_array_buckets.h"
#include "GameOS/gameos/vegetation_cutout.h"
#include "GameOS/gameos/prop_lit_core.h"
#include "GameOS/gameos/texture_decode.h"
#include "GameOS/gameos/cook_cache.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace mc2::prop_buckets;

TEST_CASE("PropArrayBuckets/mixed 128-256-1024 group: no member is placed in an array above its own size class") {
    // mc2_01's alpha-ON group after stock-tree-upscale: 128 stock cards, a 256 fence, five 1024 tree atlases.
    const std::vector<Dims> members = {{128, 128}, {1024, 1024}, {128, 128}, {256, 256}, {128, 64},
                                       {1024, 1024}, {128, 128}, {1024, 1024}, {256, 128}, {1024, 1024}, {1024, 1024}};
    const Plan plan = planBuckets(members, kMaxBuckets);
    REQUIRE(plan.bucketDims.size() == 3);
    CHECK(plan.bucketDims[0].w == 1024); CHECK(plan.bucketDims[0].h == 1024);
    CHECK(plan.bucketDims[1].w == 256);  CHECK(plan.bucketDims[1].h == 256);
    CHECK(plan.bucketDims[2].w == 128);  CHECK(plan.bucketDims[2].h == 128);
    size_t layers = 0;
    for (size_t i = 0; i < members.size(); ++i) {
        const Dims& d = plan.bucketDims[plan.bucket[i]];
        CHECK(d.w >= members[i].w);
        CHECK(d.h >= members[i].h);
        // The array edge never exceeds the member's own power-of-two class.
        CHECK(sizeClass(d.w, d.h) == sizeClass(members[i].w, members[i].h));
        CHECK(plan.layer[i] >= 0);
        CHECK(plan.layer[i] < static_cast<int32_t>(plan.bucketLayers[plan.bucket[i]]));
    }
    for (uint32_t n : plan.bucketLayers) layers += n;
    CHECK(layers == members.size());
    CHECK(plan.bucketLayers[0] == 5);
    CHECK(plan.bucketLayers[1] == 2);
    CHECK(plan.bucketLayers[2] == 4);
    // Bytes of mip 0: one 1024 array for all eleven would be 11 x 4 MiB; the buckets hold 5 x 4 MiB + 2 x 256 KiB + 4 x 64 KiB.
    size_t bucketed = 0;
    for (size_t b = 0; b < plan.bucketDims.size(); ++b)
        bucketed += static_cast<size_t>(plan.bucketDims[b].w) * plan.bucketDims[b].h * 4u * plan.bucketLayers[b];
    CHECK(bucketed < static_cast<size_t>(1024) * 1024 * 4u * 6u);
}

TEST_CASE("PropArrayBuckets/one bucket keeps the single-array layout") {
    const std::vector<Dims> members = {{64, 64}, {256, 256}, {128, 128}};
    const Plan plan = planBuckets(members, 1);
    REQUIRE(plan.bucketDims.size() == 1);
    CHECK(plan.bucketDims[0].w == 256);
    for (size_t i = 0; i < members.size(); ++i) {
        CHECK(plan.bucket[i] == 0u);
        CHECK(plan.layer[i] == static_cast<int32_t>(i));
        CHECK(encodeLayer(plan.bucket[i], plan.layer[i]) == static_cast<int32_t>(i));   // bucket 0 = the plain layer
    }
}

TEST_CASE("PropArrayBuckets/alpha-OFF mix: non-square members, every bucket holds its members, far fewer texels than one array") {
    // An alpha-OFF-like group: a few 1024 building atlases, many 256 / 256x128 walls, 128s and one 64 (5 classes, 4 buckets).
    std::vector<Dims> members = {{1024, 1024}, {1024, 512}, {64, 64}};
    for (int i = 0; i < 20; ++i) members.push_back({256, i % 2 ? 128 : 256});
    for (int i = 0; i < 15; ++i) members.push_back({128, 128});
    members.push_back({512, 256});
    const Plan plan = planBuckets(members, kMaxBuckets);
    REQUIRE(plan.bucketDims.size() == kMaxBuckets);
    CHECK(plan.bucketDims[0].w == 1024);
    CHECK(plan.bucketDims[0].h == 1024);
    CHECK(plan.bucketDims[1].w == 512);
    CHECK(plan.bucketDims[1].h == 256);   // the extent is the members' max, not the square class
    CHECK(plan.bucketDims[2].w == 256);
    CHECK(plan.bucketDims[3].w == 128);
    CHECK(plan.bucket[2] == 3u);           // the 64 folds into the 128 bucket
    uint64_t bucketTexels = 0;
    std::vector<uint32_t> seen(plan.bucketDims.size(), 0u);
    for (size_t i = 0; i < members.size(); ++i) {
        const Dims& d = plan.bucketDims[plan.bucket[i]];
        CHECK(d.w >= members[i].w);
        CHECK(d.h >= members[i].h);
        CHECK(plan.layer[i] == static_cast<int32_t>(seen[plan.bucket[i]]++));   // dense layers in member order
        const int32_t enc = encodeLayer(plan.bucket[i], plan.layer[i]);
        CHECK(bucketOf(enc) == plan.bucket[i]);
        CHECK(layerOf(enc) == plan.layer[i]);
        bucketTexels += static_cast<uint64_t>(d.w) * static_cast<uint64_t>(d.h);
    }
    for (size_t b = 0; b < seen.size(); ++b) CHECK(plan.bucketLayers[b] == seen[b]);
    const uint64_t singleTexels = static_cast<uint64_t>(members.size()) * 1024u * 1024u;
    CHECK(bucketTexels * 8 < singleTexels);   // 39 layers at 1024^2 vs 2 x 1024^2 + 1 x 512x256 + 20 x 256^2 + 16 x 128^2
}

TEST_CASE("PropArrayBuckets/more size classes than buckets fold the smallest into the smallest kept bucket") {
    const std::vector<Dims> members = {{2048, 2048}, {1024, 1024}, {512, 512}, {256, 256}, {128, 128}, {64, 64}};
    const Plan plan = planBuckets(members, 4);
    REQUIRE(plan.bucketDims.size() == 4);
    CHECK(plan.bucket[0] == 0u); CHECK(plan.bucket[1] == 1u); CHECK(plan.bucket[2] == 2u); CHECK(plan.bucket[3] == 3u);
    CHECK(plan.bucket[4] == 3u); CHECK(plan.bucket[5] == 3u);
    for (size_t i = 0; i < members.size(); ++i) CHECK(plan.bucketDims[plan.bucket[i]].w >= members[i].w);
    CHECK(planBuckets({}, 4).bucketDims.empty());
}

TEST_CASE("PropArrayBuckets/layer index round-trip") {
    for (uint32_t bucket = 0; bucket < kMaxBuckets; ++bucket)
        for (int32_t layer : {0, 1, 30, 62, 1000, 65535}) {
            const int32_t encoded = encodeLayer(bucket, layer);
            CHECK(encoded >= 0);
            CHECK(bucketOf(encoded) == bucket);
            CHECK(layerOf(encoded) == layer);
        }
    CHECK(encodeLayer(2, -1) == -1);   // "no texture" stays the -1 sentinel every consumer tests
    CHECK(layerOf(-1) == -1);
    CHECK(bucketOf(-1) == 0u);
}

TEST_CASE("PropArrayBuckets/a 128 canopy alone in its 128 bucket still reads as a solid cutout (per-image erosion)") {
    // A crown filling the image with a 2-texel transparent border: the erosion radius follows the image (d1bc156c8),
    // so the classification is the same in its own 128 array as in the corner of the former 1024 layer.
    const uint32_t n = 128;
    std::vector<uint8_t> own(static_cast<size_t>(n) * n * 4, 0);
    for (uint32_t y = 2; y + 2 < n; ++y)
        for (uint32_t x = 2; x + 2 < n; ++x) own[(static_cast<size_t>(y) * n + x) * 4 + 3] = 255;
    CHECK(mc2::vegetation::isSolidCutout(own, n, n, n));
    const uint32_t big = 1024;
    std::vector<uint8_t> corner(static_cast<size_t>(big) * big * 4, 0);
    for (uint32_t y = 0; y < n; ++y)
        for (uint32_t x = 0; x < n; ++x) corner[(static_cast<size_t>(y) * big + x) * 4 + 3] = own[(static_cast<size_t>(y) * n + x) * 4 + 3];
    CHECK(mc2::vegetation::isSolidCutout(corner, big, big, n));
    // Coverage is a fraction of the layer: the per-mip preservation targets the member's own texels either way.
    CHECK(mc2::vegetation::cutoutCoverage(own) * (n * n) == doctest::Approx(mc2::vegetation::cutoutCoverage(corner) * (big * big)));
}

// WINDOWS-1221 r5: the night glass mask layers at the end of a bucket array (prop_lit_core.h).
namespace {
// The bake of one RGBA8 bucket as gos_static_prop_batcher_finalize_textures.cpp runs it for wall layers: fill the enclosed panes
// (recording the glass mask), box-filter the albedo through every mip, then append the night glass mask layers.
struct GlassBake {
    uint32_t n = 0;
    std::vector<std::vector<uint8_t>> levels;
    std::vector<int32_t> maskLayer;
    uint32_t layers = 0;
    std::vector<std::vector<uint8_t>> albedoOnly;   // the levels before the mask layers were appended
};
GlassBake bakeGlassBucket(std::vector<std::vector<uint8_t>> walls, uint32_t n, bool fill) {
    GlassBake out;
    out.n = n;
    std::vector<std::vector<uint8_t>> masks(walls.size());
    for (size_t k = 0; k < walls.size() && fill; ++k) {
        masks[k].assign(static_cast<size_t>(n) * n, 0);
        if (!mc2::vegetation::fillEnclosedGlassHoles(walls[k], n, n, n, n, true, masks[k].data())) masks[k].clear();
    }
    for (uint32_t lvl = 0;; ++lvl) {
        const uint32_t lw = mc2::prop_lit_core::glassMipExtent(n, lvl);
        std::vector<uint8_t> level;
        for (const auto& w : walls) level.insert(level.end(), w.begin(), w.end());
        out.levels.push_back(std::move(level));
        if (lw == 1) break;
        for (auto& w : walls) w = mc2tex::boxDownsampleRgba8(w, lw, lw);
    }
    out.albedoOnly = out.levels;
    out.maskLayer = mc2::prop_lit_core::appendGlassMaskLayers(out.levels, n, n, static_cast<uint32_t>(walls.size()), std::move(masks));
    out.layers = static_cast<uint32_t>(walls.size());
    for (int32_t m : out.maskLayer) out.layers += m >= 0 ? 1u : 0u;
    return out;
}
// What color_prop_tier1.frag reads as the glass weight at texel-space (x, y) of mip lvl: 0 for a packet without a mask layer
// (no sample), else the bilinear red of its mask layer.
float frameGlassWeight(const GlassBake& bake, uint32_t albedoLayer, uint32_t lvl, float x, float y) {
    const int32_t packed = mc2::prop_lit_core::packFringeGlass(0, bake.maskLayer[albedoLayer]);
    const int32_t glassLayer = mc2::prop_lit_core::glassLayerOf(packed);
    if (glassLayer < 0) return 0.0f;
    const int ext = static_cast<int>(mc2::prop_lit_core::glassMipExtent(bake.n, lvl));
    const uint8_t* layer = &bake.levels[lvl][static_cast<size_t>(glassLayer) * ext * ext * 4];
    const auto r = [&](int xx, int yy) { return layer[(static_cast<size_t>(std::clamp(yy, 0, ext - 1)) * ext + std::clamp(xx, 0, ext - 1)) * 4] / 255.0f; };
    const float fx = x - 0.5f, fy = y - 0.5f;
    const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
    const float tx = fx - static_cast<float>(x0), ty = fy - static_cast<float>(y0);
    return (r(x0, y0) * (1 - tx) + r(x0 + 1, y0) * tx) * (1 - ty) + (r(x0, y0 + 1) * (1 - tx) + r(x0 + 1, y0 + 1) * tx) * ty;
}
uint64_t layerHash(const std::vector<uint8_t>& level, size_t layer, size_t layerBytes) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = layer * layerBytes; i < (layer + 1) * layerBytes; ++i) h = (h ^ level[i]) * 1099511628211ull;
    return h;
}
std::vector<uint8_t> prisonWall(uint32_t n) {
    std::vector<uint8_t> wall(static_cast<size_t>(n) * n * 4, 255);
    for (uint32_t y = 60; y < 71; ++y)
        for (uint32_t x = 49; x < 63; ++x) wall[(y * n + x) * 4 + 3] = 0;   // one 14x11 pane of a_s_window_strips (the mc2_10 prison)
    return wall;
}
}  // namespace

TEST_CASE("night glass: only filled glass has a mask; dark art, cut edges, BC7 and authored alpha weigh exactly 0 (WINDOWS-1221)") {
    const uint32_t N = 128;
    std::vector<uint8_t> wall = prisonWall(N);
    // Stock art: BTurretControl.tga (19,8) = (10,11,11,255) and the chemical plant (5,12) = (10,10,10,255): opaque, glass-coloured.
    const uint8_t art[2][4] = {{10, 11, 11, 255}, {10, 10, 10, 255}};
    std::memcpy(&wall[(8 * N + 19) * 4], art[0], 4);
    std::memcpy(&wall[(12 * N + 5) * 4], art[1], 4);
    // A cut notch on the silhouette (never filled: it touches the edge) and authored alpha 230..254 texels.
    for (uint32_t y = 20; y < 40; ++y)
        for (uint32_t x = 0; x < 4; ++x) wall[(y * N + x) * 4 + 3] = 0;
    for (uint32_t i = 0; i < 25; ++i) wall[((100 + i) * N + 100) * 4 + 3] = static_cast<uint8_t>(230 + i);
    // Layer 1: the same art with no pane (a building's other wall); layer 2: authored alpha 230..254 only, no hole at all.
    std::vector<uint8_t> noPane(static_cast<size_t>(N) * N * 4, 255);
    std::memcpy(&noPane[(8 * N + 19) * 4], art[0], 4);
    std::vector<uint8_t> authored(static_cast<size_t>(N) * N * 4, 255);
    for (uint32_t i = 0; i < 25; ++i) authored[(i * N + 7) * 4 + 3] = static_cast<uint8_t>(230 + i);
    const GlassBake bake = bakeGlassBucket({wall, noPane, authored}, N, true);
    REQUIRE(bake.maskLayer.size() == 3u);
    CHECK(bake.maskLayer[0] == 3);   // the one glass layer gets the first layer after the albedo
    CHECK(bake.maskLayer[1] == mc2::prop_lit_core::kNoGlassLayer);
    CHECK(bake.maskLayer[2] == mc2::prop_lit_core::kNoGlassLayer);
    CHECK(bake.layers == 4u);

    for (uint32_t lvl = 0; lvl <= 4; ++lvl) {
        const float s = 1.0f / static_cast<float>(1u << lvl);
        // Dark opaque art texels.
        CHECK(frameGlassWeight(bake, 0, lvl, 19.5f * s, 8.5f * s) == 0.0f);
        CHECK(frameGlassWeight(bake, 0, lvl, 5.5f * s, 12.5f * s) == 0.0f);
        CHECK(frameGlassWeight(bake, 1, lvl, 19.5f * s, 8.5f * s) == 0.0f);
        // The cut edge, sampled where the bilinear albedo alpha runs 0.91..0.98 between the cut and the solid texel.
        for (int f = 91; f <= 98; ++f) CHECK(frameGlassWeight(bake, 0, lvl, (3.5f + static_cast<float>(f) / 100.0f) * s, 30.5f * s) == 0.0f);
        // Authored alpha 230..254.
        for (uint32_t i = 0; i < 25; ++i) {
            CHECK(frameGlassWeight(bake, 0, lvl, 100.5f * s, (static_cast<float>(100 + i) + 0.5f) * s) == 0.0f);
            CHECK(frameGlassWeight(bake, 2, lvl, 7.5f * s, (static_cast<float>(i) + 0.5f) * s) == 0.0f);
        }
    }
    // A cooked BC7 bucket never runs the fill: no mask layer, no row bits, no sample.
    const GlassBake cooked = bakeGlassBucket({wall}, N, false);
    CHECK(cooked.maskLayer[0] == mc2::prop_lit_core::kNoGlassLayer);
    CHECK(cooked.layers == 1u);
    CHECK(mc2::prop_lit_core::packFringeGlass(0, cooked.maskLayer[0]) == 0);
    CHECK(frameGlassWeight(cooked, 0, 0, 55.5f, 65.5f) == 0.0f);
}

TEST_CASE("night glass: a filled pane weighs 1 inside and its filtered fraction at the rim; albedo untouched; cache equals bake (WINDOWS-1221)") {
    const uint32_t N = 128;
    const GlassBake bake = bakeGlassBucket({prisonWall(N), std::vector<uint8_t>(static_cast<size_t>(N) * N * 4, 200)}, N, true);
    REQUIRE(bake.maskLayer[0] == 2);
    CHECK(bake.maskLayer[1] == mc2::prop_lit_core::kNoGlassLayer);
    CHECK(frameGlassWeight(bake, 0, 0, 55.5f, 65.5f) == 1.0f);
    CHECK(frameGlassWeight(bake, 0, 0, 49.5f, 60.5f) == 1.0f);   // the pane's corner texel
    CHECK(frameGlassWeight(bake, 0, 0, 49.0f, 65.5f) == doctest::Approx(0.5f));   // halfway across its rim
    CHECK(frameGlassWeight(bake, 0, 0, 47.5f, 65.5f) == 0.0f);
    // Mip 1: texel 24 covers columns 48 (wall) and 49 (glass), half glass; texel 28 is inside.
    CHECK(frameGlassWeight(bake, 0, 1, 28.5f, 32.5f) == 1.0f);
    CHECK(frameGlassWeight(bake, 0, 1, 24.5f, 32.5f) == doctest::Approx(128.0f / 255.0f));
    // The glass colour is the look the owner approved.
    const uint8_t* pane = &bake.levels[0][(65 * N + 55) * 4];
    CHECK(pane[0] == mc2::vegetation::kGlassFillRgb[0]);
    CHECK(pane[1] == mc2::vegetation::kGlassFillRgb[1]);
    CHECK(pane[2] == mc2::vegetation::kGlassFillRgb[2]);
    CHECK(pane[3] == 255);

    // Albedo layers: every byte of every level is what the bake wrote before the mask layers were appended.
    for (uint32_t lvl = 0; lvl < bake.levels.size(); ++lvl) {
        const uint32_t e = mc2::prop_lit_core::glassMipExtent(N, lvl);
        const size_t layerBytes = static_cast<size_t>(e) * e * 4;
        REQUIRE(bake.levels[lvl].size() == layerBytes * bake.layers);
        for (size_t k = 0; k < 2; ++k) {
            const uint64_t before = layerHash(bake.albedoOnly[lvl], k, layerBytes), after = layerHash(bake.levels[lvl], k, layerBytes);
            CHECK(before == after);
            if (lvl == 0) std::fprintf(stderr, "[GLASS_ALBEDO_HASH] layer=%zu before=%016llx after=%016llx\n", k,
                                       static_cast<unsigned long long>(before), static_cast<unsigned long long>(after));
        }
    }

    // A cached array gives the same mask layers as the fresh bake: the codec round trip, the header's layer count, the map.
    mc2tex::TextureArrayCpu fresh{N, N, bake.layers, mc2tex::kVkFormatRgba8Unorm, bake.levels};
    const auto bytes = mc2tex::encodeTextureArray(77, fresh);
    mc2tex::TextureArrayCpu cached{N, N, static_cast<uint32_t>(mc2cache::getLE(bytes, 32, 8)), mc2tex::kVkFormatRgba8Unorm, {}};
    REQUIRE(mc2tex::decodeTextureArray(77, bytes, cached));
    CHECK(cached.layers == bake.layers);
    CHECK(cached.levels == bake.levels);
    CHECK(mc2::prop_lit_core::glassMaskLayersOf(cached.levels, N, N, cached.layers, 2) == bake.maskLayer);
    // An array whose trailing layer is not a mask set (an owner out of range) is refused, so the bake runs fresh.
    auto broken = cached.levels;
    broken[0][static_cast<size_t>(2) * N * N * 4 + 1] = 9;
    CHECK(mc2::prop_lit_core::glassMaskLayersOf(broken, N, N, cached.layers, 2).empty());

    // The packet row word: the fringe bit survives the glass layer, and "none" is 0 above the fringe bit.
    CHECK(mc2::prop_lit_core::packFringeGlass(0, -1) == 0);
    CHECK(mc2::prop_lit_core::packFringeGlass(1, -1) == 1);
    CHECK(mc2::prop_lit_core::glassLayerOf(mc2::prop_lit_core::packFringeGlass(0, 2) | 1) == 2);
    CHECK(mc2::prop_lit_core::fringeOf(mc2::prop_lit_core::packFringeGlass(0, 2) | 1) == 1);
    CHECK(mc2::prop_lit_core::fringeOf(mc2::prop_lit_core::packFringeGlass(0, 2)) == 0);
}

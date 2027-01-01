#include "doctest.h"
#include "../../GameOS/gameos/terrain_field_store.h"
#include "../../GameOS/gameos/vulkan_terrain_spec_key.h"
#include "../../GameOS/gameos/vulkan_terrain_lean.h"
#include "../../RenderCore/gpu_abi/GpuTerrainFrameUBO.h"
#include <atomic>
#include <memory>
#include <set>
#include <thread>

using namespace mc2::terrain;
using Pipe = std::unique_ptr<int>;
using Table = TerrainSpecVariants<Pipe>;

TEST_CASE("terrain_spec/cooked cliff displacement requires white alpha through the final mip") {
    mc2terrain::TerrainFieldStore store;
    RenderCore::KtxImage layer;
    layer.width = layer.height = 2;
    layer.vkFormat = mc2terrain::ColormapAtlas::kRgba8;
    layer.mipCount = 2;
    layer.mipByteOffsets = {0, 16};
    layer.pixels.resize(20, 0);
    std::vector<RenderCore::KtxImage> layers(6, layer);
    for (size_t i = 3; i < layers[5].pixels.size(); i += 4) layers[5].pixels[i] = 255;
    REQUIRE(store.setMaterialNormals(layers));
    CHECK(store.materialNormals().cliffDisplacementFlat);
    const auto version = store.materialNormals().version;

    layers[5].pixels.back() = 254;
    REQUIRE(store.setMaterialNormals(layers));
    CHECK(store.materialNormals().version != version);
    CHECK_FALSE(store.materialNormals().cliffDisplacementFlat);

    layer.pixels.assign(20, 255);
    layers.assign(5, layer);
    REQUIRE(store.setMaterialNormals(layers));
    CHECK_FALSE(store.materialNormals().cliffDisplacementFlat);

    layer.vkFormat = mc2terrain::ColormapAtlas::kBc7Unorm;
    layer.isCompressed = true;
    layer.blockSizeBytes = 16;
    layer.pixels.assign(32, 255); // one block per mip
    layers.assign(6, layer);
    REQUIRE(store.setMaterialNormals(layers));
    CHECK_FALSE(store.materialNormals().cliffDisplacementFlat);
}

TEST_CASE("terrain_spec/fallback checks only the uploaded cliff slot") {
    constexpr size_t layerBytes = 8;
    std::vector<uint8_t> pixels(5 * layerBytes, 0);
    // An absent sixth slot is uploaded as flat normals.
    pixels.insert(pixels.end(), {128, 128, 255, 255, 128, 128, 255, 255});
    CHECK(mc2terrain::flatCliffSlots(pixels, layerBytes));
    pixels.back() = 254;
    CHECK_FALSE(mc2terrain::flatCliffSlots(pixels, layerBytes));
}

static TerrainFrameUBO shipping() {
    TerrainFrameUBO u{};
    u.colormapReady = u.detailReady = u.visualMode = 2;
    u.useCement = u.useTransitionMask = u.lightingEnabled = u.enableShadows = u.detailEnabled = u.shorelineOn = 1;
    u.concreteDetail = 3;
    return u;
}
TEST_CASE("terrain_spec/mission-fixed quality states key the pipeline") {
    auto u = shipping();
    const auto base = terrainSpecKey(u);
    CHECK(base.qualityValues() == std::array<int32_t,3>{{0,0,0}});
    auto v = u; v.bakedDetail = 15; CHECK(terrainSpecKey(v) != base); CHECK(terrainSpecKey(v).qualityValues()[0] == 1);
    v = u; v.groundAoShape = 0.5f; CHECK(terrainSpecKey(v) != base); CHECK(terrainSpecKey(v).qualityValues()[1] == 1);
    v = u; v.groundAoMaterial = 0.5f; CHECK(terrainSpecKey(v) != base); CHECK(terrainSpecKey(v).qualityValues()[2] == 1);
    v = u; v.concreteDetail = 3; auto f = v; f.concreteDetail = 3 | 32;   // flat cliff displacement: own quality bit, key stays valid
    CHECK(terrainSpecKey(f).valid()); CHECK(terrainSpecKey(f) != terrainSpecKey(v)); CHECK(terrainSpecKey(f).cliffFlat() == 1); CHECK(terrainSpecKey(v).cliffFlat() == 0);
    CHECK(terrainSpecKey(f).values() == terrainSpecKey(v).values());
    v = u; v.bakedDetail = 15; auto w = v; w.bakedDetail = 3; CHECK(terrainSpecKey(v) == terrainSpecKey(w));
}
TEST_CASE("terrain_spec/every concrete flag combination is valid and round trips") {
    auto u = shipping();
    std::set<std::pair<uint64_t, uint32_t>> seen;
    for (int cd = 0; cd < 64; ++cd) {
        u.concreteDetail = cd;
        const auto k = terrainSpecKey(u);
        REQUIRE(k.valid());
        CHECK(k.values()[8] == (cd & ~32));      // spec ID 28 gets the full value
        CHECK(k.cliffFlat() == ((cd >> 5) & 1)); // spec ID 37 stays independent
        seen.insert({k.bits, k.quality});
    }
    CHECK(seen.size() == 64);
    u.concreteDetail = 64 | 3; CHECK(terrainSpecKey(u).valid());
    u.concreteDetail = 64 | (6 << 7) | 3; CHECK(terrainSpecKey(u).valid());   // the place number of the worn concrete
    u.concreteDetail = 1024; CHECK_FALSE(terrainSpecKey(u).valid());
    u.concreteDetail = -1; CHECK_FALSE(terrainSpecKey(u).valid());
}
TEST_CASE("terrain_spec/only the legacy shore band consumes the mask") {
    auto u = shipping();
    for (int mode : {0, 1, 2, 3}) {
        u.shorelineOn = mode;
        auto masked = u; masked.shorelineHasMask = 1;
        CHECK((terrainSpecKey(u) != terrainSpecKey(masked)) == (mode == 1));
    }
}
TEST_CASE("terrain_spec/key separates every shader state and round trips") {
    auto u = shipping();
    const auto key = terrainSpecKey(u);
    CHECK(key.values() == std::array<int32_t,12>{{2,1,1,0,1,1,1,2,3,2,1,0}});
    int32_t TerrainFrameUBO::* fields[] = {&TerrainFrameUBO::colormapReady,
        &TerrainFrameUBO::useCement, &TerrainFrameUBO::useTransitionMask, &TerrainFrameUBO::cementDiagConnect,
        &TerrainFrameUBO::lightingEnabled, &TerrainFrameUBO::enableShadows, &TerrainFrameUBO::detailEnabled,
        &TerrainFrameUBO::detailReady, &TerrainFrameUBO::concreteDetail, &TerrainFrameUBO::visualMode,
        &TerrainFrameUBO::shorelineOn, &TerrainFrameUBO::shorelineHasMask, &TerrainFrameUBO::csmDebugMode};
    for (auto field : fields) { auto changed = u; changed.*field ^= 1; CHECK(terrainSpecKey(changed) != key); }
    CHECK(terrainSpecKey(u, true) != key);
    CHECK(terrainSpecKey(u, false, {}, true) != key);   // an active scene debug view selects the debug-on variant
    CHECK(terrainSpecKey(u, false, {}, true).debugView() == 1);
    CHECK(key.debugView() == 0);
    for (unsigned i = 0; i < 3; ++i) {
        std::array<uint32_t, 3> formats{}; formats[i] = 1;
        CHECK(terrainSpecKey(u, false, formats) != key);
    }
    auto v = u;
    for (int lighting : {0,1}) for (int detail : {0,1}) {
        v = u; v.lightingEnabled = lighting; v.detailEnabled = detail;
        auto w = v; w.enableShadows = 0; CHECK(terrainSpecKey(v) != terrainSpecKey(w));
        w = v; w.concreteDetail = 0; CHECK(terrainSpecKey(v) != terrainSpecKey(w));
    }
    for (auto field : fields) for (int value : {-1,4}) {
        if (field == &TerrainFrameUBO::csmDebugMode) continue; // full signed 32-bit domain
        if (field == &TerrainFrameUBO::concreteDetail && value == 4) continue; // 4 is the arid flag, valid since the extra bits are carried in quality
        v = u; v.*field = value; CHECK_FALSE(terrainSpecKey(v).valid());
    }
    v = u; v.csmDebugMode = -1; CHECK(terrainSpecKey(v).valid()); CHECK(terrainSpecKey(v) != key);
    std::set<uint64_t> keys;
    for (int color = 0; color < 3; ++color) for (int detail = 0; detail < 3; ++detail)
    for (int concrete : {0,1,3}) for (int visual : {0,2}) {
        v = u; v.colormapReady = color; v.detailReady = detail; v.concreteDetail = concrete; v.visualMode = visual;
        const auto k = terrainSpecKey(v); const auto a = k.values();
        uint32_t bits = 0;
        for (unsigned i = 0; i < a.size(); ++i) bits |= static_cast<uint32_t>(a[i]) << (2*i);
        CHECK(bits == k.bits); keys.insert(k.bits);
    }
    CHECK(keys.size() == 54);
}
static auto retire = [](Pipe&& p) { p.reset(); };
static auto launch = [](auto job) { return std::async(std::launch::async, std::move(job)); };
template<class Compile> static Pipe* tick(Table& t, TerrainSpecKey k, Compile compile) {
    return t.select(k, true, compile, retire, launch);
}
template<class Compile> static void stable(Table& t, TerrainSpecKey k, Compile compile) {
    for (int i = 0; i < 30; ++i) tick(t, k, compile);
}
// Poll only on the test thread; production select never waits for a compile.
template<class Compile> static Pipe* finish(Table& t, TerrainSpecKey k, Compile compile) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    Pipe* result = nullptr;
    do { std::this_thread::yield(); result = tick(t, k, compile); }
    while (t.compiling() && std::chrono::steady_clock::now() < deadline);
    REQUIRE_FALSE(t.compiling());
    return result;
}
TEST_CASE("terrain_spec/a saturated pool delays promotion without failing the variant") {
    Table t;
    auto busy = [](auto job) { return std::future<decltype(job())>{}; };
    auto compile = [] { return std::make_unique<int>(7); };
    for (int i = 0; i < 30; ++i) CHECK_FALSE(t.select({1}, true, compile, retire, busy));
    CHECK_FALSE(t.compiling());
    CHECK_FALSE(t.failed());
    CHECK_FALSE(tick(t, {1}, compile));
    CHECK_FALSE(t.compiling());
    stable(t, {1}, compile);
    REQUIRE(finish(t, {1}, compile));
}
TEST_CASE("terrain_spec/readiness flaps both views including during compile") {
    for (bool reflection : {false,true}) {
        (void)reflection; // independent per-island tables in the two views
        Table t; auto u = shipping(); auto ready = terrainSpecKey(u);
        u.enableShadows = 0; auto unready = terrainSpecKey(u);
        std::atomic<int> calls{0};
        auto compile = [&] { ++calls; return std::make_unique<int>(7); };
        for (int i = 0; i < 29; ++i) CHECK(tick(t, ready, compile) == nullptr);
        CHECK(calls == 0);
        tick(t, ready, compile); REQUIRE(finish(t, ready, compile));
        CHECK(calls == 1);
        CHECK(tick(t, unready, compile) == nullptr);
        REQUIRE(tick(t, ready, compile)); CHECK(calls == 1);
        std::promise<void> release; auto gate = release.get_future().share();
        auto blocked = [&, gate] { ++calls; gate.wait(); return std::make_unique<int>(8); };
        stable(t, unready, blocked); REQUIRE(t.compiling());
        REQUIRE(tick(t, ready, compile));
        release.set_value(); REQUIRE(finish(t, ready, compile));
        REQUIRE(tick(t, unready, compile)); CHECK(calls == 2);
        REQUIRE(tick(t, ready, compile)); CHECK(calls == 2);
    }
}
TEST_CASE("terrain_spec/sticky compile failure and stale generation") {
    const auto k = terrainSpecKey(shipping());
    SUBCASE("failure stays generic") {
        Table t; std::atomic<int> calls{0};
        auto fail = [&]() -> Pipe { ++calls; return {}; };
        stable(t, k, fail); CHECK(finish(t, k, fail) == nullptr); CHECK(t.failed());
        stable(t, k, fail); CHECK(calls == 1);
    }
    SUBCASE("stale completion retired") {
        Table t; std::promise<void> release; auto gate = release.get_future().share();
        unsigned retired = 0;
        auto countRetire = [&](Pipe&& p) { REQUIRE(p); CHECK(*p == 1); ++retired; p.reset(); };
        auto compile = [gate] { gate.wait(); return std::make_unique<int>(1); };
        stable(t, k, compile); t.invalidate(countRetire); CHECK(retired == 0); release.set_value();
        // Disable new launches while draining the stale completion.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do { t.select(k, false, compile, countRetire, launch); std::this_thread::yield(); }
        while (t.compiling() && std::chrono::steady_clock::now() < deadline);
        REQUIRE_FALSE(t.compiling()); CHECK_FALSE(t.failed());
        CHECK(retired == 1);
        CHECK(tick(t, k, compile) == nullptr);
    }
}
TEST_CASE("terrain_spec/teardown drains compiling worker before input destruction") {
    auto input = std::make_shared<int>(42); std::weak_ptr<int> weak = input;
    auto table = std::make_unique<Table>();
    std::promise<void> release; auto gate = release.get_future().share();
    auto compile = [input, gate] { gate.wait(); return std::make_unique<int>(*input); };
    stable(*table, terrainSpecKey(shipping()), compile);
    auto destroy = std::async(std::launch::async, [t = std::move(table)]() mutable { t.reset(); });
    CHECK(destroy.wait_for(std::chrono::seconds(0)) == std::future_status::timeout);
    release.set_value(); destroy.get(); CHECK(*input == 42); CHECK_FALSE(weak.expired());
}
TEST_CASE("terrain_spec/four entry LRU retires only the least recently used") {
    Table t; int calls = 0, retired = 0;
    auto compile = [&] { return std::make_unique<int>(++calls); };
    auto select = [&](TerrainSpecKey k) { return t.select(k, true, compile, [&](Pipe&& p) { ++retired; p.reset(); }, launch); };
    for (uint32_t i = 1; i <= 4; ++i) { stable(t, {i}, compile); REQUIRE(finish(t, {i}, compile)); }
    REQUIRE(select({1})); CHECK(calls == 4);
    // The fifth completion uses the owner retirement callback.
    for (int i = 0; i < 30; ++i) select({5});
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (t.compiling() && std::chrono::steady_clock::now() < deadline) { select({5}); std::this_thread::yield(); }
    REQUIRE_FALSE(t.compiling()); CHECK(retired == 1);
    REQUIRE(select({1})); CHECK(select({2}) == nullptr); CHECK(calls == 5);
    CHECK(t.select({1}, false, compile, retire, launch) == nullptr);
}

TEST_CASE("terrain_spec/invalidation retires cached entries and invalid keys stay generic") {
    Table t; int retired = 0;
    auto compile = [] { return std::make_unique<int>(1); };
    const auto key = terrainSpecKey(shipping());
    stable(t, key, compile); REQUIRE(finish(t, key, compile));
    t.invalidate([&](Pipe&& p) { ++retired; p.reset(); });
    CHECK(retired == 1); CHECK(tick(t, key, compile) == nullptr);
    const TerrainSpecKey invalid{uint64_t{1} << 25};
    stable(t, invalid, compile); CHECK_FALSE(t.compiling()); CHECK(tick(t, invalid, compile) == nullptr);
}
TEST_CASE("terrain_spec/lean keeps the steep code on a diagonal slope") {
    namespace lean = vk_terrain_detail::lean;
    std::vector<float> h(16); for (int i = 0; i < 16; ++i) h[i] = 64.0f * (i % 4 + i / 4);   // 0.5 rise per step in x and in y: nz 0.816
    lean::Inputs in; in.heights = h.data(); in.side = 4;
    CHECK((lean::allowedByGround(1, 1, in) & lean::kSteep) == 0);
}
TEST_CASE("terrain_spec/lean a removed static gives its quads back and touches only the patches under it") {
    namespace lean = vk_terrain_detail::lean;
    constexpr int quads = 32; constexpr float half = quads * 64.0f;
    std::vector<uint8_t> with, without;
    lean::treeMask(with, quads, half, {}); without = with;
    lean::addCasters(with, quads, half, {{-half + 10, half - 300, -half + 300, half - 10}});   // quads 0..2 of rows 0..2
    lean::addCasters(without, quads, half, {});
    CHECK((with[0] & lean::kRaysStatic) == 0); CHECK(without[0] == lean::kAll); CHECK(with[quads * 20 + 20] == lean::kAll);
    CHECK(lean::windowDiffers(with, without, quads, 0, 0, 8, 8));
    CHECK_FALSE(lean::windowDiffers(with, without, quads, 8, 8, 8, 8));
    CHECK_FALSE(lean::windowDiffers(with, without, quads, -16, 0, 8, 8));   // off the map
}
TEST_CASE("terrain_spec/lean indices copied from one map's patch mesh are not taken for the next map's") {
    vk_terrain_detail::lean::MeshCopy copy;
    CHECK_FALSE(copy.of(1, 38400));   // nothing copied yet
    copy = {1, 38400};
    CHECK(copy.of(1, 38400));
    CHECK_FALSE(copy.of(2, 38400));   // same block, same count, other diagonals: the striped ground of a campaign's later missions
}

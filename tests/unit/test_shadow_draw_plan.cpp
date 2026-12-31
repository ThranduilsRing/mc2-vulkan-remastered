// Shadow draw ring planning: every draw is placed (chunks grow instead of truncating) and no multi-draw exceeds the indirect count limit.
#include "doctest.h"

#include "shadow_draw_plan.h"

using namespace mc2vk;

static uint64_t total(const std::vector<DrawPiece>& v) { uint64_t t = 0; for (const auto& p : v) t += p.count; return t; }

TEST_CASE("draw plan: a list that fits the chunk is one piece") {
    uint32_t chunk = 0, cursor = 10;
    const auto p = planDrawPieces(100, 1000, 65535, chunk, cursor);
    REQUIRE(p.size() == 1);
    CHECK(p[0].chunk == 0); CHECK(p[0].first == 10); CHECK(p[0].count == 100);
    CHECK(cursor == 110);
}

TEST_CASE("draw plan: exhausting the chunk moves to the next one and keeps every draw") {
    uint32_t chunk = 0, cursor = 0;
    const auto a = planDrawPieces(300, 256, 65535, chunk, cursor);   // two passes share a ring: the first nearly fills it
    CHECK(total(a) == 300);
    const auto b = planDrawPieces(300, 256, 65535, chunk, cursor);
    CHECK(total(b) == 300);
    for (const auto* v : {&a, &b}) for (const auto& pc : *v) CHECK(pc.first + pc.count <= 256);
    CHECK(chunk == 2);   // 600 draws over 256-record chunks
}

TEST_CASE("draw plan: no piece exceeds the indirect draw count limit") {
    uint32_t chunk = 0, cursor = 0;
    const auto p = planDrawPieces(65536, 1u << 17, kMinMaxDrawIndirectCount, chunk, cursor);   // fits the bake's 131072 ring, not one call
    CHECK(total(p) == 65536);
    for (const auto& pc : p) CHECK(pc.count <= kMinMaxDrawIndirectCount);
    CHECK(p.size() == 2);
    CHECK(p[1].first == p[0].first + p[0].count);   // the second call starts where the first ended
}

TEST_CASE("draw plan: an empty list or empty ring plans nothing") {
    uint32_t chunk = 0, cursor = 0;
    CHECK(planDrawPieces(0, 256, 65535, chunk, cursor).empty());
    CHECK(planDrawPieces(5, 0, 65535, chunk, cursor).empty());
}

// Trigger: GameOS/gameos/vulkan_terrain_lean.h (MC2_TERRAIN_LEAN mover reach).
#include "vulkan_terrain_lean.h"
TEST_CASE("lean ground drops mover terms only when every mover caster is known") {
    using namespace vk_terrain_detail::lean;
    CHECK(leanMoversKnown(true, false));
    CHECK_FALSE(leanMoversKnown(true, true));    // the raster mover map has casters no list holds
    CHECK_FALSE(leanMoversKnown(false, false));
    // Without ray shadows no quad may drop its mover terms, yet open ground still gets a lean class (it all drew full before).
    CHECK(classOf(kAll & ~kRays, true) == 0);
    CHECK(classOf(kAll & ~kRays, false) == 1);
    CHECK(classOf(kAll & ~kRays & ~kShore, false) == 2);
    CHECK(classOf(kAll & ~kRays & ~kSteep, false) == 0);
    for (const uint32_t removed : classes(false)) CHECK((removed & kRays) == 0);
    const auto r = reachRect(2990.0f, 2990.0f, 3010.0f, 3010.0f, 100.0f, 0.0f, 1.0f);   // a mover far from the map centre
    CHECK(r[0] < 2990.0f);
    CHECK(r[2] > 3010.0f);
    CHECK(r[0] > 2000.0f);
    CHECK(reachRect(0.0f, 0.0f, 0.0f, 0.0f, 100.0f, 0.0f, 0.05f, 2048.0f)[2] == 2016.0f);   // low sun: a mover's shadow goes past 512
}
TEST_CASE("lean ground keeps the shore part under water with the shore effects off") {
    using namespace vk_terrain_detail::lean;
    const std::vector<float> h(16, -2.0f);
    Inputs in; in.heights = h.data(); in.side = 4; in.waterZ = 0.0f; in.shoreOn = false;
    CHECK((allowedByGround(1, 1, in) & kShore) == 0);
}

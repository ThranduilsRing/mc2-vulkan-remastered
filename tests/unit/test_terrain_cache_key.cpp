#include "doctest.h"
#include "terrain_cache_key.h"
#include "RenderCore/GpuResidencyPolicy.h"

// Trigger: mclib/terrain_cache_key.h or mclib/terrtxm.cpp.
TEST_CASE("terrain composite cache reuses unchanged inputs and invalidates edits") {
    auto key = [](mc2::save::Bytes tile, std::string_view recipe = "txm-composite-v1",
                  mc2::save::Bytes mask = {7}, mc2::save::Bytes fit = {9}) {
        mc2::TerrainCacheKey inputs(recipe);
        inputs.add("terrain.fit", fit);
        inputs.add("64/cement.tga", { });
        inputs.add("64mask/mask.tga", mask);
        inputs.add("256overlays/runway0000.tga", tile);
        return inputs.key();
    };
    const auto cached = key({1, 2, 3});
    CHECK(cached == key({1, 2, 3})); // Same bytes reuse, even after a timestamp-only touch.
    CHECK(cached != key({1, 8, 3})); // Same size/mtime content edit still rebuilds.
    CHECK(cached != key({1, 2, 3, 4}));
    CHECK(cached != key({1, 2, 3}, "txm-composite-v2"));
    CHECK(cached != key({1, 2, 3}, "txm-composite-v1", {8}));
    CHECK(cached != key({1, 2, 3}, "txm-composite-v1", {7}, {10}));
    CHECK(cached != key({})); // Removed source.
}

// Trigger: RenderCore/GpuResidencyPolicy.h or GameOS/gameos/vulkan_terrain_cache.cpp (1185).
TEST_CASE("terrain material cache: the game's whole limit decides, a mid-mission rebuild keeps it") {
    using namespace RenderCore;
    // High needs a 2 GiB limit, Low keeps it at 1792 MiB; a 4 GB card's rebuild (little free, large limit) keeps it. Arguments: applied shadow
    // quality, texture tier, limit, headroom, driver free.
    CHECK_FALSE(terrainCacheMemoryEligible(2, 2, 1792 * gpuMiB, 1792 * gpuMiB, 20480 * gpuMiB));
    CHECK(terrainCacheMemoryEligible(0, 0, 1792 * gpuMiB, 1792 * gpuMiB, 20480 * gpuMiB));
    CHECK_FALSE(terrainCacheMemoryEligible(2, 0, 1792 * gpuMiB, 1792 * gpuMiB, 20480 * gpuMiB));   // Low asked, High still applied until restart
    CHECK_FALSE(terrainCacheMemoryEligible(0, 0, 768 * gpuMiB, 768 * gpuMiB, 20480 * gpuMiB));
    CHECK(terrainCacheMemoryEligible(2, 2, 3686 * gpuMiB, 600 * gpuMiB, 1050 * gpuMiB));
    CHECK_FALSE(terrainCacheMemoryEligible(2, 2, 3686 * gpuMiB, 513 * gpuMiB, 1050 * gpuMiB));
    CHECK_FALSE(terrainCacheMemoryEligible(2, 2, 3686 * gpuMiB, 3686 * gpuMiB, 511 * gpuMiB));
}

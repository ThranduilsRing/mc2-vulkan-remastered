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

TEST_CASE("terrain cache: Low keeps two GiB of headroom for the scene; Medium and High keep the plain reserve") {
    using namespace RenderCore;
    // Shadow quality 0: both the device-local heap and the ledger keep 2 GiB free (the MC2_GPU_BUDGET_MB=1792 run:
    // 1792 MiB is below it, so the 514 MiB of optional arrays go to the scene).
    CHECK_FALSE(terrainCacheMemoryEligible(0, 24 * 1024 * gpuMiB, 1792 * gpuMiB));
    CHECK_FALSE(terrainCacheMemoryEligible(0, 2048 * gpuMiB - 1, 8192 * gpuMiB));
    CHECK_FALSE(terrainCacheMemoryEligible(0, 8192 * gpuMiB, 2048 * gpuMiB - 1));
    CHECK(terrainCacheMemoryEligible(0, 2048 * gpuMiB, 2048 * gpuMiB));
    CHECK(terrainCacheMemoryEligible(0, 24 * 1024 * gpuMiB, 8192 * gpuMiB));
    // Medium and High as before the change: 512 MiB of device-local memory, whatever the ledger holds (it admits each image on its own):
    // a 4 GB card re-creating the island after a scene-format change keeps its near detail.
    for (int quality = 1; quality != 3; ++quality) {
        CHECK(terrainCacheMemoryEligible(quality, 1536 * gpuMiB, 1050 * gpuMiB));
        CHECK(terrainCacheMemoryEligible(quality, 512 * gpuMiB, 0));
        CHECK_FALSE(terrainCacheMemoryEligible(quality, 512 * gpuMiB - 1, 8192 * gpuMiB));
    }
}

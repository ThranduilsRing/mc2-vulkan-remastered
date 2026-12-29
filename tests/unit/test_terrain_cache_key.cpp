#include "doctest.h"
#include "terrain_cache_key.h"
#include "RenderCore/GpuResidencyPolicy.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#ifndef MC2_REPO_ROOT
#define MC2_REPO_ROOT "."
#endif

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

// Trigger: GameOS/gameos/vulkan_terrain_cache.cpp terrainCacheUpdate keys.
TEST_CASE("terrain cache key holds the landed texture views, not only the versions that move first") {
    std::ifstream in(std::filesystem::path(MC2_REPO_ROOT) / "GameOS/gameos/vulkan_terrain_cache.cpp", std::ios::binary);
    std::stringstream all; all << in.rdbuf();
    const std::string src = all.str();
    const size_t hardAt = src.find("Hash hard;"), softAt = src.find("Hash soft;");
    const size_t endAt = src.find("const bool flush = hard.v != c->hardKey;");
    REQUIRE(hardAt != std::string::npos);
    REQUIRE(softAt != std::string::npos);
    REQUIRE(softAt > hardAt);
    REQUIRE(endAt != std::string::npos);
    REQUIRE(endAt > softAt);
    const std::string hard = src.substr(hardAt, softAt - hardAt), soft = src.substr(softAt, endAt - softAt);
    // The version moves when an import is requested; the residency view moves only when the upload lands.
    CHECK((hard.find("s->colormapTexture.view()") != std::string::npos));
    CHECK((soft.find("s->matNormalTexture.view()") != std::string::npos));
    CHECK((soft.find("s->materialTexture.view()") != std::string::npos));
}

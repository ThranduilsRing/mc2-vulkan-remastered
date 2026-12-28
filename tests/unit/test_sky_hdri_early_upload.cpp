// 1484: the mission sky HDRI is asked for right after its decoded CPU copy exists (mission_init_load.cpp), not at the sky
// prewarm, so the upload runs beside the rest of the load. Source pins only: the timing proof is the load log's sky.hdri rows.
#include "doctest.h"
#include <fstream>
#include <sstream>
#include <string>

#ifndef MC2_SKY_SOURCE_ROOT
#error "MC2_SKY_SOURCE_ROOT must name the worktree root"
#endif

static std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_SKY_SOURCE_ROOT) + "/" + rel, std::ios::binary);
    if (!in.good()) return {};
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static std::string between(const std::string& src, const std::string& from, const std::string& to) {
    const size_t a = src.find(from);
    if (a == std::string::npos) return {};
    const size_t b = src.find(to, a);
    if (b == std::string::npos) return {};
    return src.substr(a, b - a);
}

static std::string from(const std::string& src, const std::string& needle) {
    const size_t a = src.find(needle);
    return a == std::string::npos ? std::string() : src.substr(a);
}

static bool has(const std::string& s, const char* needle) {
    return s.find(needle) != std::string::npos;
}

TEST_CASE("sky hdri early upload/asked after the decoded copy and before the sky prewarm, released on every exit") {
    const std::string load = readSource("code/mission_init_load.cpp");
    REQUIRE_FALSE(load.empty());
    const std::string body = between(load, "void Mission::initFinalizeGeometry() {", "\n}\n");
    REQUIRE_FALSE(body.empty());
    const size_t decoded = body.find("GameAdapters::SkyWeather::missionLoaded(");
    const size_t asked = body.find("mc2_vk_sky_hdri_request_early()");
    const size_t prewarm = body.find("mc2PrewarmMissionPipelines()");
    REQUIRE(decoded != std::string::npos);
    REQUIRE(asked != std::string::npos);
    REQUIRE(prewarm != std::string::npos);
    CHECK(decoded < asked);
    CHECK(asked < prewarm);
    CHECK(has(body, "mc2_vk_sky_hdri_early_release()"));
}

TEST_CASE("sky hdri early upload/the request asks without finishLoading and ensure_hdri keeps the barrier") {
    const std::string sky = readSource("GameOS/gameos/vulkan_sky_island.cpp");
    REQUIRE_FALSE(sky.empty());
    const std::string request = between(sky, "extern \"C\" void mc2_vk_sky_hdri_request_early(void) {", "\n}\n");
    REQUIRE_FALSE(request.empty());
    CHECK(has(request, "requestEarlySharedHdri("));
    CHECK_FALSE(has(request, "finishLoading"));

    const std::string ensure = between(sky, "bool ensure_hdri(Island* s, uint64_t generation) {", "\n}\n");
    REQUIRE_FALSE(ensure.empty());
    CHECK(has(ensure, "takeEarlyHdri("));
    CHECK(has(ensure, "sky.hdri.finishLoading"));
    CHECK(has(ensure, "ctx.textures().finishLoading()"));

    const std::string destroy = from(sky, "extern \"C\" void mc2_vk_sky_island_destroy(void) {");
    REQUIRE_FALSE(destroy.empty());
    CHECK(has(destroy, "releaseEarlyHdri()"));
}

TEST_CASE("sky hdri early upload/holder drops the old generation first and keeps the key sky and water share") {
    const std::string hdri = readSource("GameOS/gameos/vk_hdri_source.h");
    REQUIRE_FALSE(hdri.empty());
    const std::string request = between(hdri, "inline void requestEarlySharedHdri(VkPhysicalDevice phys, uint64_t generation) {", "\n}\n");
    REQUIRE_FALSE(request.empty());
    CHECK(has(request, "releaseEarlyHdri();"));
    CHECK(has(request, "acquireSharedHdri("));
    CHECK_FALSE(has(request, "finishLoading"));

    const std::string take = between(hdri, "inline bool takeEarlyHdri(uint64_t generation, SharedHdri& out, const char*& reason) {", "\n}\n");
    REQUIRE_FALSE(take.empty());
    CHECK(has(take, "early.generation != generation"));
    CHECK(has(take, "releaseEarlyHdri()"));
    CHECK(has(take, "out = std::move(early.hdri)"));

    const std::string release = between(hdri, "inline void releaseEarlyHdri() {", "\n}\n");
    REQUIRE_FALSE(release.empty());
    CHECK(has(release, "early.hdri = {};"));

    const std::string water = readSource("GameOS/gameos/vulkan_water_island_images.cpp");
    REQUIRE_FALSE(water.empty());
    CHECK(has(water, "acquireSharedHdri("));
}

// Verbatim production arithmetic, isolated from renderer services by data-only
// providers. Expected IEEE bits were recorded from bf5ffbab1, before the rewrite.
// This characterizes the query; it does not claim the native mesh is identical.
#include <cmath>
#include <algorithm>
#include <stuff/stuff.hpp>
#include "mathfunc.h"
#include "Gates/gate.h"
#include "Gates/render_options.h"
#include "mc2fmt.h"
#include "doctest.h"
#include "../../tools/mc2_modlint/modlint_input.h"
#include <map>
#include <sstream>
#include <array>
#include <bit>
#include <cstdint>
#include <fstream>
#include <functional>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

#undef gosASSERT
#undef PAUSE
#define gosASSERT(condition) REQUIRE((condition))
#define PAUSE(message) FAIL("query's legacy coordinate assertion fired")

namespace height_compat {
using States = std::map<std::string, std::vector<uint32_t>>;
using Corpus = std::map<std::string, States>;
struct Fixture { std::vector<glm::vec3> positions; Corpus expectedBits; };

Fixture loadFixture(std::istream& input) {
    std::ostringstream text;
    text << input.rdbuf();
    bool ok = false;
    const auto root = parseModlintJson(text.str(), &ok);
    REQUIRE(ok);
    auto need = [](const MlJson& object, std::string_view key) {
        const auto* value = object.find(std::string(key).c_str());
        REQUIRE(value != nullptr);
        return value;
    };
    Fixture fixture;
    for (const auto& position : need(root, "positions")->arr) {
        REQUIRE(position.arr.size() == 3);
        fixture.positions.emplace_back(static_cast<float>(position.arr[0].n),
            static_cast<float>(position.arr[1].n), static_cast<float>(position.arr[2].n));
    }
    for (const auto& [mode, states] : need(root, "expected_bits")->obj) {
        for (const auto& [state, values] : states.obj) {
            auto& bits = fixture.expectedBits[mode][state];
            for (const auto& value : values.arr) {
                REQUIRE(value.type == MlJson::Num);
                REQUIRE((value.n >= 0 && value.n < 4294967296.0));
                REQUIRE(std::floor(value.n) == value.n);
                bits.push_back(static_cast<uint32_t>(value.n));
            }
        }
    }
    REQUIRE(fixture.positions.size() == 143);
    REQUIRE(fixture.expectedBits.size() == 4);
    return fixture;
}
struct TerrainColorMap {
    unsigned char* cpuColorMap = nullptr;
    int cpuColorMapSize = 0;
    unsigned char* cpuDispAlpha = nullptr;
    int cpuDispAlphaSize = 0;
};
struct PostcompVertex { float elevation = 0; glm::vec3 vertexNormal{0, 0, 1}; };
using PostcompVertexPtr = PostcompVertex*;
// Only data layout/providers are substituted; vector math and all query
// expressions, including casts and option caching, come from production.
struct Terrain {
    static constexpr long verticesBlockSide = 20;
    static constexpr float worldUnitsPerVertex = 128.0f;
    static constexpr float oneOverWorldUnitsPerVertex = 1.0f / worldUnitsPerVertex;
    static inline long blocksMapSide = 1, realVerticesMapSide = 20;
    static inline float worldUnitsMapSide = 2560.0f;
    static inline float oneOverWorldUnitsMapSide = 1.0f / worldUnitsMapSide;
    static inline float waterElevation = 0.0f;
    static inline glm::vec3 mapTopLeft3d{-1280, 1280, 0};
    static inline TerrainColorMap* terrainTextures2 = nullptr;
    static bool IsValidTerrainPosition(glm::vec3 position);
    std::function<float(const glm::vec3&)> height;
    float water = 0;
    float getTerrainElevation(const glm::vec3& position) { return height(position); }
    float getWaterElevation() { return water; }
};
#include "terrain_height_valid.inc"
inline Terrain* land = nullptr;
inline float gos_GetTerrainPhongAlpha() { return 0.65f; }
inline float gos_GetTerrainDisplaceScale() { return 2.0f; }
inline float gos_GetTerrainDetailTiling() { return 7.25f; }
constexpr int BOTTOMRIGHT = 0, BOTTOMLEFT = 1;
struct QueryData {
    PostcompVertexPtr blocks = nullptr;
    Stuff::Vector2DOf<float> topLeftVertex{0, 0};
};
#define HEIGHT_QUERY_CLASS struct MapData : QueryData { float terrainElevation(long, long); float terrainElevation(const glm::vec3&); };
// Separate process-static option caches, exactly as separate engine launches
// with CpuPhongRetire true/false and retained/freed CPU art would produce.
namespace defaults {
HEIGHT_QUERY_CLASS
#include "terrain_height_queries.inc"
}
namespace phong {
HEIGHT_QUERY_CLASS
#include "terrain_height_queries.inc"
}
namespace displacement {
HEIGHT_QUERY_CLASS
#include "terrain_height_queries.inc"
}
namespace combined {
HEIGHT_QUERY_CLASS
#include "terrain_height_queries.inc"
}
#undef HEIGHT_QUERY_CLASS
namespace TerrainRuntime {
#include "terrain_height_runtime.inc"
}

template<class Query>
States observe(const Fixture& fixture, bool retirePhong, bool retainArt) {
    auto options = mc2::options::current();
    options.cpuPhongRetire = retirePhong;
    mc2::options::publish(options);
    std::vector<PostcompVertex> vertices(400);
    for (int y = 0; y < 20; ++y) for (int x = 0; x < 20; ++x) {
        auto& v = vertices[y * 20 + x];
        v.elevation = float((x * x * 7 + y * 11 + x * y * 3) % 113) - 23.25f;
        v.vertexNormal = glm::normalize(glm::vec3(float(x % 3) * 0.17f, float(y % 5) * -0.11f, 1));
    }
    Query query;
    query.blocks = vertices.data();
    Terrain terrain;
    terrain.height = [&](const glm::vec3& p) { return query.terrainElevation(p); };
    land = &terrain;
    std::array<unsigned char, 16> color{72, 98, 120, 255, 65, 90, 130, 255,
                                      70, 100, 140, 255, 60, 95, 125, 255};
    std::array<unsigned char, 4> alpha{0, 64, 192, 255};
    TerrainColorMap material{retainArt ? color.data() : nullptr, 2, retainArt ? alpha.data() : nullptr, 2};
    Terrain::terrainTextures2 = &material;
    std::vector<float> saved;
    for (const auto& v : vertices) saved.push_back(v.elevation);
    States result;
    auto bits = [](float value) { return std::bit_cast<uint32_t>(value); };
    for (const auto* state : {"base", "height_edit", "water_change", "reload_height_bytes"}) {
        if (std::string_view(state) == "height_edit") vertices[10 * 20 + 10].elevation -= 21.375f;
        if (std::string_view(state) == "water_change") terrain.water = 47.125f;
        if (std::string_view(state) == "reload_height_bytes") {
            for (size_t i = 0; i < saved.size(); ++i) vertices[i].elevation = saved[i];
            terrain.water = 0;
        }
        std::vector<uint32_t> row;
        for (const auto& p : fixture.positions) {
            const uint32_t expected = bits(query.terrainElevation(p));
            CHECK(bits(TerrainRuntime::sampleGameplayHeight(p)) == expected);
            CHECK(bits(TerrainRuntime::groundElevation(p)) == expected);
            CHECK(bits(TerrainRuntime::sampleVisualHeight(p)) == expected);
            CHECK(bits(TerrainRuntime::decalElevation(p)) == expected);
            CHECK(bits(TerrainRuntime::sampleWaterLevel(p)) == bits(terrain.water));
            query.topLeftVertex.x = -3;
            query.topLeftVertex.y = 5;
            CHECK(bits(query.terrainElevation(p)) == expected);
            query.topLeftVertex.x = query.topLeftVertex.y = 0;
            row.push_back(expected);
        }
        for (int y = 0; y < 20; ++y) for (int x = 0; x < 20; ++x) {
            CHECK(bits(query.terrainElevation(y, x)) == bits(vertices[y * 20 + x].elevation));
            row.push_back(bits(query.terrainElevation(y, x)));
        }
        result[state] = std::move(row);
    }
    CHECK(result["base"] != result["height_edit"]);
    CHECK(result["height_edit"] == result["water_change"]);
    CHECK(result["base"] == result["reload_height_bytes"]);
    land = nullptr;
    Terrain::terrainTextures2 = nullptr;
    CHECK(bits(TerrainRuntime::sampleGameplayHeight({0, 0, 0})) == bits(0.0f));
    CHECK(bits(TerrainRuntime::groundElevation({0, 0, 0})) == bits(0.0f));
    CHECK(bits(TerrainRuntime::decalElevation({0, 0, 0})) == bits(0.0f));
    return result;
}
} // namespace height_compat

TEST_CASE("TerrainHeightCompat/visual bake and near plane ridge") {
    using namespace height_compat;
    Terrain terrain;
    terrain.height = [](const glm::vec3&) { return 7.0f; };
    land = &terrain;
    const auto origin = Terrain::mapTopLeft3d;
    const glm::vec3 eye = origin + glm::vec3(0, -32, 0);
    const glm::vec3 nearOffsets[4] = {{32, 32, -4}, {96, 32, -4}, {32, -32, 4}, {96, -32, 4}};
    TerrainRuntime::setCpuVisualHeight(nullptr, 0);
    CHECK(TerrainRuntime::sampleVisualHeight(eye) == 7.0f);
    CHECK(TerrainRuntime::cameraClearanceHeight(eye, nearOffsets, 10) == 17.0f);
    float bake[16] = {0, 0, 0, 0, 0, 20, 80, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    TerrainRuntime::setCpuVisualHeight(bake, 4);
    const auto midpoint = origin + glm::vec3(48, -32, 0);
    CHECK(TerrainRuntime::sampleVisualHeight(midpoint) == 50.0f);
    CHECK(TerrainRuntime::decalElevation(midpoint) == 50.0f);
    CHECK(TerrainRuntime::sampleGameplayHeight(midpoint) == 7.0f);
    CHECK(TerrainRuntime::groundElevation(midpoint) == 7.0f);
    CHECK(TerrainRuntime::sampleVisualHeight(origin + glm::vec3(96, -32, 0)) == 0.0f);
    CHECK(TerrainRuntime::sampleVisualHeight(origin + glm::vec3(-1, 0, 0)) == 7.0f);
    const float floor = TerrainRuntime::cameraClearanceHeight(eye, nearOffsets, 10);
    CHECK(floor == 94.0f);
    // The ridge at (64,-32) is between corners, and the plane slopes down 4 wu.
    CHECK(floor - 4 >= 80 + 10);
    Terrain::waterElevation = 120;
    CHECK(TerrainRuntime::cameraClearanceHeight(eye, nearOffsets, 10) == 134.0f);
    Terrain::waterElevation = 0;
    TerrainRuntime::setCpuVisualHeight(nullptr, 0);
    CHECK(TerrainRuntime::sampleVisualHeight(midpoint) == 7.0f);
    land = nullptr;
    CHECK(TerrainRuntime::sampleVisualHeight(midpoint) == 0.0f);
}

TEST_CASE("contact pick: visual sampler uses accepted 4x bake and clears on unload") {
    using namespace height_compat;
    Terrain terrain;
    terrain.height = [](const glm::vec3&) { return 17.0f; };
    land = &terrain;
    const glm::vec3 corner = Terrain::mapTopLeft3d;
    const glm::vec3 middle = corner + glm::vec3(16, -16, 0);
    const float bake[4] = {20, 40, 60, 80};
    TerrainRuntime::setCpuVisualHeight(bake, 2);
    CHECK(TerrainRuntime::sampleVisualHeight(corner) == 20);
    CHECK(TerrainRuntime::sampleVisualHeight(middle) == 50);
    CHECK(TerrainRuntime::sampleGameplayHeight(middle) == 17);
    CHECK(TerrainRuntime::sampleVisualHeight(corner + glm::vec3(-1, 0, 0)) == 17);
    TerrainRuntime::setCpuVisualHeight(nullptr, 0);
    CHECK(TerrainRuntime::sampleVisualHeight(middle) == 17);
    land = nullptr;
    CHECK(TerrainRuntime::sampleVisualHeight(middle) == 0);
}

TEST_CASE("1233: objects stand on the drawn ground at the foot of a slope, not under it") {
    using namespace height_compat;
    Terrain terrain;
    terrain.height = [](const glm::vec3&) { return 0.0f; };
    land = &terrain;
    // A 100 wu step between bake columns 3 and 4: the cliff filter lifts the foot (x = 3) to 25
    // and lowers the crest (x = 4) to 75; the plain bake keeps 0 and 100.
    std::vector<float> bake(64);
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) bake[y * 8 + x] = x >= 4 ? 100.0f : 0.0f;
    const auto at = [](int x, int y) { return Terrain::mapTopLeft3d + glm::vec3(x * 32.0f, -y * 32.0f, 0); };
    TerrainRuntime::setCpuVisualHeight(nullptr, 0);
    CHECK(TerrainRuntime::objectHeightDelta(at(3, 3)) == 0.0f);
    TerrainRuntime::setCpuVisualHeight(bake.data(), 8);
    const auto foot = at(3, 3), crest = at(4, 3), pad = at(1, 3);
    REQUIRE(TerrainRuntime::sampleVisualHeight(foot) == 0.0f);
    REQUIRE(TerrainRuntime::sampleVisibleGroundHeight(foot) == 25.0f);
    CHECK(TerrainRuntime::objectGroundHeight(foot) == 25.0f);
    CHECK(TerrainRuntime::objectHeightDelta(foot) == 25.0f);
    // Where the drawn ground is below the foot the bake height stays: nothing floats or sinks.
    REQUIRE(TerrainRuntime::sampleVisibleGroundHeight(crest) == 75.0f);
    CHECK(TerrainRuntime::objectGroundHeight(crest) == 100.0f);
    CHECK(TerrainRuntime::objectGroundHeight(pad) == TerrainRuntime::sampleVisualHeight(pad));
    CHECK(TerrainRuntime::objectHeightDelta(pad) == 0.0f);
    CHECK(TerrainRuntime::sampleGameplayHeight(foot) == 0.0f);
    TerrainRuntime::setCpuVisualHeight(nullptr, 0);
    land = nullptr;
}

TEST_CASE("1233: the count marks an object sunk when the drawn ground covers a quarter of its height") {
    using namespace height_compat;
    Terrain terrain;
    terrain.height = [](const glm::vec3&) { return 0.0f; };
    land = &terrain;
    std::vector<float> bake(64);
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) bake[y * 8 + x] = x >= 4 ? 100.0f : 0.0f;
    const auto at = [](int x, int y) { return Terrain::mapTopLeft3d + glm::vec3(x * 32.0f, -y * 32.0f, 0); };
    TerrainRuntime::setCpuVisualHeight(nullptr, 0);
    CHECK_FALSE(TerrainRuntime::objectSink(at(3, 3), 40.0f).before);
    TerrainRuntime::setCpuVisualHeight(bake.data(), 8);
    // Foot of the step: the drawn ground is 25 above the bake. A 40 wu turret was sunk (25 > 10) and is not after.
    CHECK(TerrainRuntime::objectSink(at(3, 3), 40.0f).before);
    CHECK_FALSE(TerrainRuntime::objectSink(at(3, 3), 40.0f).after);
    CHECK_FALSE(TerrainRuntime::objectSink(at(3, 3), 200.0f).before);   // 25 is under a quarter of 200
    CHECK_FALSE(TerrainRuntime::objectSink(at(4, 3), 40.0f).before);     // crest: drawn ground below the foot
    CHECK_FALSE(TerrainRuntime::objectSink(at(1, 3), 40.0f).before);     // flat pad
    CHECK_FALSE(TerrainRuntime::objectSink(at(3, 3), 0.0f).before);      // no height, no count
    TerrainRuntime::setCpuVisualHeight(nullptr, 0);
    land = nullptr;
}

TEST_CASE("1233: update, static registration, bounds and vehicles place on the object height") {
    // Read at run time: these sites disagreeing with each other or with the drawn ground hid the mw4_hallor02 turrets.
    const std::pair<const char*, size_t> sites[] = {
        {"mclib/bdactor.cpp", 2},          // recalcBounds cull sphere and swept-shadow sphere
        {"mclib/bdactor_update.cpp", 1},   // BldgAppearance::update
        {"mclib/bdactor_static.cpp", 2},   // registerStatic and prewarmStaticLightBake
        {"mclib/gvactor_update.cpp", 1},   // GVAppearance visualDelta_
    };
    const auto count = [](const std::string& text, std::string_view word) {
        size_t n = 0;
        for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) ++n;
        return n;
    };
    for (const auto& [path, uses] : sites) {
        std::ifstream input(std::string(MC2_REPO_ROOT) + "/" + path);
        REQUIRE(input.good());
        std::ostringstream text;
        text << input.rdbuf();
        const std::string source = text.str();
        INFO(path);
        CHECK(count(source, "TerrainRuntime::objectGroundHeight(") + count(source, "TerrainRuntime::objectHeightDelta(") == uses);
        CHECK(count(source, "TerrainRuntime::sampleVisualHeight(") == 0);
        CHECK(count(source, "TerrainRuntime::visualHeightDelta(") == 0);
    }
    // The before/after count at mission start (MC2_DIAG_TAGS=OBJECT_GROUND).
    std::ifstream mission(std::string(MC2_REPO_ROOT) + "/code/mission.cpp");
    REQUIRE(mission.good());
    std::ostringstream missionText;
    missionText << mission.rdbuf();
    CHECK(count(missionText.str(), "TerrainRuntime::objectSink(") == 1);
    CHECK(count(missionText.str(), "tagRequested(\"OBJECT_GROUND\")") == 1);
}

TEST_CASE("TerrainHeightCompat/production query corpus stays bit identical") {
    using namespace height_compat;
    const auto previousOptions = mc2::options::current();
    std::ifstream input(std::string(MC2_REPO_ROOT) + "/tests/fixtures/terrain_height_compat.json");
    REQUIRE(input.good());
    const Fixture fixture = loadFixture(input);
    Corpus observed;
    observed["default"] = observe<defaults::MapData>(fixture, true, false);
    observed["phong"] = observe<phong::MapData>(fixture, false, false);
    observed["displacement"] = observe<displacement::MapData>(fixture, true, true);
    observed["combined"] = observe<combined::MapData>(fixture, false, true);
    mc2::options::publish(previousOptions);
    CHECK((observed == fixture.expectedBits));
    CHECK(observed["default"] != observed["phong"]);
    CHECK(observed["default"] != observed["displacement"]);
    CHECK(observed["default"]["base"][0] == std::bit_cast<uint32_t>(26.75f));
    // This non-planar cell's bilinear value is 37.375; the legacy diagonal
    // returns about 30.5. A bilinear replacement must fail the corpus.
    CHECK(observed["default"]["base"][2] != std::bit_cast<uint32_t>(37.375f));
}

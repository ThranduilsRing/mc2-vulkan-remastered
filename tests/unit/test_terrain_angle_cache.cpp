// Mech movement reads its terrain angle from the cached mover normal
// (Mover::getTerrainAngle) instead of MapData::terrainAngle. The production
// bodies of both MapData queries are compiled here against data-only stubs;
// the cached form must be bit-equal to the direct form at every position.
#include <cmath>
#include <algorithm>
#include <bit>
#include <cstdint>
#include <vector>
#include <stuff/stuff.hpp>
#include "dstd.h"
#include "mathfunc.h"
#include "doctest.h"

#undef gosASSERT
#define gosASSERT(condition) REQUIRE((condition))

namespace angle_cache {
struct PostcompVertex { float elevation = 0; glm::vec3 vertexNormal{0, 0, 1}; };
using PostcompVertexPtr = PostcompVertex*;
struct Terrain {
    static constexpr long verticesBlockSide = 20;
    static constexpr float worldUnitsPerVertex = 128.0f;
    static constexpr float oneOverWorldUnitsPerVertex = 1.0f / worldUnitsPerVertex;
    static inline long blocksMapSide = 1, realVerticesMapSide = 20;
    static inline float worldUnitsMapSide = 2560.0f;
    static bool IsValidTerrainPosition(glm::vec3 position);
};
#include "terrain_height_valid.inc"
constexpr int BOTTOMRIGHT = 0, BOTTOMLEFT = 1;
struct MapData {
    PostcompVertexPtr blocks = nullptr;
    Stuff::Vector2DOf<float> topLeftVertex{0, 0};
    float terrainAngle(const glm::vec3& position, glm::vec3* normal = nullptr);
    glm::vec3 terrainNormal(const glm::vec3& position);
};
#include "terrain_angle_queries.inc"

// Mover::getTerrainAngle(): dot with +Z, my_acos, to degrees.
static float cachedForm(const glm::vec3& normal, bool perturb) {
    float d = glm::dot(normal, glm::vec3(0.0f, 0.0f, 1.0f));
    if (perturb) d = std::nextafter(d, 2.0f);
    return my_acos(d) * RADS_TO_DEGREES;
}

static long mismatches(int heightMode, bool perturb) {
    std::vector<PostcompVertex> vertices(400);
    for (int y = 0; y < 20; ++y) for (int x = 0; x < 20; ++x) {
        float e = 0.0f;
        if (heightMode == 0) e = float((x * x * 7 + y * 11 + x * y * 3) % 113) - 23.25f;
        else if (heightMode == 1) e = float(x * 9 + y * 5);               // steady ramp
        else if (heightMode == 2) e = float((x + y) & 1) * 400.0f;        // cliffs
        vertices[y * 20 + x].elevation = e;                               // mode 3 stays flat
    }
    MapData map;
    map.blocks = vertices.data();
    long bad = 0;
    for (int tl = 0; tl < 2; ++tl) {
        map.topLeftVertex.x = tl ? -3.0f : 0.0f;
        map.topLeftVertex.y = tl ? 5.0f : 0.0f;
        for (float y = -1290.0f; y <= 1290.0f; y += 23.7f)
            for (float x = -1290.0f; x <= 1290.0f; x += 23.7f) {
                const glm::vec3 p(x, y, 0.0f);
                glm::vec3 scratch;
                const float direct = map.terrainAngle(p, &scratch);
                const float cached = cachedForm(map.terrainNormal(p), perturb);
                if (std::bit_cast<uint32_t>(direct) != std::bit_cast<uint32_t>(cached)) ++bad;
            }
    }
    return bad;
}
} // namespace angle_cache

TEST_CASE("TerrainAngleCache/cached mover normal gives the bit-identical angle") {
    for (int mode = 0; mode < 4; ++mode) {
        INFO("height mode " << mode);
        CHECK(angle_cache::mismatches(mode, false) == 0);
    }
}

TEST_CASE("TerrainAngleCache/the comparison detects a one-ulp difference") {
    CHECK(angle_cache::mismatches(0, true) > 0);
}

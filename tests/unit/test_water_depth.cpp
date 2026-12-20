// Production MapData::calcWater / recalcWater bodies compiled against data-only stubs.
// Every vertex of the grid must be classified, including the last row and column.
#include <cstdint>
#include <vector>
#include "doctest.h"

using BYTE = unsigned char;

namespace water_depth {
struct PostcompVertex { float elevation = 0; BYTE water = 0; };
using PostcompVertexPtr = PostcompVertex*;
struct Terrain {
    static inline long realVerticesMapSide = 3;
    static inline float waterElevation = 0;
};
struct DirtyFeed { void invalidateAll() {} };
namespace terrain { inline DirtyFeed vertexDirtyFeed; }
namespace mc2 = water_depth;
static bool RollDice(long) { return false; }
struct MapData {
    PostcompVertexPtr blocks = nullptr;
    float waterDepth = 0, shallowDepth = 0, alphaDepth = 0;
    void calcWater(float wDepth, float sDepth, float aDepth);
    void recalcWater();
};
#include "water_depth_slice.inc"

static bool anyWaterVertex(const std::vector<PostcompVertex>& v) {
    for (const auto& p : v) if (p.water & 1) return true;
    return false;
}
}  // namespace water_depth

TEST_CASE("WaterDepth/recalc classifies every boundary vertex") {
    using namespace water_depth;
    std::vector<PostcompVertex> v(9);
    for (auto& p : v) { p.elevation = 101.0f; p.water = 0xC1; }
    MapData map;
    map.blocks = v.data();
    map.waterDepth = 100.0f;
    map.recalcWater();
    for (const auto& p : v) CHECK((p.water & 1) == 0);

    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x)
            v[y * 3 + x].elevation = (x == 2 || y == 2) ? 99.0f : 101.0f;
    map.recalcWater();
    int wet = 0;
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x) {
            const bool boundary = (x == 2 || y == 2);
            CHECK(((v[y * 3 + x].water & 1) != 0) == boundary);
            wet += (v[y * 3 + x].water & 1);
        }
    CHECK(wet == 5);
    CHECK(anyWaterVertex(v));
}

TEST_CASE("WaterDepth/calcWater classifies every boundary vertex") {
    using namespace water_depth;
    std::vector<PostcompVertex> v(9);
    for (auto& p : v) { p.elevation = 101.0f; p.water = 0xC1; }
    MapData map;
    map.blocks = v.data();
    map.calcWater(100.0f, 20.0f, 0.0f);
    for (const auto& p : v) CHECK((p.water & 1) == 0);
}

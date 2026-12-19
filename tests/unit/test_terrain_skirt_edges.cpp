#include "doctest.h"
#include <cstdint>
#include <vector>

namespace {
struct SkirtVertex { int16_t x, y, z, w; };
struct SkirtMesh { uint32_t edgeOffset[4]; uint32_t edgeCount[4]; };

SkirtMesh build(int qcX, int qcY, int lodStep, std::vector<SkirtVertex>& skirtVerts, std::vector<uint16_t>& skirtIdx) {
    std::vector<int> xs, ys;
    for (int p = 0; p <= qcX; p += lodStep) xs.push_back(p);
    if (xs.back() != qcX) xs.push_back(qcX);
    for (int p = 0; p <= qcY; p += lodStep) ys.push_back(p);
    if (ys.back() != qcY) ys.push_back(qcY);
#include "terrain_skirt_edges.inc"
    return sm;
}
}

TEST_CASE("terrain skirt edges lie on their own patch border") {
    for (int lod : {1, 4}) {
        const int qcX = 16, qcY = 8;
        std::vector<SkirtVertex> v; std::vector<uint16_t> idx;
        SkirtMesh sm = build(qcX, qcY, lod, v, idx);
        // 0=N (y==0), 1=S (y==qcY), 2=W (x==0), 3=E (x==qcX)
        for (int e = 0; e < 4; ++e) {
            REQUIRE(sm.edgeCount[e] > 0);
            for (uint32_t i = sm.edgeOffset[e]; i < sm.edgeOffset[e] + sm.edgeCount[e]; ++i) {
                const SkirtVertex& s = v[idx[i]];
                CHECK(s.x >= 0); CHECK(s.x <= qcX); CHECK(s.y >= 0); CHECK(s.y <= qcY);
                if (e == 0) CHECK(s.y == 0);
                if (e == 1) CHECK(s.y == qcY);
                if (e == 2) CHECK(s.x == 0);
                if (e == 3) CHECK(s.x == qcX);
            }
        }
    }
}

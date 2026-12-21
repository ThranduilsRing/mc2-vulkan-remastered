#include "RenderCore/TreeSmallTriTable.h"
#include "doctest.h"

namespace {
struct Mesh { std::vector<uint8_t> vbo; std::vector<uint32_t> ibo; uint32_t stride = 40; };
uint32_t addVertex(Mesh& m, float x, float y, float z) {
    const size_t at = m.vbo.size();
    m.vbo.resize(at + m.stride, 0);
    const float p[3] = {x, y, z};
    std::memcpy(m.vbo.data() + at, p, sizeof(p));
    return static_cast<uint32_t>(at / m.stride);
}
void addTri(Mesh& m, float size, float ox) {
    const uint32_t a = addVertex(m, ox, 0, 0), b = addVertex(m, ox + size, 0, 0), c = addVertex(m, ox, size, 0);
    m.ibo.insert(m.ibo.end(), {a, b, c});
}
}

TEST_CASE("tree_smalltri: a packet sorts by bound descending and keeps a prefix") {
    Mesh m;
    addTri(m, 0.1f, 0); addTri(m, 4.0f, 10); addTri(m, 0.01f, 20); addTri(m, 1.0f, 30);
    std::vector<TreeSmallTri::Slot> table(m.ibo.size() / 3);
    REQUIRE(TreeSmallTri::buildPacket(m.ibo, table, m.vbo.data(), m.vbo.size(), m.stride, 0, 12, 0));
    // sorted bounds 4, 1, 0.1, 0.01; original triangle 1 (the 4.0 one) is first
    CHECK(m.ibo[0] == 3);
    CHECK((table[0].head & TreeSmallTri::kMaxPacketTris) == 4u);
    CHECK(TreeSmallTri::keptTriangles(table, 0, 0.5f) == 2u);
    CHECK(TreeSmallTri::keptTriangles(table, 0, 0.05f) == 3u);
    CHECK(TreeSmallTri::keptTriangles(table, 0, 100.0f) == 0u);
    CHECK(TreeSmallTri::keptTriangles(table, 0, 0.0f) == 4u);   // a zero threshold keeps everything
}

TEST_CASE("tree_smalltri: equal bounds keep authored order and the reorder is a permutation") {
    Mesh m;
    for (int i = 0; i < 6; ++i) addTri(m, 1.0f, static_cast<float>(i) * 5.0f);
    const std::vector<uint32_t> before = m.ibo;
    std::vector<TreeSmallTri::Slot> table(m.ibo.size() / 3);
    REQUIRE(TreeSmallTri::buildPacket(m.ibo, table, m.vbo.data(), m.vbo.size(), m.stride, 0, 18, 0));
    CHECK(m.ibo == before);
}

TEST_CASE("tree_smalltri: the packet header carries the radius and a bad packet is refused untouched") {
    Mesh m;
    addTri(m, 1.0f, 0); addTri(m, 1.0f, 150.0f);   // second triangle reaches x = 151: a jacaranda-sized radius must still be coded
    std::vector<TreeSmallTri::Slot> table(2);
    REQUIRE(TreeSmallTri::buildPacket(m.ibo, table, m.vbo.data(), m.vbo.size(), m.stride, 0, 6, 0));
    const uint32_t q = table[0].head >> 24;
    CHECK(q != TreeSmallTri::kRadiusSkip);
    CHECK(TreeSmallTri::decodeRadius(q) >= 151.0f);
    CHECK(TreeSmallTri::decodeRadius(q) <= 151.0f * 1.05f);
    Mesh far;
    addTri(far, 1.0f, 0); addTri(far, 1.0f, 2000.0f);   // beyond kRadiusMax: the shader keeps the whole packet
    std::vector<TreeSmallTri::Slot> farTable(2);
    REQUIRE(TreeSmallTri::buildPacket(far.ibo, farTable, far.vbo.data(), far.vbo.size(), far.stride, 0, 6, 0));
    CHECK((farTable[0].head >> 24) == TreeSmallTri::kRadiusSkip);
    std::vector<uint32_t> copy = m.ibo;
    CHECK_FALSE(TreeSmallTri::buildPacket(m.ibo, table, m.vbo.data(), m.vbo.size(), m.stride, 0, 7, 0));   // not whole triangles
    CHECK_FALSE(TreeSmallTri::buildPacket(m.ibo, table, m.vbo.data(), m.vbo.size(), m.stride, 3, 6, 0));   // runs past the index buffer
    CHECK(m.ibo == copy);
}

TEST_CASE("tree_smalltri: the size key is the area-equivalent edge, rounded up, and a thin sliver is small") {
    Mesh m;
    addTri(m, 1.0f, 0);   // area 0.5: key 1
    const uint32_t a = addVertex(m, 0, 0, 0), b = addVertex(m, 100.0f, 0, 0), c = addVertex(m, 0, 0.001f, 0);   // 100 long, 0.001 high: area 0.05, key sqrt(0.1)
    m.ibo.insert(m.ibo.end(), {a, b, c});
    std::vector<TreeSmallTri::Slot> table(m.ibo.size() / 3);
    REQUIRE(TreeSmallTri::buildPacket(m.ibo, table, m.vbo.data(), m.vbo.size(), m.stride, 0, 6, 0));
    float k0, k1;
    std::memcpy(&k0, &table[0].edgeBits, sizeof(k0)); std::memcpy(&k1, &table[1].edgeBits, sizeof(k1));
    CHECK(k0 == doctest::Approx(1.0f));
    CHECK(k1 >= 0.3162f);
    CHECK(k1 <= 0.3162f * 1.19f);   // a quarter octave is 2^0.25 = 1.189
    CHECK(TreeSmallTri::keptTriangles(table, 0, 0.5f) == 1u);
}

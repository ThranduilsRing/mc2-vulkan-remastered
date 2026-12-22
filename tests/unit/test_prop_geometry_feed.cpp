#include "doctest.h"
#include "../../GameOS/gameos/vulkan_shadow_island_live.h"
#include <cstddef>
#include <vector>

namespace {
using std::size_t;
bool s_geometryFinalized = true;
bool s_fatalRegistrationFailure = false;
uint64_t s_sharedVboBytes = 4096, s_sharedIboBytes = 1024;
constexpr size_t kVertexStride = 40;
struct Packet { uint32_t firstIndex, indexCount; int32_t baseVertex; };
struct Type { uint32_t firstPacket, packetCount; };
std::vector<Packet> s_packets;
std::vector<Type> s_types;
}
#include "prop_geometry_feed.inc"

namespace {
void firstMap() {
    s_geometryFinalized = true;
    s_fatalRegistrationFailure = false;
    s_sharedVboBytes = 4096;
    s_sharedIboBytes = 1024;
    s_packets = {{0, 3, 0}, {3, 6, 4}, {9, 3, 10}};
    s_types = {{0, 1}, {1, 2}};
}
void checkCurrent(const Mc2ShadowGeomFeed& feed) {
    REQUIRE(feed.packetCount == s_packets.size());
    REQUIRE(feed.typeCount == s_types.size());
    CHECK(feed.vboBytes == s_sharedVboBytes);
    CHECK(feed.iboBytes == s_sharedIboBytes);
    CHECK(feed.vertexStride == kVertexStride);
    for (size_t p = 0; p < s_packets.size(); ++p) {
        CHECK(feed.packets[p].firstIndex == s_packets[p].firstIndex);
        CHECK(feed.packets[p].indexCount == s_packets[p].indexCount);
        CHECK(feed.packets[p].baseVertex == static_cast<uint32_t>(s_packets[p].baseVertex));
    }
    for (size_t t = 0; t < s_types.size(); ++t) {
        CHECK(feed.typeFirstPacket[t] == s_types[t].firstPacket);
        CHECK(feed.typePacketCount[t] == s_types[t].packetCount);
    }
}
}

TEST_CASE("prop geometry feed follows maps with equal type counts") {
    firstMap();
    Mc2ShadowGeomFeed feed{};
    REQUIRE(mc2_shadow_island_get_geometry_feed(&feed) == 1);
    s_packets.push_back({12, 6, 20});
    s_types = {{0, 2}, {2, 2}};
    REQUIRE(mc2_shadow_island_get_geometry_feed(&feed) == 1);
    checkCurrent(feed);
}

TEST_CASE("prop geometry feed follows maps with equal packet counts") {
    firstMap();
    Mc2ShadowGeomFeed feed{};
    REQUIRE(mc2_shadow_island_get_geometry_feed(&feed) == 1);
    s_packets = {{18, 9, 24}, {27, 3, 32}, {30, 6, 36}};
    SUBCASE("different type count") { s_types = {{0, 3}}; }
    SUBCASE("both counts equal") { s_types = {{0, 2}, {2, 1}}; }
    REQUIRE(mc2_shadow_island_get_geometry_feed(&feed) == 1);
    checkCurrent(feed);
}

TEST_CASE("prop geometry feed preserves pointers on repeated requests") {
    firstMap();
    Mc2ShadowGeomFeed before{}, after{};
    REQUIRE(mc2_shadow_island_get_geometry_feed(&before) == 1);
    REQUIRE(mc2_shadow_island_get_geometry_feed(&after) == 1);
    CHECK(before.packets == after.packets);
    CHECK(before.typeFirstPacket == after.typeFirstPacket);
    CHECK(before.typePacketCount == after.typePacketCount);
    checkCurrent(before);
}

TEST_CASE("prop geometry feed rejects unavailable geometry without touching output") {
    firstMap();
    Mc2ShadowGeomFeed feed{};
    feed.packetCount = 123;
    SUBCASE("null output") { CHECK(mc2_shadow_island_get_geometry_feed(nullptr) == 0); return; }
    SUBCASE("before finalize") { s_geometryFinalized = false; }
    SUBCASE("registration failure") { s_fatalRegistrationFailure = true; }
    SUBCASE("empty packets") { s_packets.clear(); }
    SUBCASE("empty vertices") { s_sharedVboBytes = 0; }
    SUBCASE("empty indices") { s_sharedIboBytes = 0; }
    CHECK(mc2_shadow_island_get_geometry_feed(&feed) == 0);
    CHECK(feed.packetCount == 123);
}

// 1091 (owner 12-22): waves and foam only on the open sea. RenderCore/open_water.h decides per water body, from the longest unbroken stretch
// of map edge it covers, and builds the 0..1 field the water and ground shaders multiply the surf by.
#include "doctest.h"
#include "../../RenderCore/open_water.h"
#include <cmath>
#include <cstring>
#include <utility>
#include <string>
#include <vector>

namespace {
struct StockMap { const char* name; int side; const char* verdicts; const char* runs; };
const StockMap kMaps[] = {
#include "open_water_maps.inc"
};

// Heights 0 under water, 1 above it, for a water level of 0.5.
std::vector<float> decode(const StockMap& m) {
    std::vector<float> h;
    bool wet = false;
    int run = 0;
    for (const char* c = m.runs; *c; ++c) {
        const char* digits = "0123456789abcdefghijklmnopqrstuv";
        const char* more = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!#$%&*";
        if (const char* p = std::strchr(more, *c)) { run = run * 32 + static_cast<int>(p - more); continue; }
        run = run * 32 + static_cast<int>(std::strchr(digits, *c) - digits);
        h.insert(h.end(), static_cast<size_t>(run), wet ? 0.0f : 1.0f);
        wet = !wet;
        run = 0;
    }
    return h;
}

std::string verdicts(const mc2::openwater::Field& f, int side) {
    std::string s;
    for (const auto& b : f.bodies)
        if (b.cells >= mc2::openwater::kLogShare * side * side) s += b.open ? 'O' : 'S';
    return s;
}

const StockMap& stock(const char* name) {
    for (const auto& m : kMaps) if (std::strcmp(m.name, name) == 0) return m;
    FAIL("no such map " << name);
    return kMaps[0];
}
}   // namespace

TEST_CASE("OpenWater/every body of every stock mission gets the verdict of the brief") {
    for (const auto& m : kMaps) {
        CAPTURE(m.name);
        const auto h = decode(m);
        REQUIRE(h.size() == static_cast<size_t>(m.side) * m.side);
        const auto f = mc2::openwater::build(h, m.side, 0.5f);
        CHECK(verdicts(f, m.side) == std::string(m.verdicts));
    }
    // Waves on these maps only: mc2_01, 02, 04, 07, 08, 09, 14, 17, 20, 23, 24, m01, m04 (and the demo maps e3demo, m0101).
    const char* sea[] = {"mc2_01", "mc2_02", "mc2_04", "mc2_07", "mc2_08", "mc2_09", "mc2_14", "mc2_17", "mc2_20", "mc2_23", "mc2_24",
                         "mc2_m01", "mc2_m04", "e3demo", "m0101"};
    for (const auto& m : kMaps) {
        bool listed = false;
        for (const char* s : sea) listed = listed || std::strcmp(s, m.name) == 0;
        CAPTURE(m.name);
        CHECK((std::string(m.verdicts).find('O') != std::string::npos) == listed);
    }
}

TEST_CASE("OpenWater/the lake of mission 2 is still everywhere, its south coast is open sea") {
    const auto& m = stock("mc2_02");
    const auto h = decode(m);
    const auto f = mc2::openwater::build(h, m.side, 0.5f);
    // The lake with the many small islands in the north (rows 17 to 55) and its shores: 0 at every vertex near it. The sea begins at row 71.
    int lake = 0;
    for (int y = 0; y < 62; ++y)
        for (int x = 0; x < m.side; ++x) {
            CHECK(f.value[x + y * m.side] == 0.0f);
            lake += h[x + y * m.side] == 0.0f;
        }
    CHECK(lake > 1000);
    // The open sea in the south: the wide water and its own shore are exactly 1, so the surf there is what it is on main.
    int full = 0;
    for (int y = 100; y < m.side; ++y)
        for (int x = 0; x < m.side; ++x) full += f.value[x + y * m.side] == 1.0f;
    CHECK(full > 1500);
}

TEST_CASE("OpenWater/the same map gives the same field, and a changed water level a new one") {
    const auto& m = stock("mc2_20");
    const auto h = decode(m);
    const auto a = mc2::openwater::build(h, m.side, 0.5f), b = mc2::openwater::build(h, m.side, 0.5f);
    CHECK(std::memcmp(a.value.data(), b.value.data(), a.value.size() * sizeof(float)) == 0);
    const auto dry = mc2::openwater::build(h, m.side, -1.0f);
    CHECK(dry.bodies.empty());
    for (float v : dry.value) CHECK(v == 0.0f);
}

TEST_CASE("OpenWater/the OpenSea key of the map overrules the rule") {
    const auto& m = stock("mc2_02");
    const auto h = decode(m);
    const auto still = mc2::openwater::build(h, m.side, 0.5f, 0), open = mc2::openwater::build(h, m.side, 0.5f, 1);
    CHECK(verdicts(still, m.side) == "SSS");
    CHECK(verdicts(open, m.side) == "OOO");
    for (float v : still.value) CHECK(v == 0.0f);
    CHECK(open.value[52 + 34 * m.side] == 1.0f);   // the middle of the lake is wide water
}

TEST_CASE("OpenWater/a river leaving the sea fades out smoothly, with no hard step along it") {
    // A sea along the whole west edge, 20 vertices wide; a river 2 vertices wide runs east from it.
    const int side = 64;
    std::vector<float> h(static_cast<size_t>(side) * side, 1.0f);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < 20; ++x) h[x + y * side] = 0.0f;
    for (int x = 20; x < side; ++x) { h[x + 30 * side] = 0.0f; h[x + 31 * side] = 0.0f; }
    const auto f = mc2::openwater::build(h, side, 0.5f);
    REQUIRE(f.bodies.size() == 1);
    CHECK(f.bodies[0].open);
    CHECK(f.value[10 + 30 * side] == 1.0f);
    CHECK(f.value[19 + 5 * side] == 1.0f);     // the sea's own shore
    CHECK(f.value[45 + 30 * side] == 0.0f);    // far up the river
    float last = 1.0f;
    for (int x = 18; x < side; ++x) {
        const float v = f.value[x + 30 * side];
        CAPTURE(x);
        CHECK(v <= last);
        CHECK(last - v <= 0.36f);   // never a hard border inside one body
        last = v;
    }
    // The beach takes the value of the nearest water: the sea's beach is 1, the land nearer the far river than the sea is 0.
    CHECK(f.value[20 + 5 * side] == 1.0f);
    CHECK(f.value[40 + 10 * side] == 0.0f);
}

TEST_CASE("OpenWater/a lake beside the sea keeps its own still shore") {
    // Sea on the west edge (x < 20), a lake at x 23..40 behind a 2-vertex wide strip of land.
    const int side = 64;
    std::vector<float> h(static_cast<size_t>(side) * side, 1.0f);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < 20; ++x) h[x + y * side] = 0.0f;
    for (int y = 10; y < 50; ++y)
        for (int x = 22; x < 40; ++x) h[x + y * side] = 0.0f;
    const auto f = mc2::openwater::build(h, side, 0.5f);
    REQUIRE(f.bodies.size() == 2);
    CHECK(f.bodies[0].open);
    CHECK_FALSE(f.bodies[1].open);
    for (int y = 10; y < 50; ++y) {
        CHECK(f.value[20 + y * side] == 1.0f);   // the sea's beach
        CHECK(f.value[21 + y * side] == 0.0f);   // the lake's beach
        for (int x = 22; x < 40; ++x) CHECK(f.value[x + y * side] == 0.0f);
    }
}

TEST_CASE("OpenWater/low ground far behind an open beach keeps the run-up of the sea") {
    // Sea on the west edge (x < 20), dry land everywhere else: the surf paints by height alone (shore_surf.slang ssGround, up to 8.75 wu
    // above the water), however far inland a flat beach runs, so every land vertex takes the sea's value, not only those 4 vertices away.
    const int side = 64;
    std::vector<float> h(static_cast<size_t>(side) * side, 1.0f);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < 20; ++x) h[x + y * side] = 0.0f;
    const auto f = mc2::openwater::build(h, side, 0.5f);
    for (const int x : {20, 24, 25, 30, 63})
        for (const int y : {0, 31, 63}) {
            CAPTURE(x);
            CAPTURE(y);
            CHECK(f.value[x + y * side] == 1.0f);
        }
}

TEST_CASE("OpenWater/a pit or a corner inlet on an open beach is no still lake: the beach keeps the sea's surf") {
    // mc2_01 airfield beach: one vertex below the water at (70, 52), joined to the sea only along the drawn triangle's diagonal.
    const auto& m = stock("mc2_01");
    const auto h = decode(m);
    REQUIRE(h[70 + 52 * m.side] < 0.5f);
    const auto f = mc2::openwater::build(h, m.side, 0.5f);
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            CAPTURE(dx);
            CAPTURE(dy);
            CHECK(f.value[(70 + dx) + (52 + dy) * m.side] == 1.0f);
        }
    // Made up: a sea on the west edge (x < 20), a corner inlet at (21, 30) that meets the sea at (20, 29) only on the diagonal,
    // a pit one vertex inland at (23, 10) and a crater of 2 vertices at (24, 50) (25, 50).
    const int side = 64;
    std::vector<float> s(static_cast<size_t>(side) * side, 1.0f);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < 20; ++x) s[x + y * side] = 0.0f;
    s[20 + 29 * side] = 0.0f;
    s[21 + 30 * side] = 0.0f;
    s[23 + 10 * side] = 0.0f;
    s[24 + 50 * side] = 0.0f;
    s[25 + 50 * side] = 0.0f;
    const auto g = mc2::openwater::build(s, side, 0.5f);
    for (const auto [x, y] : {std::pair{20, 31}, std::pair{23, 10}, std::pair{24, 10}, std::pair{22, 10},
                              std::pair{24, 50}, std::pair{25, 50}, std::pair{26, 50}, std::pair{25, 51}}) {
        CAPTURE(x);
        CAPTURE(y);
        CHECK(g.value[x + y * side] == 1.0f);
    }
    // The corner inlet is part of the sea now, 437 wu out from its wide water (past a spur of one vertex): the start of the fade, no still lake.
    CHECK(g.value[21 + 30 * side] > 0.95f);
    CHECK(g.value[22 + 31 * side] > 0.95f);
}

TEST_CASE("OpenWater/a pond far inland from the open sea stays still, however small") {
    // Sea on the west edge (x < 20); a pond of 2 x 2 vertices 20 vertices inland: its water and its bank keep 0, only a pit next to the
    // sea's water (kPondNearCells, 5 vertices) is taken in by the sea.
    const int side = 64;
    std::vector<float> h(static_cast<size_t>(side) * side, 1.0f);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < 20; ++x) h[x + y * side] = 0.0f;
    for (const auto [x, y] : {std::pair{40, 30}, std::pair{41, 30}, std::pair{40, 31}, std::pair{41, 31}}) h[x + y * side] = 0.0f;
    const auto f = mc2::openwater::build(h, side, 0.5f);
    for (int y = 29; y <= 32; ++y)
        for (int x = 39; x <= 42; ++x) {
            CAPTURE(x);
            CAPTURE(y);
            CHECK(f.value[x + y * side] == 0.0f);
        }
}

TEST_CASE("OpenWater/one land vertex between a lake and the sea goes with the lake") {
    // A recorded choice (equal distances take the lowest value): the shared beach vertex is still, so the lake's shore never surfs.
    const int side = 64;
    std::vector<float> h(static_cast<size_t>(side) * side, 1.0f);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < 20; ++x) h[x + y * side] = 0.0f;
    for (int y = 10; y < 50; ++y)
        for (int x = 21; x < 40; ++x) h[x + y * side] = 0.0f;
    const auto f = mc2::openwater::build(h, side, 0.5f);
    CHECK(f.value[20 + 30 * side] == 0.0f);
    CHECK(f.value[20 + 5 * side] == 1.0f);
}

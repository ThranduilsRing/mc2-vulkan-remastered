// 1093 (owner 12-22): rivers flow in one direction. RenderCore/river_flow.h solves one stream per narrow, long body of still water.
#include "doctest.h"
#include "../../RenderCore/river_flow.h"
#include "../../GameOS/gameos/terrain_height_planes.h"
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace {
struct StockMap { const char* name; int side; const char* verdicts; const char* runs; };
const StockMap kMaps[] = {
#include "open_water_maps.inc"
};

std::vector<float> decode(const StockMap& m) {   // as test_open_water.cpp: 0 under water, 1 above, water level 0.5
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

// A river 2 vertices wide along y = 30..31 across a square map from edge to edge; the land rises to the east when `rise`.
std::vector<float> straight(int side, bool rise) {
    std::vector<float> h(static_cast<size_t>(side) * side);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) h[x + y * side] = 1.0f + (rise ? 0.1f * x : 0.0f);
    for (int x = 0; x < side; ++x) h[x + 30 * side] = h[x + 31 * side] = 0.0f;
    return h;
}

mc2::riverflow::Field flowOf(const std::vector<float>& h, int side, bool reverse = false) {
    return mc2::riverflow::build(h, side, 0.5f, mc2::openwater::build(h, side, 0.5f), reverse);
}

// The checks of the brief on one map: no two neighbouring vertices of a river turn by more than 45 degrees, and a stream from the upstream
// end runs to a downstream one (a vertex where the flow has died away) without a gap.
void checkRivers(const mc2::riverflow::Field& f, int side) {
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            const int i = x + y * side;
            if (f.river[i] < 0) continue;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int ax = x + dx, ay = y + dy;
                    if ((dx | dy) == 0 || ax < 0 || ay < 0 || ax >= side || ay >= side || f.river[ax + ay * side] != f.river[i]) continue;
                    const int j = ax + ay * side;
                    INFO("vertex ", x, " ", y, " toward ", dx, " ", dy);
                    CHECK(f.ux[i] * f.ux[j] + f.uy[i] * f.uy[j] >= 0.7071f);
                }
        }
    for (const auto& r : f.rivers) {   // from the upstream end, each step goes to the vertex the flow points at, always downhill in the potential
        const int id = static_cast<int>(&r - f.rivers.data());
        int c = r.source;
        bool done = false;
        std::vector<char> visited(f.river.size(), 0);   // the upstream end is a few vertices at one potential: level steps are fine, going back is not
        for (int s = 0; s < 2 * r.cells && !done; ++s) {
            if (f.vx[c] == 0.0f && f.vy[c] == 0.0f) { done = true; break; }
            visited[c] = 1;
            int best = -1;
            float bestDot = 0.3f;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int ax = c % side + dx, ay = c / side + dy, j = ax + ay * side;
                    if ((dx | dy) == 0 || ax < 0 || ay < 0 || ax >= side || ay >= side || f.river[j] != id || visited[j] || f.phi[j] > f.phi[c]) continue;
                    const float dot = (dx * f.ux[c] - dy * f.uy[c]) / std::sqrt(static_cast<float>(dx * dx + dy * dy));   // grid y runs south
                    if (dot > bestDot) { bestDot = dot; best = j; }
                }
            if (best < 0) break;   // a gap: the flow points nowhere downhill
            c = best;
        }
        CHECK(done);
    }
}
}   // namespace

TEST_CASE("reflection reuses the exact SSBO planes and rejects stale height or water inputs") {
    mc2terrain::HeightPlanes cached;
    for (const auto& map : kMaps) {
        auto h = decode(map);
        const auto sea = mc2::openwater::build(h, map.side, 0.5f);
        const auto flow = flowOf(h, map.side);
        mc2terrain::HeightPlaneInputs in{1, static_cast<uint32_t>(map.side), std::bit_cast<uint32_t>(0.5f), -1, 0, 4, true};
        cached.capture(in, h, sea.value, flow.vx, flow.vy);
        REQUIRE(cached.matches(in, h));
        std::vector<float> expected(h);
        for (auto plane : {&sea.value, &flow.vx, &flow.vy})
            expected.insert(expected.end(), plane->begin(), plane->end());
        REQUIRE(cached.values.size() == expected.size());
        CHECK(std::memcmp(cached.values.data(), expected.data(), expected.size() * sizeof(float)) == 0);
        auto changed = in;
        ++changed.version; CHECK_FALSE(cached.matches(changed, h));
        changed = in; ++changed.waterLevelBits; CHECK_FALSE(cached.matches(changed, h));
        changed = in; ++changed.loads; CHECK_FALSE(cached.matches(changed, h));
        changed = in; ++changed.openSea; CHECK_FALSE(cached.matches(changed, h));
        changed = in; ++changed.reverse; CHECK_FALSE(cached.matches(changed, h));
        cached.capture(in, h, sea.value, {}, {});
        CHECK_FALSE(cached.matches(in, h));
        in.flow = false;
        cached.capture(in, h, sea.value, {}, {});
        CHECK(cached.matches(in, h));
        CHECK(cached.values.size() == 2 * h.size());
        h[h.size()/2] += 0.01f;
        CHECK_FALSE(cached.matches(in, h));
    }
}

TEST_CASE("RiverFlow/every river of the owner's list is one stream from one end to the other") {
    const char* list[] = {"mc2_05", "mc2_11", "mc2_12", "mc2_14", "mc2_16", "mc2_18", "mc2_19", "mc2_22", "mc2_23", "mc2_m02", "mc2_m03", "mc2_m08", "mc2_m10"};
    for (const char* name : list)
        for (const auto& m : kMaps) {
            if (std::strcmp(m.name, name) != 0) continue;
            INFO("map ", std::string(name));
            const auto h = decode(m);
            const auto open = mc2::openwater::build(h, m.side, 0.5f);
            const auto f = mc2::riverflow::build(h, m.side, 0.5f, open);
            CHECK(!f.rivers.empty());
            checkRivers(f, m.side);
            for (size_t i = 0; i < f.vx.size(); ++i)   // slow: 0.5 to 1.5 m/s at most, nothing on open water
                CHECK(std::hypot(f.vx[i], f.vy[i]) <= mc2::riverflow::kFastMs * mc2::riverflow::kWuPerM + 1e-4f);
            for (size_t i = 0; i < open.value.size(); ++i) if (open.value[i] > 0.0f) CHECK(f.river[i] < 0);
            for (size_t r = 0; r < f.rivers.size(); ++r) {   // 1159: the middle of every river runs at 1 m/s or more, fast enough to see from the game's height
                float top = 0.0f;
                for (size_t i = 0; i < f.vx.size(); ++i) if (f.river[i] == static_cast<int>(r)) top = std::max(top, std::hypot(f.vx[i], f.vy[i]) / mc2::riverflow::kWuPerM);
                CHECK(top >= 1.0f - 1e-4f);
            }
        }
}

TEST_CASE("RiverFlow/open sea and lakes carry no flow; the same map gives the same flow") {
    for (const char* name : {"mc2_01", "mc2_24", "mc2_17"})
        for (const auto& m : kMaps) {
            if (std::strcmp(m.name, name) != 0) continue;
            const auto h = decode(m);
            const auto open = mc2::openwater::build(h, m.side, 0.5f);
            const auto a = mc2::riverflow::build(h, m.side, 0.5f, open), b = mc2::riverflow::build(h, m.side, 0.5f, open);
            CHECK(std::memcmp(a.vx.data(), b.vx.data(), a.vx.size() * sizeof(float)) == 0);
            for (size_t i = 0; i < a.vx.size(); ++i) if (open.value[i] > 0.0f) CHECK((a.vx[i] == 0.0f && a.vy[i] == 0.0f));
        }
}

TEST_CASE("RiverFlow/a river runs down from the higher land, into a lake or the sea always downstream, a map can turn it") {
    const int side = 64;
    auto h = straight(side, true);   // land rises to the east: upstream is east
    auto f = flowOf(h, side);
    REQUIRE(f.rivers.size() == 1);
    const int mid = 35 + 30 * side;
    CHECK(f.ux[mid] < -0.9f);   // flows west, down the slope
    const float ms = std::hypot(f.vx[mid], f.vy[mid]) / mc2::riverflow::kWuPerM;
    CHECK(ms >= mc2::riverflow::kSlowMs - 1e-4f);
    CHECK(ms <= mc2::riverflow::kFastMs + 1e-4f);
    CHECK(flowOf(h, side, true).ux[mid] > 0.9f);
    // A lake at the east end that reaches the map edge, higher land in the west: the lake is downstream whatever the land says, and the flow dies away into it.
    for (int y = 20; y < 42; ++y) for (int x = 52; x < side; ++x) h[x + y * side] = 0.0f;
    for (int y = 0; y < side; ++y) for (int x = 0; x < 30; ++x) h[x + y * side] = std::max(h[x + y * side], 2.0f - 0.01f * x);
    for (int x = 0; x < 10; ++x) h[x + 30 * side] = h[x + 31 * side] = 2.0f;                    // the river rises inside the map
    f = flowOf(h, side, true);
    REQUIRE(f.rivers.size() == 1);
    CHECK(f.rivers[0].intoWater);
    CHECK(f.ux[mid] > 0.9f);
    CHECK(std::hypot(f.vx[49 + 30 * side], f.vy[49 + 30 * side]) < std::hypot(f.vx[mid], f.vy[mid]));
    checkRivers(f, side);
}

TEST_CASE("RiverFlow/a bay and a channel round an island and a closed water stay still, a reach that leads off the map flows (1217)") {
    const int side = 64;
    std::vector<float> h(static_cast<size_t>(side) * side, 1.0f);
    for (int y = 14; y < 50; ++y) for (int x = 14; x < 40; ++x) h[x + y * side] = 0.0f;
    const auto lake = h;
    for (int x = 40; x < 52; ++x) for (int y = 30; y < 32; ++y) h[x + y * side] = 0.0f;   // a bay 12 long, 2 wide
    CHECK(flowOf(h, side).rivers.empty());
    for (int x = 52; x < side; ++x) for (int y = 30; y < 32; ++y) h[x + y * side] = 0.0f;   // it goes on to the map edge
    CHECK(flowOf(h, side).rivers.size() == 1);
    h = lake;
    for (int y = 20; y < 44; ++y) for (int x = 17; x < 36; ++x) h[x + y * side] = 1.0f;     // the island leaves a channel of 3 at the west side
    CHECK(flowOf(h, side).rivers.empty());
    h.assign(h.size(), 1.0f);
    for (int x = 8; x < 56; ++x) for (int y = 30; y < 32; ++y) h[x + y * side] = 0.0f;      // long and narrow, but closed at both ends (mc1_0103)
    CHECK(flowOf(h, side).rivers.empty());
}

TEST_CASE("RiverFlow/a ford of up to 3 vertices does not cut the river; a wide lake is no river") {
    const int side = 64;
    auto h = straight(side, true);
    for (int x = 33; x <= 35; ++x) h[x + 30 * side] = h[x + 31 * side] = 1.0f;   // a ford of 3
    auto f = flowOf(h, side);
    CHECK(f.rivers.size() == 1);
    checkRivers(f, side);
    for (int x = 33; x <= 36; ++x) h[x + 30 * side] = h[x + 31 * side] = 1.0f;   // 4: two rivers
    CHECK(flowOf(h, side).rivers.size() == 2);
    for (int x = 0; x < side; ++x) h[x + 31 * side] = 1.0f;                      // one vertex wide: no river (mw4_hallor02)
    CHECK(flowOf(h, side).rivers.empty());
    std::vector<float> lake(static_cast<size_t>(side) * side, 1.0f);
    for (int y = 10; y < 50; ++y) for (int x = 10; x < 50; ++x) lake[x + y * side] = 0.0f;
    const auto l = flowOf(lake, side);
    int flowing = 0;
    for (int y = 16; y < 44; ++y) for (int x = 16; x < 44; ++x) flowing += l.river[x + y * side] >= 0;
    CHECK(flowing == 0);
}

#include "doctest.h"
#include "../../code/salvo_roll.h"
#include <bit>
#include <random>

// Trigger paths: code/salvo_roll.h, code/weaponbolt.cpp (rollMissileSalvo, splitSalvo), code/*weapons.cpp fire sites.
using namespace mc2::combat;

TEST_CASE("salvo roll/draw count is rack-1 and the first draw is the shot's own roll")
{
    for (int rack : {2, 5, 10, 15, 20}) {
        int draws = 0;
        const auto r = rollSalvo(0, 100, rack, [&] { ++draws; return 99L; });
        CHECK(draws == rack - 1);
        CHECK(r.hits == rack);   // chance 100: every roll < 100 hits
    }
    int draws = 0;
    CHECK(rollSalvo(50, 50, 5, [&] { ++draws; return 0L; }).hits == 4);   // first roll misses (50 !< 50), four draws hit
    CHECK(rollSalvo(49, 50, 5, [&] { ++draws; return 99L; }).hits == 1);  // only the first hits
    CHECK(rollSalvo(0, 0, 1, [&] { return 0L; }).hits == 0);
}

TEST_CASE("salvo roll/spread mask has popcount == hits and a head hit whenever hits > 0")
{
    for (int rack = 2; rack <= 40; ++rack)
        for (int hits = 0; hits <= rack; ++hits) {
            const uint64_t m = spreadMask(hits, rack);
            CHECK(std::popcount(m) == hits);
            if (hits > 0) CHECK((m & 1u) == 1u);
            if (rack < 64) CHECK((m >> rack) == 0u);
        }
    CHECK(spreadMask(0, 5) == 0u);
}

TEST_CASE("salvo roll/expected hits over seeded rolls equals chance x rack within 0.5 percent")
{
    std::mt19937 gen(12345);
    std::uniform_int_distribution<long> d(0, 99);
    for (long chance : {25L, 50L, 75L}) {
        const int rack = 20, salvos = 100000;
        long total = 0, none = 0, all = 0;
        for (int i = 0; i < salvos; ++i) {
            const auto r = rollSalvo(d(gen), chance, rack, [&] { return d(gen); });
            total += r.hits;
            none += r.hits == 0;
            all += r.hits == rack;
        }
        const double mean = static_cast<double>(total) / salvos / rack;
        CHECK(mean == doctest::Approx(chance / 100.0).epsilon(0.005));
        CHECK(none < salvos / 100);   // not all-or-nothing
        CHECK(all < salvos / 100);
    }
}

TEST_CASE("salvo roll/scatter offsets are fixed and inside the 6..14 unit ring")
{
    for (int i = 0; i < 40; ++i) {
        const auto a = scatterOffset(i), b = scatterOffset(i);
        CHECK(a.x == b.x);
        CHECK(a.y == b.y);
        const float r = std::sqrt(a.x * a.x + a.y * a.y);
        CHECK(r >= 5.99f);
        CHECK(r <= 14.01f);
    }
}

// C03 (review 2b L1): the offsets of a rack of up to 19 missed missiles, as bit patterns. The same row must pass on every system
// and compiler that is to play with the others: it is part of the cross-system proof, so never re-record it for one system.
TEST_CASE("salvo roll/scatter offsets have the same bits on every system")
{
    static constexpr std::uint32_t want[19][2] = {
        {0xc08d9327u, 0x4081b1b4u}, {0x3f1fdd25u, 0xc0e3b23du}, {0x40a152c5u, 0x40d26ae0u}, {0xc1148d13u, 0xbfd2365au},
        {0x410eb715u, 0xc0b59146u}, {0xc042a0dau, 0x413500aeu}, {0xc0bda172u, 0xc1368f8du}, {0x41526874u, 0x4099ae56u},
        {0xc0b1796cu, 0x40128492u}, {0x4041c20cu, 0xc0cf0667u}, {0x401eb4c3u, 0x40fcfd62u}, {0xc1028600u, 0xc0974804u},
        {0x4125329au, 0xc0114636u}, {0xc0d79742u, 0x41195416u}, {0xbfd37e94u, 0xc14c022du}, {0x412b4816u, 0x41105b1bu},
        {0xc0bfd606u, 0x3e7ddd54u}, {0x40a2049au, 0xc0a13adau}, {0xbec3f402u, 0x41046e10u},
    };
    for (int i = 0; i < 19; ++i) {
        CAPTURE(i);
        const auto offset = scatterOffset(i);
        CHECK(std::bit_cast<std::uint32_t>(offset.x) == want[i][0]);
        CHECK(std::bit_cast<std::uint32_t>(offset.y) == want[i][1]);
    }
}

TEST_CASE("salvo roll/a rolled miss never reconnects to the target, even when its miss point has no line of sight")
{
    using mc2::combat::SalvoRoute;
    using mc2::combat::routeFor;
    // LRM20, one rolled hit: the head bolt (index 0) is the hit, every other index is a miss that lands on the ground.
    int toTarget = 0, toGround = 0;
    for (int index = 1; index < 20; ++index)
        (routeFor(1, 20, index, true, true) == SalvoRoute::Stock ? toTarget : toGround)++;
    CHECK(toTarget == 0);
    CHECK(toGround == 19);
    // Hits spread over the rack keep their direct connect; the rest go to the ground.
    int hits = 0;
    for (int index = 1; index < 20; ++index) hits += routeFor(10, 20, index, true, true) == SalvoRoute::Stock;
    CHECK(hits == 9);   // 10 hits in the rack, one of them the head bolt
    // A full miss at a ground point scatters; a stock salvo (no plan) is untouched.
    CHECK(routeFor(0, 20, 5, false, true) == SalvoRoute::FullMissScatter);
    CHECK(routeFor(-1, 20, 5, true, true) == SalvoRoute::Stock);
}

TEST_CASE("salvo roll/miss point: first visible candidate, and with all four blocked the last stands (never the target)")
{
    using mc2::combat::pickMissPoint;
    int calls = 0;
    auto p = pickMissPoint(100.0f, 200.0f, 25.0f, [&](float, float) { ++calls; return true; });
    CHECK(calls == 1);
    CHECK(p.x == 125.0f);
    CHECK(p.y == 200.0f);
    calls = 0;
    p = pickMissPoint(100.0f, 200.0f, 25.0f, [&](float, float) { ++calls; return false; });   // all four blocked
    CHECK(calls == 4);
    CHECK(p.x == 100.0f);
    CHECK(p.y == 175.0f);   // the last candidate, 25 units from the centre: a ground point, not the target
    CHECK((p.x != 100.0f || p.y != 200.0f));
}

// MISSILE-1221 item 1: an all-miss salvo whose four miss points are out of sight lands on the ground, head and all 19 others.
#include <fstream>
#include <sstream>
#include <string>
static std::string readRepoFile(const char* relPath)
{
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + relPath, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

TEST_CASE("salvo roll/all-miss salvo: every one of 20 missiles goes to a ground point, none to the target")
{
    // The head connects to the last candidate on the ground (position connect: no dest, a target position), so the others follow it.
    for (int index = 1; index < 20; ++index) {
        const SalvoDest where = destFor(0, 20, index, /*hasDest*/ false, /*hasTargetPoint*/ true, /*missPointValid*/ false);
        CHECK(where == SalvoDest::Scatter);
        CHECK(where != SalvoDest::Target);
    }
    // Partial salvo: the missed share goes to the miss point, the hits to the target.
    int toTarget = 0, toGround = 0;
    for (int index = 1; index < 20; ++index) {
        const SalvoDest where = destFor(5, 20, index, true, false, true);
        (where == SalvoDest::Target ? toTarget : toGround)++;
    }
    CHECK(toTarget == 4);    // spread mask: 5 hits, the head is one of them
    CHECK(toGround == 15);
}

TEST_CASE("salvo roll/mech, vehicle and turret miss paths never connect a missile shot to the target")
{
    for (const char* file : {"code/mech_weapons.cpp", "code/gvehicl_weapons.cpp", "code/turret_weapons.cpp"}) {
        const std::string text = readRepoFile(file);
        REQUIRE_FALSE(text.empty());
        CHECK(text.find("connect(this,target,&curShotInfo") == std::string::npos);   // the all-LOS-blocked missile path
        CHECK(text.find("connect(this,positionOffset,&curShotInfo") != std::string::npos);
    }
}

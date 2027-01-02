// Trigger: code/career_threat.h, data/career/threat.fit.
#include "doctest.h"
#include "career_threat.h"
#include "difficulty_estimate.h"
#include <fstream>
#include <iterator>
#include <map>

using namespace mc2::career::threat;

namespace {
Params shipped() {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/data/career/threat.fit", std::ios::binary);
    REQUIRE(in);
    const auto p = readThreat(std::string(std::istreambuf_iterator<char>(in), {}));
    REQUIRE(p.has_value());
    return *p;
}
Sides carver() {
    Sides s;
    s.side[0] = {30000, 27800, 100, -1};
    s.side[1] = {30000, 21400, 100, -1};
    return s;
}
}

TEST_CASE("Career threat: a loss of the stronger side moves its figure and the level") {
    const auto p = shipped();
    Sides s = carver();
    CHECK(level(s) == 24600);
    const auto terms = afterMission(s, 16700, 0, p);
    CHECK(s.side[0].figure == 26409);
    CHECK(level(s) == 23904);
    CHECK(terms.size() == 1);
}

TEST_CASE("Career threat: reinforcements land once, on their day") {
    const auto p = shipped();
    Sides s = carver();
    s.side[1].figure = 10000;                                   // under 60 percent of 27800
    monthly(s, 1, 100, 7, p);
    const long day = s.side[1].pendingDay;
    CHECK(day >= 100 + p.delayMin);
    CHECK(day <= 100 + p.delayMax);
    monthly(s, 1, 101, 7, p);                                   // a second call before the landing asks for nothing more
    CHECK(s.side[1].pendingDay == day);
    const long before = s.side[1].figure;
    arrivals(s, day - 1, p);
    CHECK(s.side[1].figure == before);
    CHECK(arrivals(s, day, p).size() == 1);
    const long landed = s.side[1].figure;
    CHECK(landed == before + s.side[1].power * p.reinforceAdd / 100);
    CHECK(arrivals(s, day, p).empty());
    CHECK(s.side[1].figure == landed);
}

TEST_CASE("Career threat: the base missions sort into the steps") {
    const auto p = shipped();
    std::map<std::string, int> count;
    for (const auto& m : mc2::difficulty::kMissions) ++count[step(p, m.bv)];
    REQUIRE(count.size() == p.steps.size());
    const int expected[] = {2, 4, 7, 4, 5, 2};
    for (std::size_t i = 0; i < p.steps.size(); ++i) {
        CHECK(count[p.steps[i].name] == expected[i]);
        if (i > 0) CHECK(step(p, p.steps[i].from - 1) == p.steps[i - 1].name);   // the cut line itself
        CHECK(step(p, p.steps[i].from) == p.steps[i].name);
    }
}

TEST_CASE("Career threat: the side bonus is kept in bounds and pay follows it") {
    const auto p = shipped();
    CHECK(sideBonus(p, 30000, 15000) == 160);
    CHECK(sideBonus(p, 10000, 20000) == 80);
    CHECK(pay(p, 10000, 100) == 35000);
    CHECK(pay(p, 400000, 160) == 2240000);                      // the product passes 32 bits
    const auto t = scatter(p, 27800);
    CHECK(t[0] == 16680);
    CHECK(t[1] == 27800);
    CHECK(t[2] == 41700);
}

TEST_CASE("Career threat: rows round trip") {
    Sides s = carver();
    s.systemId = 9;
    s.farMonths = 1;
    s.lastMonth = 4;
    s.leader = 0;
    s.moved = 1;
    s.side[1].pendingDay = 55;
    const auto back = fromRows(toRows(s));
    REQUIRE(back.has_value());
    CHECK(*back == s);
}

TEST_CASE("Career threat: a front needs two distinct monthly settlements and moves once") {
    const auto p = shipped();
    Sides s = carver();
    s.side[1].figure = 10000;                                   // 278 percent, and no power to call on, so nothing lands between the months
    s.side[1].power = 0;
    monthly(s, 1, 100, 7, p);
    monthly(s, 1, 101, 7, p);                                   // the same month again is not a second settlement
    CHECK(s.side[0].commitment == 100);
    monthly(s, 2, 130, 7, p);
    CHECK(s.side[0].commitment == p.frontCommitment);
    bool again = false;
    for (Num m = 3; m < 6; ++m) for (const auto& t : monthly(s, m, 100 + m * 30, 7, p)) again |= t.starts_with("front") || t.starts_with("call");
    CHECK_FALSE(again);
    Sides b = carver();
    b.side[1].power = 0;
    b.side[1].figure = 10000;
    monthly(b, 1, 100, 7, p);
    b.side[1].figure = 21400;                                   // balanced in month 2: the streak restarts
    monthly(b, 2, 130, 7, p);
    b.side[1].figure = 10000;
    monthly(b, 3, 160, 7, p);
    CHECK(b.side[0].commitment == 100);
}

TEST_CASE("Career threat: yearly growth once, a loss cannot pass the figure, an overdue landing keeps its day") {
    const auto p = shipped();
    Sides s = carver();
    monthly(s, 12, 360, 7, p);
    monthly(s, 12, 361, 7, p);
    CHECK(s.side[0].power == 30000 + 30000 * p.growthPermille / 1000);
    s.side[1].figure = 100;
    const auto t = afterMission(s, 16700, 1, p);
    CHECK(s.side[1].figure == 0);
    CHECK(t[0].find("-100 ") != std::string::npos);
    s.side[0].pendingDay = 400;
    CHECK(arrivals(s, 450, p)[0].find("due day 400") != std::string::npos);
}

TEST_CASE("Career threat: drift reaches its target") {
    const auto p = shipped();
    Sides s = carver();
    s.side[0].power = 6000;
    s.side[0].figure = 6049;
    drift(s, 400, p);
    CHECK(s.side[0].figure == 6000);
}

TEST_CASE("Career threat: a bad threat file or a bad row is refused") {
    const std::string head = "[Steps]\nl Count = 1\nst Step1Name = \"A\"\nl Step1From = 0\n[Time]\nl DriftPermillePerDay = ";
    CHECK_FALSE(readThreat(head + "typo\n").has_value());
    CHECK_FALSE(readThreat(head + "20x\n").has_value());
    const auto hex = readThreat(head + "0x14\n");
    REQUIRE(hex.has_value());
    CHECK(hex->driftPermille == 20);
    auto rows = toRows(carver());
    auto dup = rows;
    dup.push_back(rows[0]);
    CHECK_FALSE(fromRows(dup).has_value());
    rows.back() = "side1 30000 27800";
    CHECK_FALSE(fromRows(rows).has_value());
    rows.back() = "side1 30000 27800 100 -1 5";
    CHECK_FALSE(fromRows(rows).has_value());
    rows.pop_back();
    CHECK_FALSE(fromRows(rows).has_value());
}

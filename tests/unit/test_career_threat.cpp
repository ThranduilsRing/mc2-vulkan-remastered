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
    for (std::size_t i = 0; i < p.steps.size(); ++i) CHECK(count[p.steps[i].name] == expected[i]);
}

TEST_CASE("Career threat: the side bonus is kept in bounds and pay follows it") {
    const auto p = shipped();
    CHECK(sideBonus(p, 30000, 15000) == 160);
    CHECK(sideBonus(p, 10000, 20000) == 80);
    CHECK(pay(p, 10000, 100) == 35000);
    const auto t = scatter(p, 27800);
    CHECK(t[1] == 27800);
    CHECK(t[0] < t[1]);
    CHECK(t[2] == 41700);
}

TEST_CASE("Career threat: rows round trip") {
    Sides s = carver();
    s.systemId = 9;
    s.farMonths = 1;
    s.side[1].pendingDay = 55;
    const auto back = fromRows(toRows(s));
    REQUIRE(back.has_value());
    CHECK(*back == s);
}

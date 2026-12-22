// Trigger: code/career_travel.h and LogisticsData::travelCareer (code/logisticsdata_career.cpp). GAMEPLAY-18.10 career C2: jumps
// between the four systems cost days and one fee from the logistics C-bills; career.funds mirrors the ledger (B decision 1).
#include "doctest.h"
#include "career_travel.h"
#include <fstream>
#include <iterator>
#include <string>

using namespace mc2::career;

namespace {
State company(long funds = 100000) {
    State s; REQUIRE(s.start("Jump Company", funds));
    return s;
}
// The caller's side (LogisticsData::travelCareer): take the fee from the ledger once, then apply. Here the ledger is the mirror.
bool jump(State& s, std::string_view to) {
    if (!travelRefusal(s, to, s.funds).empty()) return false;
    return travel(s, to, s.funds - findRoute(s.location, to)->cost);
}
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + rel, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}

TEST_CASE("Career travel: every pair of the four systems is one symmetric jump with a cost and days") {
    for (const auto& a : sector)
        for (const auto& b : sector) {
            CAPTURE(a.id); CAPTURE(b.id);
            const auto ab = findRoute(a.id, b.id), ba = findRoute(b.id, a.id);
            if (std::string_view(a.id) == b.id) { CHECK_FALSE(ab); continue; }
            REQUIRE(ab); REQUIRE(ba);
            CHECK(ab->days == ba->days);
            CHECK(ab->cost == ba->cost);
            CHECK(ab->days >= 1);
            CHECK(ab->cost > 0);
            CHECK(ab->days <= maxDays);
        }
    CHECK_FALSE(findRoute("ember_quay", "nowhere"));
}

TEST_CASE("Career travel: a jump moves the company, passes days and mirrors the ledger after one fee") {
    State s = company();
    const auto route = *findRoute("ember_quay", "glassmere");
    REQUIRE(jump(s, "glassmere"));
    CHECK(s.location == "glassmere");
    CHECK(s.day == route.days);
    CHECK(s.funds == 100000 - route.cost);
    CHECK(valid(s));
    REQUIRE(jump(s, "ember_quay"));
    CHECK(s.funds == 100000 - 2 * route.cost);
    CHECK(s.day == 2 * route.days);
}

TEST_CASE("Career travel: refusals leave the state untouched") {
    State s = company(5000);
    const State before = s;
    CHECK(travelRefusal(s, "glassmere", s.funds) == "not enough C-bills for the jump");
    CHECK(travelRefusal(s, "ember_quay", s.funds) == "the company is already there");
    CHECK(travelRefusal(s, "nowhere", s.funds) == "unknown system");
    CHECK(travelRefusal(State{}, "glassmere", 1000000) == "no career is running");
    CHECK_FALSE(travel(s, "glassmere", -10000));
    CHECK(s.location == before.location);
    CHECK(s.funds == before.funds);
    CHECK(s.day == before.day);
    // A held contract pins the company until it settles.
    State held = company();
    const std::array<MissionSource, 1> catalog{{{"fixture-mod", "fixture_mission", "fp", "Ember Quay Cooperative", "Hold", 0, true}}};
    REQUIRE(held.accept(CatalogGenerator(catalog).offers(held).at(0)));
    CHECK(travelRefusal(held, "glassmere", held.funds) == "finish or settle the contract before jumping");
    CHECK_FALSE(travel(held, "glassmere", held.funds - 15000));
    CHECK(held.location == "ember_quay");
    // The calendar bound.
    State late = company(); late.day = maxDay - 1;
    CHECK(travelRefusal(late, "glassmere", late.funds) == "the calendar would pass the save bound");
}

TEST_CASE("Career travel: the adapter takes the fee once, before the jump, and puts it back on a refusal") {
    const std::string src = readSource("/code/logisticsdata_career.cpp");
    const auto at = src.find("std::string LogisticsData::travelCareer(");
    REQUIRE(at != std::string::npos);
    const std::string fn = src.substr(at, src.find("\n}\n", at) - at);
    const auto refusal = fn.find("travelRefusal( career, to, before )");
    const auto fee = fn.find("decrementCBills( static_cast<int>( route->cost ) )");
    const auto apply = fn.find("cr::travel( career, to, getCBills() )");
    REQUIRE(refusal != std::string::npos); REQUIRE(fee != std::string::npos); REQUIRE(apply != std::string::npos);
    std::size_t fees = 0;
    for (auto at2 = fn.find("decrementCBills("); at2 != std::string::npos; at2 = fn.find("decrementCBills(", at2 + 1)) ++fees;
    CHECK(fees == 1);   // the fee leaves the ledger once
    CHECK(refusal < fee);
    CHECK(fee < apply);
    CHECK(fn.find("addCBills( static_cast<int>( route->cost ) )") > apply);   // the refund only on the refused path
    CHECK(fn.find("career.funds =") == std::string::npos);                  // funds move only through travel()'s mirror
}

// Trigger: hireRefusal / mirrorFunds (code/career_launch.h), LogisticsData::careerHirable / hireCareerPilot
// (code/logisticsdata_career.cpp), drawHiring (code/career_preview.h). GAMEPLAY-18.13 career C5: hiring from the hub, between contracts.
#include "doctest.h"
#include "career_launch.h"
#include "campaign_economy.h"
#include <fstream>
#include <iterator>
#include <string>

using namespace mc2::career;

namespace {
State company(long funds = 100000) {
    State s; REQUIRE(s.start("Hire Company", funds));
    return s;
}
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + rel, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
std::string function(const std::string& src, const char* head) {
    const auto at = src.find(head);
    REQUIRE(at != std::string::npos);
    return src.substr(at, src.find("\n}\n", at) - at);
}
}

TEST_CASE("Career hiring: refused outside the between-contract board, when not for hire, or when the C-bills fall short") {
    const long fee = mc2::economy::hireCost(mc2::economy::pilotSalary(4.0f, 5.0f));
    REQUIRE(fee > 0);
    State s = company();
    CHECK(hireRefusal(s, true, fee, s.funds).empty());
    CHECK(hireRefusal(s, false, fee, s.funds) == "this pilot is not for hire");
    CHECK(hireRefusal(s, true, fee, fee - 1) == "not enough C-bills to hire this pilot");
    CHECK(hireRefusal(s, true, -1, s.funds) == "the hire fee is out of range");
    CHECK(hireRefusal(State{}, true, fee, s.funds) == "no career is running");
    const std::array<MissionSource, 1> catalog{{{"fixture-mod", "fixture_mission", "fp", "Ember Quay Cooperative", "Hold", 0, true}}};
    REQUIRE(s.accept(CatalogGenerator(catalog).offers(s).at(0)));
    CHECK(hireRefusal(s, true, fee, s.funds) == "finish or settle the contract before hiring");
}

TEST_CASE("Career hiring: funds mirror the ledger after a hire; an inactive career or an out-of-range ledger is refused") {
    State s = company();
    CHECK(mirrorFunds(s, 76000));
    CHECK(s.funds == 76000);
    CHECK(valid(s));
    CHECK_FALSE(mirrorFunds(s, maxMoney + 1));
    CHECK(s.funds == 76000);
    State off;
    CHECK_FALSE(mirrorFunds(off, 5));
    CHECK(off.funds == State{}.funds);
}

TEST_CASE("Career hiring: the adapter hires through the campaign economy only, and the hub only through the adapter") {
    const std::string src = readSource("/code/logisticsdata_career.cpp");
    const std::string hire = function(src, "std::string LogisticsData::hireCareerPilot(");
    const auto refusal = hire.find("cr::hireRefusal( career, pilot != nullptr, pilot ? hireCostOf( *pilot ) : 0, before )");
    const auto paid = hire.find("hirePilot( *pilot )");
    const auto mirror = hire.find("cr::mirrorFunds( career, getCBills() )");
    REQUIRE(refusal != std::string::npos); REQUIRE(paid != std::string::npos); REQUIRE(mirror != std::string::npos);
    CHECK(refusal < paid);
    CHECK(paid < mirror);
    CHECK(hire.find("decrementCBills") == std::string::npos);   // the only fee is hirePilot's own
    CHECK(hire.find("for ( LogisticsPilot* p : hirablePilots() )") != std::string::npos);   // only a listed pilot can be hired
    const std::string listed = function(src, "std::vector<LogisticsPilot*> LogisticsData::careerHirable(");
    CHECK(listed.find("career.phase != cr::Phase::board && career.phase != cr::Phase::settled") != std::string::npos);
    const std::string hub = readSource("/code/career_preview.h");
    const std::string draw = function(hub, "inline void drawHiring(");
    CHECK(draw.find("data.careerHirable()") != std::string::npos);
    CHECK(draw.find("data.hireCareerPilot(pilot->getFileName())") != std::string::npos);
    CHECK(draw.find("hirePilot(") == std::string::npos);
    CHECK(draw.find("setAvailable") == std::string::npos);
}

// Trigger: code/career_repair.h, debriefResult's fees (code/career_launch.h), LogisticsData::careerMechDamage / careerDebrief
// (code/logisticsdata_career.cpp). GAMEPLAY-18.14 career C6: repair fees at a career debrief, paid once at settle.
#include "doctest.h"
#include "career_launch.h"
#include "career_repair.h"
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace mc2::career;

namespace {
const std::array<MissionSource, 1> catalog{{{"fixture-mod", "fixture_mission", "fp", "Ember Quay Cooperative", "Hold", 20000, true}}};
State deployed() {
    State s; REQUIRE(s.start("Repair Company", 100000));
    REQUIRE(s.accept(CatalogGenerator(catalog).offers(s).at(0)));
    REQUIRE(s.launch(catalog[0]));
    return s;
}
bool payAndSettle(State& s, long id) { return s.settle(id, s.funds + s.settlementDelta()); }
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + rel, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}

TEST_CASE("Career repair: the fee is armor and structure points lost, rounded per mech, never negative, capped") {
    CHECK(repairFee(std::vector<MechDamage>{}) == 0);
    CHECK(repairFee(std::vector<MechDamage>{{10, 0}}) == 10 * cbillsPerArmorPoint);
    CHECK(repairFee(std::vector<MechDamage>{{0, 4}}) == 4 * cbillsPerStructurePoint);
    CHECK(repairFee(std::vector<MechDamage>{{2.4, 0.6}, {1.5, 0}}) == (2 + 2) * cbillsPerArmorPoint + 1 * cbillsPerStructurePoint);
    CHECK(repairFee(std::vector<MechDamage>{{-5, -5}}) == 0);
    CHECK(repairFee(std::vector<MechDamage>{{1e12, 1e12}}) == maxFee);
}

TEST_CASE("Career repair: fees are owed win or lose and settle takes them from the ledger once") {
    State won = deployed();
    const auto r = debriefResult(won, "fixture_mission", true, 7000);
    CHECK(r.won);
    CHECK(r.fees == 7000);
    REQUIRE(won.finish(won.contract->id, r));
    CHECK(won.settlementDelta() == 20000 - 7000);
    REQUIRE(payAndSettle(won, won.contract->id));
    CHECK(won.funds == 100000 + 13000);
    CHECK_FALSE(payAndSettle(won, won.contract->id));   // never twice

    State lost = deployed();
    const auto l = debriefResult(lost, "fixture_mission", false, 9000);
    REQUIRE(lost.finish(lost.contract->id, l));
    CHECK(lost.settlementDelta() == -9000);
    REQUIRE(payAndSettle(lost, lost.contract->id));
    CHECK(lost.funds == 91000);

    State other = deployed();   // another mission played: not won, still pays its repairs
    const auto o = debriefResult(other, "acb_carver_05", true, 300);
    CHECK_FALSE(o.won);
    CHECK(o.fees == 300);
    CHECK(debriefResult(State{}, "x", true, 500).fees == 0);   // no contract: no fee
    CHECK(debriefResult(deployed(), "fixture_mission", true, -40).fees == 0);
}

TEST_CASE("Career repair: the debrief reads damage only for a deployed career contract and only the player's BattleMechs") {
    const std::string src = readSource("/code/logisticsdata_career.cpp");
    const auto at = src.find("void LogisticsData::careerDebrief(");
    REQUIRE(at != std::string::npos);
    const std::string fn = src.substr(at, src.find("\n}\n", at) - at);
    const auto guard = fn.find("if ( career.phase != cr::Phase::deployed || !career.contract ) return;");
    const auto read = fn.find("careerMechDamage()");
    REQUIRE(guard != std::string::npos); REQUIRE(read != std::string::npos);
    CHECK(guard < read);                                        // a stock (non-career) mission end never computes it
    CHECK(fn.find("cr::debriefResult( career, played, won, repair )") != std::string::npos);
    CHECK(fn.find("addCBills(") == std::string::npos);         // the debrief only reads the ledger; settle is the one that pays
    CHECK(fn.find("decrementCBills(") == std::string::npos);
    const auto dmg = src.find("std::vector<mc2::career::MechDamage> LogisticsData::careerMechDamage(");
    REQUIRE(dmg != std::string::npos);
    const std::string damage = src.substr(dmg, src.find("\n}\n", dmg) - dmg);
    CHECK(damage.find("mover->getObjectClass() != BATTLEMECH") != std::string::npos);
    CHECK(damage.find("mover->getCommanderId() != Commander::home->getId()") != std::string::npos);
    CHECK(damage.find("curArmor =") == std::string::npos);     // read-only on the sim
    CHECK(damage.find("curInternalStructure =") == std::string::npos);
}

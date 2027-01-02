// Trigger: code/career_state.h settle/settlementDelta, code/career_launch.h debriefResult, LogisticsData::careerDebrief/settleCareer
// (code/logisticsdata_career.cpp) and their call sites in code/logistics.cpp. GAMEPLAY-18.6 career B3: the debrief hook, and a settle
// that pays the logistics ledger once and only mirrors it (owner pick 12-17 11:34, B decision 1).
#include "doctest.h"
#include "career_launch.h"
#include <fstream>
#include <iterator>

using namespace mc2::career;

namespace {
const MissionSource paid{"carver-v-marik-intervention-4d783818", "acb_carver_01", "cv1-0000000000000001", "Ember Quay Cooperative",
    "Complete the authored mission objectives", 25000, true};
State deployedOn(const MissionSource& s, long funds = 70000) {
    State st; REQUIRE(st.start("Co", funds));
    REQUIRE(st.accept({1, s, 1}));
    REQUIRE(st.launch(s));
    return st;
}
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + rel, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}

TEST_CASE("Career debrief: only the contract's own mission can win it") {
    const State s = deployedOn(paid);
    CHECK(debriefResult(s, "acb_carver_01", true).won);
    CHECK(debriefResult(s, "ACB_Carver_01", true).won);                 // the campaign's FileName case need not match
    CHECK_FALSE(debriefResult(s, "acb_carver_02", true).won);           // the player picked another campaign mission
    CHECK_FALSE(debriefResult(s, "acb_carver_01", false).won);          // a loss or an abort
    CHECK(debriefResult(s, "acb_carver_01", true).fees == 0);           // no career fees in B
    CHECK_FALSE(debriefResult(State{}, "acb_carver_01", true).won);     // no contract
}

TEST_CASE("Career settle: the ledger is the only money; settle mirrors it and never adds the payout itself") {
    State s = deployedOn(paid);
    REQUIRE(s.finish(1, {true, 0}));
    CHECK(s.settlementDelta() == 25000);
    // The campaign paid its objectives into the ledger (95000 now); the contract's own delta is paid by the caller.
    REQUIRE(s.settle(1, 95000));
    CHECK(s.funds == 95000);                                            // not 95000 + 25000: nothing is paid twice
    CHECK(s.day == 1);
    CHECK(s.reputation == 1);
    CHECK(s.phase == Phase::settled);
    CHECK_FALSE(s.settle(1, 95000));                                    // one settle per contract
    CHECK(valid(s));

    State lost = deployedOn(paid);
    REQUIRE(lost.finish(1, {false, 3000}));
    CHECK(lost.settlementDelta() == -3000);                             // a loss pays no payout, still owes its fees
    REQUIRE(lost.settle(1, 67000));
    CHECK(lost.funds == 67000);
    CHECK(lost.reputation == -1);
}

TEST_CASE("Career settle: a ledger balance past the save bounds is refused and nothing changes") {
    State s = deployedOn(paid);
    REQUIRE(s.finish(1, {true, 0}));
    const State before = s;
    CHECK_FALSE(s.settle(1, maxMoney + 1));
    CHECK_FALSE(s.settle(1, -maxMoney - 1));
    CHECK_FALSE(s.settle(2, 1000));                                     // another contract id
    CHECK(s.phase == Phase::debrief);
    CHECK(s.funds == before.funds);
    CHECK(s.day == before.day);
}

TEST_CASE("Career debrief: the hooks sit where the campaign ends a mission, and the settle pays before it mirrors") {
    const std::string logistics = readSource("/code/logistics.cpp");
    const auto debrief = logistics.find("careerDebrief( scenarioResult == mis_PLAYER_WIN_BIG )");
    const auto completed = logistics.find("LogisticsData::instance->setMissionCompleted( )");
    REQUIRE(debrief != std::string::npos);
    REQUIRE(completed != std::string::npos);
    CHECK(debrief < completed);                                         // debriefed before the campaign's completion (and its soak exit)
    const auto saved = logistics.find("careerDebriefSave()");
    REQUIRE(saved != std::string::npos);
    CHECK(saved > completed);                                           // the debrief save follows the completion, the pay and the recovery
    CHECK(logistics.find("mc2::career::settleReachable()") != std::string::npos);   // the hub's predicate, not a second copy
    CHECK(logistics.find("career.phase == mc2::career::Phase::debrief") != std::string::npos);
    const std::string adapter = readSource("/code/logisticsdata_career.cpp");
    const auto trial = adapter.find("trial.settle( id, before + delta )");
    const auto pay = adapter.find("addCBills( static_cast<int>( delta ) )");
    REQUIRE(trial != std::string::npos);
    REQUIRE(pay != std::string::npos);
    CHECK(trial < pay);                                                 // a refused settle moves no money
    CHECK(adapter.find("career = std::move( trial )", pay) != std::string::npos);   // the settled copy is taken over only after the ledger moved
    const std::string preview = readSource("/code/career_preview.h");
    CHECK(preview.find("state.settle(") == std::string::npos);          // the window settles through the ledger, never the bare state
    CHECK(preview.find("settleCareer()") != std::string::npos);
}

TEST_CASE("Career debrief: with CareerPreview off and no boot hook, no contract is left at debrief with no settle in reach") {
    // Astra HIGH-1 (pre-312): a save holding a deployed contract, played with the career window hidden, went to debrief and the won
    // mission returned to the main menu with nothing that could settle it. Both the debrief and the return wait on the settle path.
    const std::string logistics = readSource("/code/logistics.cpp");
    const auto gate = logistics.find("static bool careerSettleReachable()");
    REQUIRE(gate != std::string::npos);
    const auto body = logistics.substr(gate, logistics.find('}', gate) - gate);
    CHECK(body.find("mc2::career::settleReachable()") != std::string::npos);        // the hub's predicate, not a second copy
    const std::string hub = readSource("/code/career_preview.h");
    const auto pred = hub.find("inline bool settleReachable()");
    REQUIRE(pred != std::string::npos);
    const auto predBody = hub.substr(pred, hub.find('\n', pred) - pred);
    CHECK(predBody.find("previewEnabled()") != std::string::npos);                  // the career window is shown, or a career is active
    CHECK(predBody.find("BOOT_CAREER\">") != std::string::npos);                    // or the boot-career test hook settles
    CHECK(logistics.find("if ( !MPlayer && careerSettleReachable() )") != std::string::npos);
    CHECK(logistics.find("Phase::debrief && careerSettleReachable() )") != std::string::npos);
    CHECK(logistics.find("careerDebrief( scenarioResult == mis_PLAYER_WIN_BIG )") != std::string::npos);
    // Only those two career lines: nothing else in the campaign flow changes when the window is hidden.
    std::size_t uses = 0;
    for (auto at = logistics.find("careerSettleReachable()"); at != std::string::npos; at = logistics.find("careerSettleReachable()", at + 1)) ++uses;
    CHECK(uses == 3);                                                    // the definition and the two gated career lines
}

TEST_CASE("Career debrief: loading a save taken at debrief stays on the menu so the contract can settle") {
    const std::string menu = readSource("/code/mainmenu.cpp");
    const auto at = menu.find("a save taken at a career debrief");
    REQUIRE(at != std::string::npos);
    const auto body = menu.substr(at, 900);
    CHECK(body.find("Phase::debrief") != std::string::npos);
    CHECK(body.find("settleReachable()") != std::string::npos);
    CHECK(body.find("setDrawBackground( true )") != std::string::npos);
    CHECK(body.find("status = missionEntryStatus();") != std::string::npos);   // every other load goes on into the mission: logistics, or the briefing at home
}

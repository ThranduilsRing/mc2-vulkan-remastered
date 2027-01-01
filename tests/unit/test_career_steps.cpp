// Trigger: code/career_steps.h, code/career_features.h, and their callers in code/logisticsdata_career.cpp.
// One table of career steps: the runners call each feature's step in table order and skip the ones it does not have.
#include "doctest.h"
#include "career_features.h"
#include <string>
#include <vector>

using namespace mc2::career;

namespace {
std::string trace;
Contract offer(long id) { Contract c; c.id = id; return c; }
State debrief(bool won, long payout, long fees, Order order) {
    State s;
    s.order = order; s.phase = Phase::debrief; s.contract = offer(1); s.contract->source.payout = payout;
    s.result = {won, fees};
    return s;
}
}

TEST_CASE("Career steps: table order, null steps skipped") {
    trace.clear();
    const Step table[] = {
        {"a", [](State&, const Start&) { trace += "a"; }, [](const State&, std::vector<Contract>&) { trace += "A"; }},
        {"none"},
        {"c", [](State&, const Start&) { trace += "c"; }, [](const State&, std::vector<Contract>&) { trace += "C"; }},
    };
    State s;
    std::vector<Contract> board;
    runStarted(table, s, {});
    runOffers(table, s, board);
    CHECK(trace == "acAC");
    CHECK(firstRefusal(table, s, offer(1)).empty());
    CHECK(firstRefusal(features, s, offer(1)).empty());
}

TEST_CASE("Career steps: pay steps chain on what the one before returned") {
    const Step table[] = {
        {"plus", nullptr, nullptr, nullptr, nullptr, nullptr, [](const State&, Pay p) { p.earnedPayout += p.earnedPayout / 10; return p; }},
        {"fee", nullptr, nullptr, nullptr, nullptr, nullptr, [](const State&, Pay p) { p.assessedFees += 500; return p; }},
    };
    const State s = debrief(true, 20000, 0, Order::campaign);
    const Pay p = runPay(table, s, contractPay(s));
    CHECK(netDelta(s, p, 0) == 21500);
    CHECK(runPay(features, s, contractPay(s)).earnedPayout == 20000);
}

TEST_CASE("Career steps: the first refusal is the one said") {
    const Step table[] = {
        {"ok", nullptr, nullptr, [](const State&, const Contract&) { return std::string(); }},
        {"first", nullptr, nullptr, [](const State&, const Contract&) { return std::string("first says no"); }},
        {"second", nullptr, nullptr, [](const State&, const Contract&) { return std::string("second says no"); }},
    };
    CHECK(firstRefusal(table, State{}, offer(1)) == "first says no");
}

TEST_CASE("Career steps: an offers step shortens the board, the rest keeps its order") {
    const Step table[] = {{"drop", nullptr, [](const State&, std::vector<Contract>& b) { std::erase_if(b, [](const Contract& c) { return c.id == 2; }); }}};
    std::vector<Contract> board{offer(1), offer(2), offer(3)};
    runOffers(table, State{}, board);
    REQUIRE(board.size() == 2);
    CHECK(board[0].id == 1);
    CHECK(board[1].id == 3);
}

TEST_CASE("Career steps: fees above the balance meet the ALL MAPS floor after a cover step") {
    const Step table[] = {{"cover", nullptr, nullptr, nullptr, nullptr, nullptr, [](const State&, Pay p) { p.assessedFees -= 100; return p; }}};
    const State lost = debrief(false, 5000, 900, Order::allMaps);
    CHECK(netDelta(lost, runPay(table, lost, contractPay(lost)), 300) == -300);   // -800 floored to the balance
    CHECK(netDelta(lost, runPay(table, lost, contractPay(lost)), 2000) == -800);
    CHECK(netDelta(lost, runPay(features, lost, contractPay(lost)), 2000) == lost.settlementDelta(2000));
    const State campaign = debrief(false, 5000, 900, Order::campaign);
    CHECK(netDelta(campaign, contractPay(campaign), 300) == campaign.settlementDelta(300));
}

TEST_CASE("Career steps: a step that moves the money is caught") {
    State before, after;
    CHECK(stepKept(before, after));
    after.funds = 5;
    CHECK_FALSE(stepKept(before, after));
}

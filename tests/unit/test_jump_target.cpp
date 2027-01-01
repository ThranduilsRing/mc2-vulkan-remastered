#include "doctest.h"
#include "jump_target.h"
#include "tactical_order_queue.h"

TEST_CASE("jump target accepts passable ground in world range and ignores height") {
    const glm::vec3 from{1000, -2000, 800};
    CHECK(jumpTargetValid(true, true, from, {1300, -1600, -900}, 500));
    CHECK_FALSE(jumpTargetValid(true, true, from, {1300, -1599, 800}, 500));
    CHECK_FALSE(jumpTargetValid(false, true, from, from, 500));
    CHECK_FALSE(jumpTargetValid(true, false, from, from, 500));
    CHECK_FALSE(jumpTargetValid(true, true, from, from, 0));
}

TEST_CASE("jump order ingress requires a counted destination") {
    mc2::sim::TacticalOrder order;
    order.kind = mc2::sim::OrderKind::JumpToPoint;
    order.move.emplace();
    mc2::save::Archive missing([](std::string_view) {});
    order.validate(missing);
    CHECK_FALSE(missing.good());
    order.move->wayPath.points.push_back({1300, -1600, 100});
    order.move->wayPath.mode.push_back(mc2::sim::TravelMode::Jump);
    mc2::save::Archive counted;
    order.validate(counted);
    CHECK(counted.good());
}

#include "gate_in_the_way.h"
TEST_CASE("gate in the way: only a foreign undestroyed gate on a path that needs closed areas stops the order") {
    const GateOnPath own{true, false, true}, foreign{true, false, false}, dead{true, true, false}, none{false, false, false};
    const GateOnPath mixed[] = {own, dead, none, foreign};
    CHECK(gateInTheWay(true, mixed, 4) == -1);      // a path was found: untouched
    CHECK(gateInTheWay(false, mixed, 4) == 3);      // the first foreign shut gate
    CHECK(gateInTheWay(false, mixed, 3) == -1);     // own, destroyed, unresolved: none
    CHECK(gateInTheWay(false, mixed, 0) == -1);     // no gate on the way
    CHECK(gateNoticeDue(10.0f, -1.0f, 20.0f));
    CHECK_FALSE(gateNoticeDue(29.9f, 10.0f, 20.0f));
    CHECK(gateNoticeDue(30.0f, 10.0f, 20.0f));
}

TEST_CASE("gate fallback preserves movement intent") {
    const float keep = 384.0f;
    CHECK(gateStopPlan(0, true, false, 1000.0f, keep).redirect);        // a move, slow or fast: only the point changes (the order keeps its mode)
    CHECK(gateStopPlan(0, false, true, 1000.0f, keep).redirect);        // an attack that pursues
    CHECK_FALSE(gateStopPlan(0, false, false, 1000.0f, keep).redirect); // hold-position attack stays as given
    CHECK(gateStopPlan(0, false, false, 1000.0f, keep).notice);
    CHECK_FALSE(gateStopPlan(-1, true, true, 1000.0f, keep).redirect);  // no blocking gate: nothing changes
    CHECK_FALSE(gateStopPlan(-1, true, true, 1000.0f, keep).notice);
}

TEST_CASE("gate notice does not require an approach move") {
    const float keep = 384.0f;
    for (const float d : {100.0f, 384.0f}) {
        const GateStop plan = gateStopPlan(2, true, true, d, keep);
        CHECK(plan.notice);
        CHECK_FALSE(plan.redirect);
    }
    CHECK(gateStopPlan(2, true, true, 384.5f, keep).redirect);
    GateNoticeHistory history;       // a group next to the gate: one line, and another after the cooldown while still near
    CHECK(history.due(7, 100.0f, 20.0f));
    CHECK_FALSE(history.due(7, 100.0f, 20.0f));
    CHECK(history.due(7, 120.0f, 20.0f));
}

TEST_CASE("gate notice resets across mission and clock changes") {
    GateNoticeHistory history;
    CHECK(history.due(7, 500.0f, 20.0f));
    CHECK_FALSE(history.due(7, 519.0f, 20.0f));   // same mission, within 20 s
    CHECK(history.due(7, 520.0f, 20.0f));         // at 20 s
    CHECK(history.due(7, 30.0f, 20.0f));          // restart / earlier save / next mission reusing ID 7: time ran backwards
    CHECK_FALSE(history.due(7, 40.0f, 20.0f));
    CHECK(history.due(8, 40.0f, 20.0f));          // another gate is its own line
}

TEST_CASE("gate fallback follows the stance the order will run under") {
    using mc2::stance::UnitStance;
    const long optimal = mc2::stance::kRangeOptimal, current = mc2::stance::kRangeCurrent;
    CHECK_FALSE(gateAttackPursues(UnitStance::Defensive, optimal, true));   // Defensive holds ground whatever the order says
    CHECK(gateAttackPursues(UnitStance::Aggressive, optimal, false));
    CHECK(gateAttackPursues(UnitStance::Default, optimal, true));
    CHECK_FALSE(gateAttackPursues(UnitStance::Aggressive, current, false)); // explicit hold-position stays so
    CHECK_FALSE(gateStopPlan(0, false, gateAttackPursues(UnitStance::Defensive, optimal, true), 1000.0f, 384.0f).redirect);
}

TEST_CASE("gate notice history is emptied by a mission start without any encounter") {
    GateNoticeHistory& history = gateNoticeHistory();
    history = {};
    CHECK(history.due(7, 100.0f, 20.0f));
    gateNoticeHistory() = {};                       // Mission::start / destroy
    CHECK(gateNoticeHistory().due(7, 105.0f, 20.0f));   // same ID, 5 s later on the new timeline
    gateNoticeHistory() = {};
}

// Trigger: code/warrior_ai_rules.h goalPlanMoveKeepsWithdraw, code/warrior_brain.cpp (goal plan write), code/tacordr.cpp (withdrawing cleared by any order but withdraw).
#include "doctest.h"

#include "warrior_ai_rules.h"

using mc2::warrior_ai::goalPlanMoveKeepsWithdraw;

namespace {
// One vehicle, brain turns every 2.25 s as in mc1_0303. Each turn the script withdraws; the goal plan then offers its stored move
// goal. An order that is written executes and ends withdrawing (tacordr.cpp), except a withdraw order; `other` is any other order
// written the same turn (script move or attack, player order, alarm order).
struct Vehicle {
	bool withdrawing = false;
	bool curIsWithdraw = false;
	float seconds = 0.0f;
	void withdraw() { withdrawing = true; curIsWithdraw = true; }
	void plan(bool planIsMove) {
		if (goalPlanMoveKeepsWithdraw(curIsWithdraw, planIsMove)) return;   // not written
		withdrawing = false;
		curIsWithdraw = false;
	}
	void other() { withdrawing = false; curIsWithdraw = false; }
	bool tick(float dt) { seconds = withdrawing ? seconds + dt : 0.0f; return withdrawing && seconds >= 3.0f; }
};
float leaves(bool otherOrderEachTurn) {
	Vehicle v;
	for (int step = 0; step < 30 * 20; ++step) {
		if (step % 68 == 0) {   // a brain turn: the script's withdraw, then the plan's stale move, then (maybe) a real order
			v.withdraw();
			v.plan(true);
			if (otherOrderEachTurn) v.other();
		}
		if (v.tick(1.0f / 30.0f)) return step / 30.0f;
	}
	return -1.0f;
}
}

TEST_CASE("withdraw rule: withdraw on every brain turn, the plan's stale move not written, leaves after 3 s") {
	const float t = leaves(false);
	CHECK(t > 0.0f);
	CHECK(t < 4.0f);
}

TEST_CASE("withdraw rule: genuine same-tick replacements cancel withdrawal") {
	CHECK(leaves(true) < 0.0f);   // script move/attack, player order, alarm order after the withdraw: the vehicle stays
	Vehicle v;
	v.withdraw();
	v.plan(false);   // the plan offering an attack or capture is a real order: written, cancels
	CHECK_FALSE(v.withdrawing);
}

TEST_CASE("withdraw rule: rows of the goal plan rule") {
	CHECK(goalPlanMoveKeepsWithdraw(true, true));
	CHECK_FALSE(goalPlanMoveKeepsWithdraw(true, false));    // withdrawing, plan wants an attack: written
	CHECK_FALSE(goalPlanMoveKeepsWithdraw(false, true));    // not withdrawing: the plan writes its move as before
	CHECK_FALSE(goalPlanMoveKeepsWithdraw(false, false));
}

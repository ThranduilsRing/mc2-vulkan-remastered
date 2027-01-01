// Pure rules from the AI goal dispatch and TechBrain code (warrior_state.cpp, techbrain_layer.cpp), header-only so
// tests/unit/test_warrior_ai_rules.cpp covers them without the sim.
#pragma once

#include <cstdint>

namespace mc2::warrior_ai {

// calcTacOrder turret assessment: the action the order dispatches on once a turret threat was picked.
enum class TurretPick { Turret, BlockedControl, Control };
template <class Action>
constexpr Action turretAssessedAction(Action current, TurretPick pick, bool canCapture, Action attack, Action capture) {
	switch (pick) {
		case TurretPick::Turret:         return attack;
		case TurretPick::BlockedControl: return attack;   // clear the defenders first
		case TurretPick::Control:        return canCapture ? capture : attack;
	}
	return current;
}

// calcTacOrder capture goal: with a defender blocking the capture the defender is attacked (stock sent a capture order at it).
enum class CaptureStep { Capture, AttackDefender };
constexpr CaptureStep captureStep(bool blocked) { return blocked ? CaptureStep::AttackDefender : CaptureStep::Capture; }

// calcTacOrder: an attack or capture goal whose object is gone (freed while the goal was stored) cannot be planned; the caller drops the goal.
template <class Action>
constexpr bool goalRunnable(Action action, bool hasTarget, Action attack, Action capture) {
	return hasTarget || (action != attack && action != capture);
}

// TechBrain layer: whether it keeps thinking for this unit. Under the authored pursuit order, or while it withdraws under its
// own retreat order (or that order ended at the post), so morale keeps updating and the unit can rally. Any other order wins.
constexpr bool techBrainEngaged(bool authoredPursuit, bool withdrawing, bool ownMoveOrder, bool noOrder) {
	return authoredPursuit || (withdrawing && (ownMoveOrder || noOrder));
}

// TechBrain layer: the retreat mark is dropped once another order replaced the layer's retreat order and morale has recovered.
constexpr bool dropsWithdrawMark(bool withdrawing, bool engaged, bool moraleBroken) { return withdrawing && !engaged && !moraleBroken; }

// Goal plan (runBrain): a unit on its withdraw order is not sent back by the plan's repeat of its stored move goal. That write is
// no order of anyone: it replaces the withdraw every brain turn, and executing it ends the vehicle's withdrawing, so the 3 s
// counter never ran out (mc1_0303: convoys parked at their exit for ever). Every real order (script, player, alarm) is written
// through its own path and still cancels the withdrawal, on the same tick or later.
constexpr bool goalPlanMoveKeepsWithdraw(bool curIsWithdraw, bool planIsMove) { return curIsWithdraw && planIsMove; }

// TechBrain layer: contacts count for a unit that is not on the authored pursuit order only while it withdraws, and the morale step
// runs for a withdrawing unit even with no enemy in sight (that is how it steadies); an idle unit with nothing in sight sleeps.
constexpr bool techBrainCountsContacts(bool authoredPursuit, bool withdrawing) { return authoredPursuit || withdrawing; }
constexpr bool techBrainMoraleStepRuns(int candidates, bool withdrawing) { return candidates > 0 || withdrawing; }

// The layer withdraws the unit: its retreat mark is set, morale is still broken (once it recovered the plan resumes its order) and the
// order is the layer's own move or none (at the post).
constexpr bool layerWithdrawsUnit(bool marked, bool moraleBroken, bool ownMoveOrder, bool noOrder) {
	return marked && moraleBroken && techBrainEngaged(false, true, ownMoveOrder, noOrder);
}

// Goal plan (runBrain): with the TechBrain option the plan's repeat of the order the unit already follows is not written again. A
// written order is a new order and keeps techBrainThink from acting that step; stock AI keeps writing it (its steps stay as they are).
// While the layer withdraws the unit (its retreat order, or at the post) the plan writes nothing, so the retreat order is not replaced.
constexpr bool goalPlanWritesOrder(bool techBrain, bool sameCode, bool sameTarget, bool sameWayPoint, bool layerWithdraws) {
	return !(techBrain && (layerWithdraws || (sameCode && sameTarget && sameWayPoint)));
}

}  // namespace mc2::warrior_ai

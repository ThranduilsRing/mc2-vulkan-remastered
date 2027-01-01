// Trigger: code/warrior_ai_rules.h (AI goal dispatch, TechBrain engagement and rally), code/objective.cpp (goal conditions).
#include "doctest.h"

#include "techbrain_layer.h"
#include "warrior_ai_rules.h"

#include <fstream>
#include <sstream>

using namespace mc2::warrior_ai;

TEST_CASE("#171 goal planning: a blocked control building picked by turret assessment is attacked") {
	enum Action { None, Move, Attack, Capture };
	CHECK(turretAssessedAction(Move, TurretPick::BlockedControl, true, Attack, Capture) == Attack);
	CHECK(turretAssessedAction(Move, TurretPick::Turret, true, Attack, Capture) == Attack);
	CHECK(turretAssessedAction(Move, TurretPick::Control, true, Attack, Capture) == Capture);
	CHECK(turretAssessedAction(Move, TurretPick::Control, false, Attack, Capture) == Attack);
}

TEST_CASE("a goal without its object is dropped: attack and capture need a target, move does not") {
	enum Goal { Move, Attack, Capture };
	CHECK_FALSE(goalRunnable(Attack, false, Attack, Capture));
	CHECK_FALSE(goalRunnable(Capture, false, Attack, Capture));
	CHECK(goalRunnable(Move, false, Attack, Capture));
	CHECK(goalRunnable(Attack, true, Attack, Capture));
	CHECK(goalRunnable(Capture, true, Attack, Capture));
}

TEST_CASE("#172 capture goal: a blocked capture attacks the defender") {
	CHECK(captureStep(true) == CaptureStep::AttackDefender);
	CHECK(captureStep(false) == CaptureStep::Capture);
}

TEST_CASE("#156 TechBrain: the layer keeps thinking during its own withdrawal so the unit can rally") {
	CHECK(techBrainEngaged(true, false, false, false));
	CHECK(techBrainEngaged(false, true, true, false));    // under its own retreat order
	CHECK(techBrainEngaged(false, true, false, true));    // the retreat order ended at the post
	CHECK_FALSE(techBrainEngaged(false, true, false, false));   // a new external order takes precedence
	CHECK_FALSE(techBrainEngaged(false, false, true, false));   // not withdrawing: a move order is not the layer's
	CHECK_FALSE(techBrainEngaged(false, false, false, true));
}

TEST_CASE("#156 TechBrain: a real retreat, then a rally with no enemy in sight") {
	using namespace mc2::techbrain;
	// A withdrawing unit (not on the authored pursuit order) still counts contacts and runs the morale step with none.
	CHECK(techBrainCountsContacts(false, true));
	CHECK(techBrainMoraleStepRuns(0, true));
	CHECK_FALSE(techBrainMoraleStepRuns(0, false));
	std::ifstream in(std::string(MC2_REPO_ROOT) + "/code/techbrain_layer.cpp", std::ios::binary);   // the layer asks these two, with these inputs
	std::ostringstream text;
	text << in.rdbuf();
	CHECK(text.str().find("techBrainCountsContacts(authoredPursuit, withdrawing)") != std::string::npos);
	CHECK(text.str().find("techBrainMoraleStepRuns(n, withdrawing)") != std::string::npos);

	Morale m;
	MoraleInputs fight;   // outnumbered and badly hurt, as the layer feeds it
	fight.dt = 1.0f; fight.effectiveness = 0.1f; fight.enemiesNear = 3; fight.alliesNear = 1; fight.alliesLost = 1;
	for (int i = 0; i < 6 && m.state != MoraleState::Retreating && m.state != MoraleState::Routed; ++i) updateMorale(m, fight, 1.0f);
	REQUIRE((m.state == MoraleState::Retreating || m.state == MoraleState::Routed));
	// At the post, nobody in sight (enemiesNear 0), the unit is whole: the same step steadies it.
	MoraleInputs quiet;
	quiet.dt = 5.0f; quiet.effectiveness = 1.0f;
	int steps = 0;
	while (m.state != MoraleState::Steady && steps++ < 40) updateMorale(m, quiet, 1.0f);
	CHECK(m.state == MoraleState::Steady);
}

TEST_CASE("#759 TechBrain: the goal plan writes no repeat of the followed order, nor anything while the layer withdraws the unit") {
	CHECK_FALSE(goalPlanWritesOrder(true, true, true, true, false));   // the same attack on the same target: left alone
	CHECK(goalPlanWritesOrder(true, true, false, true, false));        // a new target
	CHECK(goalPlanWritesOrder(true, false, true, true, false));        // another kind of order
	CHECK_FALSE(goalPlanWritesOrder(true, false, false, false, true)); // at the post (no order) its move to the post is not written
	CHECK(goalPlanWritesOrder(false, true, true, true, true));         // stock AI writes it every step, as before
	CHECK(layerWithdrawsUnit(true, true, false, true));                // broken at the post: the plan stays quiet
	CHECK_FALSE(layerWithdrawsUnit(true, false, false, true));         // rallied with no enemy in sight: the plan writes its order again
	CHECK_FALSE(layerWithdrawsUnit(true, true, false, false));         // another order replaced the retreat
	CHECK(dropsWithdrawMark(true, false, false));                      // rallied, then another order replaced the retreat: mark dropped
	CHECK_FALSE(dropsWithdrawMark(true, true, false));                 // still withdrawing under its own order: kept
	CHECK_FALSE(dropsWithdrawMark(true, false, true));                 // still broken: kept
}

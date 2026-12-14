// tests/unit/test_objective_script_bridge.cpp
//
// The header-only rules of code/objective_script_bridge.h: which flag id marks a script-held objective, and which ABL status values
// are objective results. The CObjective walk itself (isScriptHeld / applyScriptStatus) needs the game's objective TU and is proven
// by the S2 mission run.

#include "doctest.h"

#include "objective_script_bridge.h"

TEST_CASE("script hold flag id matches ignoring ASCII case")
{
	CHECK(objective_script_bridge::isScriptHoldFlag("mc1_script_hold"));
	CHECK(objective_script_bridge::isScriptHoldFlag("MC1_Script_HOLD"));
	CHECK_FALSE(objective_script_bridge::isScriptHoldFlag("mc1_script_hol"));
	CHECK_FALSE(objective_script_bridge::isScriptHoldFlag("flag0"));
	CHECK_FALSE(objective_script_bridge::isScriptHoldFlag(""));
}

TEST_CASE("ABL objective status maps 0 1 2 and rejects the rest")
{
	CHECK(objective_script_bridge::ablStatusToObjective(0) == 0);
	CHECK(objective_script_bridge::ablStatusToObjective(1) == 1);
	CHECK(objective_script_bridge::ablStatusToObjective(2) == 2);
	CHECK_FALSE(objective_script_bridge::ablStatusToObjective(3).has_value());
	CHECK_FALSE(objective_script_bridge::ablStatusToObjective(~0ul).has_value());
}

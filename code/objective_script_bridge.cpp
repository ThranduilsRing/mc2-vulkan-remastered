// objective_script_bridge.cpp -- see objective_script_bridge.h.
#include "objective_script_bridge.h"

#include "objective.h"

namespace objective_script_bridge {

bool isScriptHeld(const CObjective& objective)
{
	for (CObjectiveCondition* const condition : objective.m_conditionList) {
		if (condition->Species() != BOOLEAN_FLAG_IS_SET) {
			continue;
		}
		const auto* const flag = static_cast<const CBooleanFlagIsSet*>(condition);
		if (isScriptHoldFlag(flag->FlagID())) {
			return true;
		}
	}
	return false;
}

bool applyScriptStatus(CObjectives& objectives, long objectiveNum, unsigned long ablStatus)
{
	const auto status = ablStatusToObjective(ablStatus);
	if (!status || objectiveNum < 0) {
		return false;
	}
	long index = 0;
	for (CObjective* const objective : objectives) {
		if (index++ != objectiveNum) {
			continue;
		}
		if (!isScriptHeld(*objective)) {
			return false;
		}
		objective->Status(static_cast<objective_status_type>(*status));
		return true;
	}
	return false;
}

}  // namespace objective_script_bridge

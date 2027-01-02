// Mission: the objective timers, status, success and failure checks, objective type and position.
#include "Gates/match_settings.h"
#include "steady_ticks.h"
#include "tacticaloverview.h"
#include "game_rules.h"
#include "footprints.h"
#include "vk_scene_renderer.h"
#include <atomic>
#include "effect_resources.h"
#include "render_submissions.h"
#include "objective_script_bridge.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GuiRuntime/GuiRuntime.h"
#ifdef MC2_IMGUI
#include "../GuiRuntime/EditorInspector.h"
#endif
#include "script_reveal.h"
//******************************************************************************************
//	mission_objectives.cpp - objective functions of the mission class (split out of mission.cpp)
//		Missions are what scenarios were in MechCommander 1.
//
//	MechCommander 2
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "mission_internal.h"
#include "tacmap.h"
#include "mission_init_frame.h"
#include "render_view.h"
#include "render_resource_owners.h"
#include "mc2fmt.h"
#include "content_error.h"
#include "group_goals_core.h"
#include "command_replay.h"
#include "net/runtime.h"
#include "unit_owner.h"
#include "unit_owner_local.h"
#include "gate_in_the_way.h"
#include "net/user_paths.h"
#include "sim_tick_clock.h"
#include "sim_speed.h"
#include <algorithm>
#include <cstdio>
#include <vector>
#include <chrono>

#include "../GameOS/gameos/gos_dev_shell.h"
#include "../GameOS/gameos/gos_render.h"
#include <algorithm>
#include <limits>
#include <imgui.h>
#include "../GameOS/gameos/hitch_stats.h"
#include "../GameOS/gameos/utils/colour_grade.h"
#include "mission_load_guard.h"
#include "../GameOS/include/mc2_mission_scope.h"
#include <cstring>
#include <string>


//----------------------------------------------------------------------------------

void Mission::startObjectiveTimers (void) {

	for (long i=0;i<static_cast<long>(numObjectives);i++)
	{
		if (objectives[i].timeLeft > 0.0)
		{
			setObjectiveTimer(i,objectives[i].timeLeft);
		}
	}
}

//----------------------------------------------------------------------------------
long Mission::setObjectiveTimer (long objectiveNum, float timeLeft)
{
	gosASSERT((objectiveNum >= 0) && objectiveNum < static_cast<long>(numObjectives));
		
	long timerNumber = OBJECTIVE_1_TIMER + objectiveNum;
	
	//------------
	// Add Timer.
	TimerPtr timer = timerManager->getTimer(timerNumber);
	gosASSERT(timer != nullptr);
	timer->setTimer(timeLeft);

	return(NO_ERR);
}	

//----------------------------------------------------------------------------------
float Mission::checkObjectiveTimer (long objectiveNum)
{
	gosASSERT((objectiveNum >= 0) && objectiveNum < static_cast<long>(numObjectives));

	long timerNumber = OBJECTIVE_1_TIMER + objectiveNum;
	unsigned long timeLeft = 0;

	TimerPtr timer = timerManager->getTimer(timerNumber);
	gosASSERT(timer != nullptr);

	timeLeft = timer->getCurrentTime();
	
	return(timeLeft);
}	

//----------------------------------------------------------------------------------
long Mission::setObjectiveStatus (long objectiveNum, ObjectiveStatus status)
{
	// A script-held objective (MC1 port) takes its result from the script; every other objective keeps the legacy path below.
	if (Team::home && objective_script_bridge::applyScriptStatus(Team::home->objectives, objectiveNum, status))
		return(NO_ERR);

	gosASSERT((objectiveNum >= 0) && objectiveNum < static_cast<long>(numObjectives));
	
	if (objectives)
		objectives[objectiveNum].status = status;
	
	return(NO_ERR);
}	

//----------------------------------------------------------------------------------
bool Mission::checkObjectiveSuccess (void)
{
	//NOW uses NEW(tm) objectives.
	long count = 0;
	bool result = false;
	if (Team::home->objectives.Count())
	{
		for ( CObjective* pObjective : Team::home->objectives )
		{
			//Must iterate through ALL objectives and check.
			result |= pObjective->StatusChangedSuccess();
			count++;
		}
	}
	
	return result;
}

//----------------------------------------------------------------------------------
bool Mission::checkObjectiveFailed (void)
{
	//NOW uses NEW(tm) objectives.
	long count = 0;
	bool result = false;
	if (Team::home->objectives.Count())
	{
		for ( CObjective* pObjective : Team::home->objectives )
		{
			//Must iterate through ALL objectives and check.
			result |= pObjective->StatusChangedFailed();
			count++;
		}
	}
	
	return result;
}

//----------------------------------------------------------------------------------
ObjectiveStatus Mission::checkObjectiveStatus (long objectiveNum)
{
	//NOW uses NEW(tm) objectives.
	long count = 0;
	if (Team::home->objectives.Count())
	{
		for ( CObjective* pObjective : Team::home->objectives )
		{
			if (count == objectiveNum)
			{
				return pObjective->Status(Team::home->objectives);
			}
			count++;
		}
	}
	
	return OS_UNDETERMINED;
}	

//----------------------------------------------------------------------------------
static CObjective* homeObjective(long index)
{
	if (Team::home && index >= 0)
		for (auto* goal : Team::home->objectives)
			if (index-- == 0) return goal;
	return nullptr;
}

long Mission::setObjectiveType (long objectiveNum, ObjectiveType type)
{
	if (auto* goal = homeObjective(objectiveNum); goal && type <= SecondaryGoal) {
		Team::home->numPrimaryObjectives += (type == PrimaryGoal) - (goal->Priority() == 1);
		goal->Priority(static_cast<int>(type) + 1);
		int primary = 0, secondary = 0;
		for (auto* item : Team::home->objectives) {
			const int ordinal = item->Priority() == 1 ? ++primary : ++secondary;
			if (item->DisplayMarker() == NUMERIC)
				item->showScriptMarker(item->MarkerX(), item->MarkerY(), ordinal);
		}
	}
	return(NO_ERR);
}	

//----------------------------------------------------------------------------------
ObjectiveType Mission::checkObjectiveType (long objectiveNum)
{
	auto* goal = homeObjective(objectiveNum);
	return goal && goal->Priority() != 1 ? SecondaryGoal : PrimaryGoal;
}	

//----------------------------------------------------------------------------------
void Mission::setObjectivePos (long objectiveNum, float realX, float realY, float /*realZ*/)
{
	if (objective_script_bridge::missionIsScriptHeld() && PlayerFrontEnd::activeModId() == "mc1_campaign") {
		long i = 0;
		int primary = 0, secondary = 0;
		for (auto* goal : Team::home->objectives) {
			const int ordinal = goal->Priority() == 1 ? ++primary : ++secondary;
			if (i++ == objectiveNum) {
				goal->showScriptMarker(realX, realY, ordinal);
				break;
			}
		}
		return;
	}
	if (auto* goal = homeObjective(objectiveNum)) {
		goal->MarkerX(realX);
		goal->MarkerY(realY);
	}
}

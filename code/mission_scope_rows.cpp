// The game state that belongs to one mission, signed in for the end-of-mission check (GameOS/include/mc2_mission_scope.h).
#include "mission_internal.h"
#include "job_system.h"
#include "../GameOS/include/mc2_mission_scope.h"

namespace {

using mc2::mission_scope::Level;
using mc2::mission_scope::Row;

std::size_t liveTeams()        { return Team::numTeams > 0 ? static_cast<std::size_t>(Team::numTeams) : 0; }
std::size_t liveCommanders()   { return Commander::numCommanders > 0 ? static_cast<std::size_t>(Commander::numCommanders) : 0; }
std::size_t livePilots()       { return MechWarrior::numWarriors > 0 ? static_cast<std::size_t>(MechWarrior::numWarriors) : 0; }
std::size_t liveObjectManager(){ return ObjectManager != nullptr ? 1 : 0; }
std::size_t livePathManager()  { return PathManager != nullptr ? 1 : 0; }
std::size_t liveLand()         { return land != nullptr ? 1 : 0; }
std::size_t liveTriggerAreas() { return Mover::triggerAreaMgr != nullptr ? 1 : 0; }
std::size_t liveGoalMap()      { return MoverGroup::goalMap != nullptr ? 1 : 0; }
std::size_t liveJobWorkers()   { const int n = mc2::jobs::workerCount(); return n > 0 ? static_cast<std::size_t>(n) : 0; }

} // namespace

// script_modules is not a row: ABLi_close releases the registries without zeroing NumModules, so it is not zero on a clean end.
void registerMissionScopeRows()
{
	const Row rows[] = {
		{"teams", Level::Battle, liveTeams, nullptr},
		{"commanders", Level::Battle, liveCommanders, nullptr},
		{"pilots", Level::Battle, livePilots, nullptr},
		{"object_manager", Level::Battle, liveObjectManager, nullptr},
		{"path_manager", Level::Battle, livePathManager, nullptr},
		{"land", Level::Battle, liveLand, nullptr},
		{"trigger_areas", Level::Battle, liveTriggerAreas, nullptr},
		{"goal_map", Level::Battle, liveGoalMap, nullptr},
		{"job_workers", Level::Battle, liveJobWorkers, nullptr},
	};
	for (const Row& r : rows)
		mc2::mission_scope::signIn(r);
}

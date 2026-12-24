// Trigger: code/objective.cpp (dead-or-fled and capture-or-destroy goal conditions). The game's own Status() bodies and the
// mover's own mark helpers are sliced from the source by tests/unit/CMakeLists.txt and run here against a fake mover list.
#include "doctest.h"

#include <cassert>
#include <vector>

namespace objective_fake {

enum { WARRIOR_STATUS_NORMAL, WARRIOR_STATUS_DEAD, WARRIOR_STATUS_EJECTED, WARRIOR_STATUS_WITHDRAWN };
enum objective_status_type { OS_UNDETERMINED, OS_SUCCESSFUL, OS_FAILED };
enum { MOVETYPE_GROUND, MOVETYPE_AIR };

struct Pilot { long status = WARRIOR_STATUS_NORMAL; long getStatus() const { return status; } };
using MechWarriorPtr = Pilot*;
struct DisplayHold { bool modelSeen = false; void restoreIdentified(bool seen, float) { modelSeen = seen; } };
struct Team { static inline Team* home = nullptr; };
using TeamPtr = Team*;
struct Commander { long id = 0; long getId() const { return id; } static inline Commander* home = nullptr; };
struct Vec { float x = 0.0f, y = 0.0f, z = 0.0f; };

struct Mover {
	long team = 0, commander = 0, watchID = 0;
	bool disabled = false, destroyed = false, salvaged = false, enemy = false, mech = true, onGUI = true;
	Vec pos;
	Pilot pilot;
	DisplayHold displayContactHold;
	long getTeamId() const { return team; }
	long getCommanderId() const { return commander; }
	bool isDisabled() const { return disabled; }
	bool isDestroyed() const { return destroyed; }
	bool isMech() const { return mech; }
	bool isOnGUI() const { return onGUI; }
	long getMoveType() const { return MOVETYPE_GROUND; }
	bool isEnemy(TeamPtr) const { return enemy; }    // Team::relations of this mover's team to the player's
	Vec getPosition() const { return pos; }
	Pilot* getPilot() { return &pilot; }
#include "objective_mover_marks.inc"
};
using MoverPtr = Mover*;

struct Manager {
	std::vector<Mover> movers;
	long getNumMovers() const { return static_cast<long>(movers.size()); }
	MoverPtr getMover(long i) { return &movers[static_cast<size_t>(i)]; }
	MoverPtr getByWatchID(long wid) {                // null once freeMover has cleared the watch entry
		for (Mover& m : movers) if (wid && m.watchID == wid) return &m;
		return nullptr;
	}
};
Manager* ObjectManager = nullptr;
void* MPlayer = nullptr;
float MaxExtractUnitDistance = 1280.0f;

struct FitIniFile {
	long written = -1;
	long writeIdLong(const char*, long v) { written = v; return 0; }
};
int stopCalls = 0;
#define STOP(args) (++stopCalls)

#include "objective_mover_state.inc"
#include "objective_mover_target.inc"

struct Condition {
	long alignment = 0;
	int m_num = 1;
	long m_pUnitWID = 0;
	float m_targetCenterX = 0.0f, m_targetCenterY = 0.0f, m_targetRadius = 100.0f;
	long Alignment() const { return alignment; }
};
struct CDeadOrFledAllEnemyUnits : Condition { objective_status_type Status(); };
struct CDeadOrFledNumberOfEnemyUnits : Condition { objective_status_type Status(); };
struct CCaptureOrDestroyNumberOfEnemyUnits : Condition { objective_status_type Status(); };
struct CDestroyNumberOfEnemyUnits : Condition { objective_status_type Status(); };
struct CCaptureOrDestroySpecificEnemyUnit : Condition { objective_status_type Status(); };
struct CDeadOrFledSpecificEnemyUnit : Condition { objective_status_type Status(); };
struct CGuardSpecificUnit : Condition { objective_status_type Status(); };
struct CMoveAllSurvivingMechsToArea : Condition { objective_status_type Status(); };
struct CSpecificUnitObjectiveCondition : Condition { bool Save(FitIniFile* file); };
#include "objective_deadorfled.inc"
#include "objective_capnum.inc"
#include "objective_destroynum.inc"
#include "objective_capspecific.inc"
#include "objective_fledspecific.inc"
#include "objective_guardspecific.inc"
#include "objective_extract.inc"
#include "objective_unitsave.inc"
#undef STOP

Mover unit(long team) { Mover m; m.team = team; return m; }

}  // namespace objective_fake

TEST_CASE("goals: dead-or-fled counts enemies only, not your own losses") {
	using namespace objective_fake;
	Manager mgr;
	ObjectManager = &mgr;
	Mover own = unit(0), foe = unit(1);
	own.destroyed = true;                        // your own loss
	mgr.movers = {own, foe};
	CDeadOrFledNumberOfEnemyUnits some;
	some.m_num = 1;
	CHECK(some.Status() == OS_UNDETERMINED);     // a dead friend is not "1 enemy dead or fled"
	CDeadOrFledAllEnemyUnits all;
	CHECK(all.Status() == OS_UNDETERMINED);      // the enemy still stands
	mgr.movers[1].pilot.status = WARRIOR_STATUS_WITHDRAWN;
	CHECK(some.Status() == OS_SUCCESSFUL);
	CHECK(all.Status() == OS_SUCCESSFUL);
}

TEST_CASE("goals: capture-or-destroy counts a captured enemy, also after a load") {
	using namespace objective_fake;
	Manager mgr;
	ObjectManager = &mgr;
	Mover captured = unit(1);
	captured.team = 0;                           // it changed sides (GameObjectManager::tradeMover sets the mark)
	captured.salvaged = true;
	Mover mine = unit(0);                        // a unit that always was yours
	mgr.movers = {mine};
	CCaptureOrDestroyNumberOfEnemyUnits goal;
	goal.m_num = 1;
	CHECK(goal.Status() == OS_UNDETERMINED);     // your own unit counts 0
	mgr.movers.push_back(captured);
	CHECK(goal.Status() == OS_SUCCESSFUL);       // the captured enemy counts 1
	Mover loaded = unit(0);                      // save and load: the mark travels in the MRKS bits
	loaded.restoreMarkBits(captured.saveMarkBits(), 0.0f);
	mgr.movers = {mine, loaded};
	CHECK(goal.Status() == OS_SUCCESSFUL);
}

TEST_CASE("goals: destroy-a-number still counts an enemy that was salvaged") {
	using namespace objective_fake;
	Manager mgr;
	ObjectManager = &mgr;
	Mover killed = unit(1), salvaged = unit(1);
	killed.destroyed = true;
	salvaged.team = 0;                           // tradeMover: on your team now, with the mark
	salvaged.salvaged = true;
	mgr.movers = {unit(0), killed, salvaged};
	CDestroyNumberOfEnemyUnits goal;
	goal.m_num = 2;
	CHECK(goal.Status() == OS_SUCCESSFUL);       // one destroyed + one salvaged = 2
	mgr.movers[2].salvaged = false;              // a unit that always was yours does not count
	CHECK(goal.Status() == OS_UNDETERMINED);
}

TEST_CASE("goals: a unit removed by script leaves no null read behind") {
	using namespace objective_fake;
	Manager mgr;
	ObjectManager = &mgr;
	mgr.movers = {unit(1)};
	mgr.movers[0].watchID = 7;
	CCaptureOrDestroySpecificEnemyUnit capture;  capture.alignment = 0; capture.m_pUnitWID = 99;
	CDeadOrFledSpecificEnemyUnit fled;           fled.alignment = 0;    fled.m_pUnitWID = 99;
	CGuardSpecificUnit guard;                    guard.alignment = 1;   guard.m_pUnitWID = 99;
	CHECK(capture.Status() == OS_UNDETERMINED);
	CHECK(fled.Status() == OS_UNDETERMINED);
	CHECK(guard.Status() == OS_UNDETERMINED);
	capture.m_pUnitWID = fled.m_pUnitWID = guard.m_pUnitWID = 7;
	CHECK(capture.Status() == OS_UNDETERMINED);  // the unit is still there: the normal rules apply
	mgr.movers[0].destroyed = true;
	CHECK(capture.Status() == OS_SUCCESSFUL);
	CHECK(fled.Status() == OS_SUCCESSFUL);
	CHECK(guard.Status() == OS_FAILED);

	stopCalls = 0;
	FitIniFile file;
	CSpecificUnitObjectiveCondition saved;
	saved.m_pUnitWID = 99;                       // no watch entry: the save must not stop the game
	CHECK(saved.Save(&file));
	CHECK(stopCalls == 0);
	CHECK(file.written == 99);                   // the ID is still written, and Read accepts it
}

TEST_CASE("goals: only an enemy near the extraction area holds the end up") {
	using namespace objective_fake;
	Manager mgr;
	ObjectManager = &mgr;
	Commander home;
	home.id = 0;
	Commander::home = &home;
	Mover mine = unit(0);                        // in the circle
	Mover rebel = unit(2);                       // team 2 (neutral), 900 units away
	rebel.commander = 2;
	rebel.pos.x = 900.0f;
	mgr.movers = {mine, rebel};
	CMoveAllSurvivingMechsToArea goal;
	CHECK(goal.Status() == OS_SUCCESSFUL);
	mgr.movers[1].team = 1;                      // the same unit as an enemy
	mgr.movers[1].commander = 1;
	mgr.movers[1].enemy = true;
	CHECK(goal.Status() == OS_UNDETERMINED);
	mgr.movers[1].pos.x = 2000.0f;               // outside MaxExtractUnitDistance
	CHECK(goal.Status() == OS_SUCCESSFUL);
	Commander::home = nullptr;
}

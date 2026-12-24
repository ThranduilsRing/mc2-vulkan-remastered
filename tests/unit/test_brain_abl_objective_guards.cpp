// Trigger: code/objective.cpp (dead-or-fled and capture-or-destroy goal conditions). The game's own Status() bodies and the
// mover's own mark helpers are sliced from the source by tests/unit/CMakeLists.txt and run here against a fake mover list.
#include "doctest.h"

#include <cassert>
#include <vector>

namespace objective_fake {

enum { WARRIOR_STATUS_NORMAL, WARRIOR_STATUS_DEAD, WARRIOR_STATUS_EJECTED, WARRIOR_STATUS_WITHDRAWN };
enum objective_status_type { OS_UNDETERMINED, OS_SUCCESSFUL };

struct Pilot { long status = WARRIOR_STATUS_NORMAL; long getStatus() const { return status; } };
using MechWarriorPtr = Pilot*;
struct DisplayHold { bool modelSeen = false; void restoreIdentified(bool seen, float) { modelSeen = seen; } };

struct Mover {
	long team = 0;
	bool disabled = false, destroyed = false, salvaged = false;
	Pilot pilot;
	DisplayHold displayContactHold;
	long getTeamId() const { return team; }
	bool isDisabled() const { return disabled; }
	bool isDestroyed() const { return destroyed; }
	Pilot* getPilot() { return &pilot; }
#include "objective_mover_marks.inc"
};
using MoverPtr = Mover*;

struct Manager {
	std::vector<Mover> movers;
	long getNumMovers() const { return static_cast<long>(movers.size()); }
	MoverPtr getMover(long i) { return &movers[static_cast<size_t>(i)]; }
};
Manager* ObjectManager = nullptr;

#include "objective_mover_state.inc"
#include "objective_mover_target.inc"

struct Condition {
	long alignment = 0;
	int m_num = 1;
	long Alignment() const { return alignment; }
};
struct CDeadOrFledAllEnemyUnits : Condition { objective_status_type Status(); };
struct CDeadOrFledNumberOfEnemyUnits : Condition { objective_status_type Status(); };
struct CCaptureOrDestroyNumberOfEnemyUnits : Condition { objective_status_type Status(); };
struct CDeadOrFledSpecificEnemyUnit;   // the slice ends before its Status()

#include "objective_deadorfled.inc"
#include "objective_capnum.inc"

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
	mgr.movers[0].destroyed = false;             // "all enemies" does not wait for your own mechs to die
	CHECK(all.Status() == OS_SUCCESSFUL);
	mgr.movers.push_back(unit(-1));              // an unassigned placeholder is neither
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
	mgr.movers[1].destroyed = true;              // destroyed after the capture: still one enemy down
	CHECK(goal.Status() == OS_SUCCESSFUL);
}

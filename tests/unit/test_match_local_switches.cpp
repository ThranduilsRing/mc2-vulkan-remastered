// A match starts with the default switches on both PCs, whatever a key, a start option or a loaded save left behind.
// Linked into mc2_authored_order_seam: the switches are the game's own.
#include "doctest.h"
#include "../../code/mission_internal.h"
#include "../../code/turret.h"
#include "../../code/match_keys.h"

extern bool CalcValidAreaTable;
extern bool ZeroHPrime;
extern bool CullPathAreas;
extern long MaxMoveGoalChecks;
extern bool useRealLOS;

namespace {
void setAll(bool changed)
{
	useSensors = useCollisions = CalcValidAreaTable = !changed;
	ZeroHPrime = CullPathAreas = changed;
	MaxMoveGoalChecks = changed ? 5 : 60;
	NumDisableAtStart = changed ? 3 : 0;
	useRealLOS = !changed;
	for (int team = 0; team < MAX_TEAMS; ++team) {
		MechWarrior::brainsEnabled[team] = Turret::turretsEnabled[team] = !changed;
		Team::noPain[team] = changed;
	}
}

void checkAll(bool changed, bool localLos = true)
{
	CHECK(useSensors == !changed);
	CHECK(useCollisions == !changed);
	CHECK(CalcValidAreaTable == !changed);
	CHECK(ZeroHPrime == changed);
	CHECK(CullPathAreas == changed);
	CHECK(MaxMoveGoalChecks == (changed ? 5 : 60));
	CHECK(NumDisableAtStart == (changed ? 3 : 0));
	CHECK(useRealLOS == localLos);
	for (int team = 0; team < MAX_TEAMS; ++team) {
		CAPTURE(team);
		CHECK(MechWarrior::brainsEnabled[team] == !changed);
		CHECK(Turret::turretsEnabled[team] == !changed);
		CHECK(Team::noPain[team] == changed);
	}
}

struct Defaults {
	Defaults() { mc2::match::resetLocalSwitches(false); setAll(false); }
	~Defaults() { mc2::match::resetLocalSwitches(false); setAll(false); }
};
}  // namespace

TEST_CASE("match switches: a match starts with the defaults")
{
	Defaults guard;
	setAll(true);
	mc2::match::resetLocalSwitches(true);
	checkAll(false, false);
}

TEST_CASE("match switches: a solo mission keeps what the player set")
{
	Defaults guard;
	setAll(true);
	mc2::match::resetLocalSwitches(false);
	checkAll(true, false);
}

TEST_CASE("match switches: the first solo mission after two matches has the player's own values again")
{
	Defaults guard;
	setAll(true);
	mc2::match::resetLocalSwitches(true);
	mc2::match::resetLocalSwitches(true);
	checkAll(false, false);
	mc2::match::resetLocalSwitches(false);
	checkAll(true, false);
	setAll(false);                            // changed in solo play afterwards: not put back a second time
	mc2::match::resetLocalSwitches(false);
	checkAll(false);
}

TEST_CASE("match scripts start clean without consuming solo globals or scenario timers")
{
    TimerManager timers;
    auto* previous = timerManager;
    const float oldValue = globalMissionValues[0];
    timerManager = &timers;
    globalMissionValues[0] = 1;
    for (int id : {6, 7, 14, 15}) timers.getTimer(id)->setTimer(600);
    beginMatchScriptValues();
    CHECK(globalMissionValues[0] == 0);
    CHECK(timers.getTimer(7)->isExpired());
    CHECK(timers.getTimer(14)->getCurrentTime() == 0);
    CHECK(timers.getTimer(6)->getCurrentTime() == 600);
    CHECK(timers.getTimer(15)->getCurrentTime() == 600);
    globalMissionValues[0] = 2;
    timers.getTimer(7)->setTimer(12);
    restoreSoloScriptValues();
    CHECK(globalMissionValues[0] == 1);
    CHECK(timers.getTimer(7)->getCurrentTime() == 600);
    globalMissionValues[0] = oldValue;
    timerManager = previous;
}

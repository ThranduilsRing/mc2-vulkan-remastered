// Developer keys and local switches in a match (match_keys.h).
#include "mission_internal.h"
#include "turret.h"
#include "match_keys.h"
#include "net/runtime.h"
#include "mc2fmt.h"
#include "gameos_debug_keys.h"
#include <algorithm>
#include <optional>

extern bool CalcValidAreaTable;   // mover.cpp
extern bool ZeroHPrime;           // mclib/move.cpp
extern bool CullPathAreas;
extern long MaxMoveGoalChecks;    // code/mover.cpp
extern bool useRealLOS;           // code/team.cpp, prefs.cfg RealLOS

namespace mc2::match {
namespace {

using PerTeam = std::array<bool, MAX_TEAMS>;

constexpr PerTeam everyTeam(bool value) {
	PerTeam flags{};
	flags.fill(value);
	return flags;
}

struct LocalSwitches {
	bool sensors = true;
	bool collisions = true;
	bool zeroHPrime = false;
	bool cullPathAreas = false;
	bool validAreaTable = true;
	long maxMoveGoalChecks = 60;
	long numDisableAtStart = 0;   // -disable start option: the units named there are disabled at the start of the mission
	bool realLos = true;          // prefs.cfg RealLOS: off lets units see through hills
	PerTeam brains = everyTeam(true);
	PerTeam turrets = everyTeam(true);
	PerTeam noPain = everyTeam(false);
};

LocalSwitches readSwitches() {
	LocalSwitches now{useSensors, useCollisions, ZeroHPrime, CullPathAreas, CalcValidAreaTable, MaxMoveGoalChecks, NumDisableAtStart, useRealLOS};
	std::ranges::copy(MechWarrior::brainsEnabled, now.brains.begin());
	std::ranges::copy(Turret::turretsEnabled, now.turrets.begin());
	std::ranges::copy(Team::noPain, now.noPain.begin());
	return now;
}

void writeSwitches(const LocalSwitches& to) {
	useSensors = to.sensors;
	useCollisions = to.collisions;
	ZeroHPrime = to.zeroHPrime;
	CullPathAreas = to.cullPathAreas;
	CalcValidAreaTable = to.validAreaTable;
	MaxMoveGoalChecks = to.maxMoveGoalChecks;
	NumDisableAtStart = to.numDisableAtStart;
	useRealLOS = to.realLos;
	std::ranges::copy(to.brains, MechWarrior::brainsEnabled);
	std::ranges::copy(to.turrets, Turret::turretsEnabled);
	std::ranges::copy(to.noPain, Team::noPain);
}

std::optional<LocalSwitches> g_beforeMatch;   // the player's own values while matches are played

}  // namespace

bool mayUse(DevKey key) {
	static PressLog presses;
	const bool ok = allowed(key, mc2::net::active(), gosdebugkeys::devKeysOn());
	if (presses.first(key, gos_GetElapsedTime())) {
		mc2::fmt::print_out("[DEV_KEY v1] key={} result={} step={}\n", row(key).id, ok ? "used" : "refused", turn);
		fflush(stdout);
	}
	return ok;
}

void resetLocalSwitches(bool match) {
	if (match) {
		if (!g_beforeMatch) g_beforeMatch = readSwitches();
		writeSwitches({});
	} else if (g_beforeMatch) {
		writeSwitches(*g_beforeMatch);
		g_beforeMatch.reset();
	}
}

}  // namespace mc2::match

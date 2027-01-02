// MissionInterfaceManager: the unit AI arena (verb `ai_fight`). Needs MC2_TEST_SPAWN=1 on top of MC2_UI_COMMAND_FILE, single player only.
//
//   ai_fight <n 1..8> <x> <y> <distance> <seconds>  - n clones of the first player mech on team 1 and n on team 2, mirrored about
//       (x, y) along the x axis and <distance> apart, each side under its own commander (1 and 2), unit i ordered onto unit i of the
//       other side. The TechBrain layer (level 1) decides for them. Ends when a side has nothing awake left or <seconds> are over, with
//       ONE `[UNIT_AI_FIGHT v1]` line. One fight per process: a second start is refused.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>
#include "missiongui_internal.h"
#include "mech_internal.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"   // str<>()
#include "mc2fmt.h"
#include "net/runtime.h"
#include "techbrain_layer.h"
#include "brain_execution_policy.h"
#include "unit_ai_fight.h"

extern float scenarioTime;

namespace mc2::unit_ai_fight {
namespace {
struct Unit { std::uint64_t wid; int side; float startRating; };
struct Arena {
	bool started = false;   // a second start in one process is refused, whatever became of the first
	std::vector<Unit> units;
	Fight fight;
	float startAt = 0.0f, limit = 0.0f;
	std::uint32_t seed = 0;
	long outside = 0;   // hits between a clone and anything but an opposing clone
	std::string firstOutside;
	const void* missionAtStart = nullptr;   // a restart or a save load replaces the mission: the watch ids below then mean nothing
	std::uint32_t generation = 0;
	long unattributed = 0;   // hits on a clone whose attacker no longer resolves
	long homeHits = 0;   // any hit with a unit of the player's team on either end
} s_arena;

const Unit* find(std::uint64_t wid) {
	for (const Unit& u : s_arena.units) if (u.wid == wid) return &u;
	return nullptr;
}
GameObjectPtr alive(const Unit& u) {
	GameObjectPtr o = ObjectManager ? ObjectManager->getByWatchID(static_cast<long>(u.wid)) : nullptr;
	return (o && o->getExists() && o->getAwake() && !o->isDisabled()) ? o : nullptr;
}
}

namespace {
// True (and disarmed, with no result line) once the mission the fight began in is gone.
bool missionChanged() {
	if (s_arena.missionAtStart == mission && s_arena.generation == mc2::brainpolicy::generation()) return false;
	armed = false;
	return true;
}
}

void onHit(std::uint64_t attacker, std::uint64_t victim, float damage, long hitLocation) {
	if (!armed || missionChanged()) return;
	const Unit* a = find(attacker);
	const Unit* v = find(victim);
	if (ObjectManager && Team::home) {   // the COMBAT line's a_team / t_team 0 test, taken here because the trace file is not kept by the harness
		GameObjectPtr ao = ObjectManager->getByWatchID(static_cast<long>(attacker));
		GameObjectPtr vo = ObjectManager->getByWatchID(static_cast<long>(victim));
		if ((ao && ao->getTeamId() == Team::home->getId()) || (vo && vo->getTeamId() == Team::home->getId())) ++s_arena.homeHits;
	}
	if (!a && !v) return;
	if (!a || !v || a->side == v->side) {   // stock units or a friend inside the arena
		if (!a && !ObjectManager->getByWatchID(static_cast<long>(attacker))) { ++s_arena.unattributed; return; }   // the shooter is gone: no unit to blame
		++s_arena.outside;
		if (s_arena.firstOutside.empty()) {
			GameObjectPtr ao = ObjectManager->getByWatchID(static_cast<long>(attacker));
			GameObjectPtr vo = ObjectManager->getByWatchID(static_cast<long>(victim));
			s_arena.firstOutside = std::format("attackerIsClone={} victimIsClone={} attackerTeam={} victimTeam={} attackerClass={} at={:.1f}", a != nullptr, v != nullptr,
				ao ? static_cast<int>(ao->getTeamId()) : -1, vo ? static_cast<int>(vo->getTeamId()) : -1, ao ? static_cast<int>(ao->getObjectClass()) : -1, static_cast<double>(scenarioTime - s_arena.startAt));
		}
		return;
	}
	if (!(damage > 0.0f) || hitLocation == -1) return;   // handleWeaponHit ignores these too
	GameObjectPtr ao = ObjectManager->getByWatchID(static_cast<long>(attacker));
	GameObjectPtr vo = ObjectManager->getByWatchID(static_cast<long>(victim));
	if (!ao || !vo) return;
	const glm::vec3 pa = ao->getPosition(), pv = vo->getPosition();
	s_arena.fight.add({a->side, v->side, attacker, victim, damage, std::hypot(pa.x - pv.x, pa.y - pv.y), scenarioTime - s_arena.startAt});
}

void stepEnd() {
	if (!armed || missionChanged()) return;
	int alive_[2] = {0, 0};
	float left[2] = {0.0f, 0.0f}, start[2] = {0.0f, 0.0f};
	for (const Unit& u : s_arena.units) {
		start[u.side] += u.startRating;
		if (GameObjectPtr o = alive(u)) { ++alive_[u.side]; left[u.side] += std::max(0.0f, o->getStatusRating()); }
	}
	const float elapsed = scenarioTime - s_arena.startAt;
	if (alive_[0] > 0 && alive_[1] > 0 && elapsed < s_arena.limit) return;
	armed = false;
	const int n = static_cast<int>(s_arena.units.size() / 2);
	s_arena.fight.end(elapsed, start[0] > 0 ? left[0] / start[0] : 0.0f, start[1] > 0 ? left[1] / start[1] : 0.0f, alive_[0], alive_[1], n);
	mc2::fmt::print(stderr, "{}\n", s_arena.fight.line(s_arena.seed).c_str());
	mc2::fmt::print(stderr, "[UNIT_AI_FIGHT v1] audit homeHits={:d} outside={:d} unattributed={:d}\n", mc2::fmt::as_i32(static_cast<int>(s_arena.homeHits)), mc2::fmt::as_i32(static_cast<int>(s_arena.outside)), mc2::fmt::as_i32(static_cast<int>(s_arena.unattributed)));
	if (s_arena.outside > 0 || s_arena.fight.hits.empty())
		mc2::fmt::print(stderr, "[UNIT_AI_FIGHT v1] invalid outside={:d} hits={:d} first: {}\n", mc2::fmt::as_i32(static_cast<int>(s_arena.outside)), mc2::fmt::as_i32(static_cast<int>(s_arena.fight.hits.size())), s_arena.firstOutside.c_str());
	std::fflush(stderr);
}
}

bool MissionInterfaceManager::uiCmdUnitAi(UiCmdCtx& c)
{
	namespace ua = mc2::unit_ai_fight;
	if (c.line.compare(0, 9, "ai_fight ") != 0)
		return false;
	int n = 0; float x = 0, y = 0, dist = 0, seconds = 0;
	if (sscanf(c.line.c_str() + 9, "%d %f %f %f %f", &n, &x, &y, &dist, &seconds) != 5 || n < 1 || n > 8 ||
		!std::isfinite(x) || !std::isfinite(y) || !(dist > 0.0f) || !(seconds > 0.0f)) {
		c.note = "ai_fight <n 1..8> <x> <y> <distance> <seconds>";
		return true;
	}
	if (!mc2::gate::get<"MC2_TEST_SPAWN">() || mc2::net::active() || MPlayer != nullptr) {
		c.result = "blocked"; c.note = "needs MC2_TEST_SPAWN=1, single player";
		return true;
	}
	if (ua::s_arena.started || ua::armed) {
		c.result = "blocked"; c.note = "one fight per process";
		return true;
	}
	if (!Team::teams[1] || !Team::teams[2] || !Commander::commanders[1] || !Commander::commanders[2] || !Team::home || !mission) {
		c.result = "blocked"; c.note = "mission has no team 1 and 2 with commanders 1 and 2";
		return true;
	}
	const long homeCmdr = Commander::home ? Commander::home->getId() : 0;
	Mover* tmpl = nullptr;
	for (long i = 0; i < Team::home->getRosterSize(); i++) {
		Mover* m = static_cast<Mover*>(Team::home->getMover(i));
		if (m && commanderIdIs(m->getCommander(), homeCmdr) && m->getObjectClass() == BATTLEMECH) { tmpl = m; break; }
	}
	if (!tmpl) { c.result = "blocked"; c.note = "no player mech to clone"; return true; }

	// Stock units would join the fight and the layer picks the nearest enemy: the arena must be clear of every other mover and turret by
	// twice the distance, else the verb is refused (nothing started) and says how near the nearest one is, so a command file can list centres.
	float nearest = 1.0e30f; glm::vec3 nearestAt(0.0f);
	const auto consider = [&](GameObjectPtr o) {
		if (!o || !o->getExists()) return;
		const glm::vec3 p = o->getPosition();
		const float d = std::hypot(p.x - x, p.y - y);
		if (d < nearest) { nearest = d; nearestAt = p; }
	};
	for (long i = 0; i < ObjectManager->getNumMovers(); i++) consider(ObjectManager->getMover(i));
	for (long i = 0; i < ObjectManager->getNumTurrets(); i++) consider(ObjectManager->getTurret(i));
	if (nearest < 2.0f * dist) {
		c.result = "blocked";
		c.note = std::format("arena not clear: nearest other unit {:.0f} away at ({:.0f},{:.0f})", static_cast<double>(nearest), static_cast<double>(nearestAt.x), static_cast<double>(nearestAt.y));
		return true;
	}

	ua::s_arena = {};
	ua::s_arena.started = true;
	ua::s_arena.missionAtStart = mission;
	ua::s_arena.generation = mc2::brainpolicy::generation();
	const std::string seedText = mc2::gate::str<"MC2_RNG_SEED">();
	ua::s_arena.seed = seedText.empty() ? 0u : static_cast<std::uint32_t>(strtoul(seedText.c_str(), nullptr, 0));

	std::vector<MoverPtr> movers[2];
	for (int side = 0; side < 2; side++) {
		for (int i = 0; i < n; i++) {
			MoverInitData data; memset(&data, 0, sizeof(data));
			strcpy(data.pilotFileName, "pmp_flash");
			strcpy(data.brainFileName, "pbrain");
			data.controlDataType = 0;
			data.rosterIndex = 255;
			data.gestureID = 2;
			data.active = true; data.exists = true; data.capturable = false;
			data.objNumber = tmpl->getTypeHandle();
			data.variant = static_cast<DWORD>((static_cast<BattleMechPtr>(tmpl))->variantID);
			data.baseColor = prefs.baseColor;
			data.highlightColor1 = prefs.highlightColor;
			data.highlightColor2 = prefs.highlightColor;
			data.commanderID = static_cast<char>(side + 1);
			data.teamID = static_cast<char>(side + 1);
			glm::vec3 pos;
			pos.x = x + (side == 0 ? -0.5f : 0.5f) * dist;
			pos.y = y + (static_cast<float>(i) - 0.5f * static_cast<float>(n - 1)) * 60.0f;
			pos.z = land ? land->getTerrainElevation(pos) : 0.0f;
			data.position = pos; data.rotation = 0;
			data.controlType = CONTROL_AI;
			const long h = mission->addMover(&data);
			MoverPtr nm = (h > 0) ? static_cast<MoverPtr>(ObjectManager->get(h)) : nullptr;
			const float rating = nm ? nm->getStatusRating() : 0.0f;
			if (!nm || !nm->getPilot() || !(rating > 0.0f)) {
				c.result = "blocked"; c.note = "spawn failed or unit not healthy; arena abandoned";
				return true;
			}
			// The rotation sign is the engine's: turn towards the other side along x, and flip if the vector says otherwise.
			const float deg = side == 0 ? 90.0f : -90.0f;
			nm->setRotation(deg);
			if ((nm->getRotationVector().x > 0.0f) != (side == 0)) nm->setRotation(-deg);
			movers[side].push_back(nm);
			ua::s_arena.units.push_back({static_cast<std::uint64_t>(nm->getWatchID()), side, rating});
		}
	}
	// Level 1 layer for the units of both teams; it re-tunes the order below as the fight moves.
	mc2::techbrain::laneBrainCommand(true, false, true, 1, mc2::brainpolicy::generation());
	for (int side = 0; side < 2; side++) {
		for (int i = 0; i < n; i++) {
			TacticalOrder order;
			order.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_ATTACK_OBJECT, false);
			order.attackParams.type = ATTACK_TO_DESTROY;
			order.attackParams.method = ATTACKMETHOD_RANGED;
			order.attackParams.range = FIRERANGE_OPTIMAL;
			order.attackParams.pursue = true;
			order.moveParams.wayPath.mode[0] = TRAVEL_MODE_FAST;
			order.targetWID = static_cast<decltype(order.targetWID)>(movers[1 - side][i]->getWatchID());
			movers[side][i]->getPilot()->setGeneralTacOrder(order, mc2::order_desk::OrderWriter::GameRule);
		}
	}
	ua::s_arena.startAt = scenarioTime;
	ua::s_arena.limit = seconds;
	ua::armed = true;
	c.result = "ok";
	c.note = "fight armed";
	return true;
}

// MissionInterfaceManager: scenario verbs for play-condition proofs (destroy-building, kill-generator, select-object, walk-unit-offscreen).
// Declared in missiongui.h; shared names in missiongui_internal.h. Dev/test channel only: every verb needs MC2_TEST_SPAWN=1 on top of
// MC2_UI_COMMAND_FILE, is refused during a network session, and is refused (by mc2::replay::blocksFixtureMutation) while a command
// recording is active, so it can never reach a lockstep peer or a replay. The channel is polled once per render frame before the
// frame's sim tick, so each verb lands on a tick boundary exactly like the existing fixture verbs.
//
//   destroy-building <partId|name-substring|nearest>  - kill a building through the real damage path (handleWeaponHit)
//   kill-generator <partId|nearest>                   - same, restricted to power generators (lights-out requeue included)
//   select-object <partId|off>                        - select a mover as a click would; for any other object set the same
//                                                       selected+targeted flags the cursor sets, re-asserted every frame
//   walk-unit-offscreen <unit partId|name> <x,y>      - select the unit, order it to WALK to x,y, and when it arrives (or after a
//                                                       frame cap) order it back to where it started
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <charconv>
#include <cstdio>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "missiongui_internal.h"
#include "uicmd_verb_args.h"
#include "bldng.h"
#include "Gates/gate.h"
#include "mc2fmt.h"
#include "net/runtime.h"
#include "terrain_dirty_queue.h"

void damageObject (GameObjectPtr victim, float damage);   // missiongui_debugkeys.cpp: the debug-key damage shot
extern std::atomic<uint32_t> g_mc2FrameCounter;

namespace {
mc2::guiinput::VerbsState s_verbs;
std::vector<long>& s_pinned = s_verbs.pinned;   // select-object targets that are not movers (`select-object add <id>` keeps several); flags are re-asserted each frame (extract clears them)

using mc2::guiinput::WalkLeg;
WalkLeg& s_walk = s_verbs.walk;

constexpr uint32_t kWalkFrameCap = 6000;   // a leg that never arrives still turns around

// Per-frame state line for an object a verb just touched, so a proof can match each state change to the draw record the next
// frame consumed (drawRecord_ is what the render extract copied last frame) and to the terrain dirty counter.
struct Watch { long id; int framesLeft; std::string label; };
std::vector<Watch> s_watch;
constexpr int kWatchFrames = 24;

void watch(long id, std::string_view label) { s_watch.push_back({id, kWatchFrames, std::string(label)}); }

void printWatches() {
	if (s_watch.empty() || !ObjectManager) return;
	const bool log = mc2_diag::tagRequested("CMD_VERB");
	for (auto& w : s_watch) {
		if (log)
			if (GameObjectPtr o = ObjectManager->findByPartId(w.id)) {
				const auto* ba = dynamic_cast<BldgAppearance*>(o->getAppearance());
				mc2::fmt::print(stderr, "[CMD_VERB] f={:d} watch {} id={:d} status={:d} destroyed={:d} flagSelected={:d} drawBars={:d} rec.valid={:d} rec.selected={:d} staticNow={:d} markAll={:d}\n",
					mc2::fmt::as_u32(static_cast<unsigned long>(g_mc2FrameCounter.load(std::memory_order_relaxed))), mc2::fmt::safe(w.label.c_str()), mc2::fmt::as_i32(w.id),
					mc2::fmt::as_i32(o->getStatus()), mc2::fmt::as_i32(o->isDestroyed() ? 1 : 0), mc2::fmt::as_i32(o->getSelected() ? 1 : 0), mc2::fmt::as_i32(o->getDrawBars() ? 1 : 0),
					mc2::fmt::as_i32(ba && ba->drawRecord_.valid ? 1 : 0), mc2::fmt::as_i32(ba ? ba->drawRecord_.selected : -1),
					mc2::fmt::as_i32(ba && ba->IsStaticNow() ? 1 : 0), mc2::fmt::as_u32(mc2::terrainDirtyQueue().markAllCount()));
			}
		--w.framesLeft;
	}
	std::erase_if(s_watch, [](const Watch& w) { return w.framesLeft <= 0; });
}

std::string upper(std::string_view sv) {
	std::string s(sv);
	for (auto& ch : s) ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
	return s;
}

using uicmd_verb::parseId;

// Building lookup shared by destroy-building and kill-generator: "nearest" (to the camera), a partId, or a name substring.
std::expected<Building*, std::string_view> findBuilding(std::string_view arg, bool generatorOnly) {
	if (!ObjectManager) return std::unexpected("no object manager");
	const bool nearest = (arg == "nearest");
	const std::optional<long> id = nearest ? std::nullopt : parseId(arg);
	const std::string needle = upper(arg);
	const glm::vec3 cam = eye ? eye->getPosition() : glm::vec3(0.0f);
	std::vector<std::pair<float, Building*>> cands;
	for (long i = 0; i < ObjectManager->getNumBuildings(); ++i) {
		Building* b = ObjectManager->getBuilding(i);
		if (!b || !b->getExists() || b->isDestroyed() || !b->getAppearance()) continue;
		if (generatorOnly && !b->isPowerSource()) continue;
		if (id) {
			if (b->getPartId() == *id) return b;
			continue;
		}
		if (!nearest) {
			const char* nm = b->getName();
			if (upper(nm ? nm : "").find(needle) == std::string::npos) continue;
		}
		const glm::vec3 p = b->getPosition();
		cands.emplace_back((p.x - cam.x) * (p.x - cam.x) + (p.y - cam.y) * (p.y - cam.y), b);
	}
	using Found = std::expected<Building*, std::string_view>;
	if (cands.empty()) return Found(std::unexpected(id ? "no such live building" : "no matching live building"));
	const auto& [nearestD, nearestB] = *std::ranges::min_element(cands);
	(void)nearestD;
	return Found(nearestB);
}

void kill(Building* b, UiCmdCtx& c, bool generator) {
	const char* verb = generator ? "kill-generator" : "destroy-building";
	const long pid = b->getPartId();
	const bool power = b->isPowerSource();
	const glm::vec3 p = b->getPosition();
	const float level = static_cast<BuildingTypePtr>(b->getObjectType())->getDamageLevel();
	const unsigned markAllBefore = mc2::terrainDirtyQueue().markAllCount();
	const long handle = b->getAppearance()->terrainPresentationHandle;
	watch(pid, verb);
	damageObject(b, level * 2.0f + 1.0f);   // the sim's own death path: explosion, LOS/subareas, appearance status, dirty marks
	char buf[260];
	mc2::fmt::to_buf(buf, "{} id={:d} power={:d} pos=({:.1f},{:.1f}) destroyed={:d} terrainHandle={:d} markAll={:d}->{:d}", mc2::fmt::safe(verb), mc2::fmt::as_i32(pid),
		mc2::fmt::as_i32(power ? 1 : 0), p.x, p.y, mc2::fmt::as_i32(b->isDestroyed() ? 1 : 0), mc2::fmt::as_i32(handle),
		mc2::fmt::as_u32(markAllBefore), mc2::fmt::as_u32(mc2::terrainDirtyQueue().markAllCount()));
	c.result = b->isDestroyed() ? "ok" : "blocked";
	c.note = buf;
	if (mc2_diag::tagRequested("CMD_VERB"))
		mc2::fmt::print(stderr, "[CMD_VERB] f={:d} {}\n", mc2::fmt::as_u32(static_cast<unsigned long>(g_mc2FrameCounter.load(std::memory_order_relaxed))), buf);
}

bool testGate(UiCmdCtx& c) {
	if (!mc2::gate::get<"MC2_TEST_SPAWN">()) { c.result = "blocked"; c.note = "needs MC2_TEST_SPAWN=1"; return false; }
	if (mc2::net::active()) { c.result = "blocked"; c.note = "refused in a network session"; return false; }
	return true;
}

std::optional<Mover*> findMover(std::string_view arg) {
	if (!ObjectManager) return std::nullopt;
	if (const auto id = parseId(arg)) {
		Mover* m = dynamic_cast<Mover*>(ObjectManager->findByPartId(*id));
		return m ? std::optional<Mover*>(m) : std::nullopt;
	}
	const std::string needle = upper(arg);
	for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
		Mover* m = ObjectManager->getMover(i);
		if (m && m->getName() && upper(m->getName()).find(needle) != std::string::npos) return m;
	}
	return std::nullopt;
}
}   // namespace

bool MissionInterfaceManager::uiCmdVerbs(UiCmdCtx& c)
{
	const std::string& line = c.line;
	if (line.starts_with("destroy-building ") || line.starts_with("kill-generator ")) {
		const bool gen = line[0] == 'k';
		if (!testGate(c)) return true;
		const std::string arg = line.substr(line.find(' ') + 1);
		const auto b = findBuilding(arg, gen);
		if (!b) {
			c.result = "blocked";
			c.note = std::string(b.error()) + (gen ? " (power sources registered in this mission: " + std::to_string(ObjectManager ? ObjectManager->numPowerGenerators : 0) + ")" : "");
		}
		else kill(*b, c, gen);
		return true;
	}
	if (line.starts_with("select-object ")) {
		if (!testGate(c)) return true;
		const std::string arg = line.substr(14);
		Team* pTeam = Team::home;
		long recBefore = -1;   // drawRecord_.selected before the pin (what the last extract copied)
		if (arg == "off") {
			for (const long pid : s_pinned)
				if (GameObjectPtr o = ObjectManager ? ObjectManager->findByPartId(pid) : nullptr) { o->setTargeted(false); o->setSelected(false); }
			s_pinned.clear();
			c.result = "ok"; c.note = "selection pin cleared";
			return true;
		}
		const bool keepPins = arg.starts_with("add ");   // select-object add <partId>: pin this one as well (bars on a building and a tree at once)
		const auto parsed = parseId(keepPins ? arg.substr(4) : arg);
		const long id = parsed.value_or(-1);
		GameObjectPtr obj = (parsed && ObjectManager) ? ObjectManager->findByPartId(id) : nullptr;
		if (!obj) { c.result = "blocked"; c.note = "select-object <partId|off>; no such object"; return true; }
		if (obj->isMover()) {
			// A click on a friendly mover: clear the home roster's selection, then setSelected(true) (missiongui_style.cpp).
			const long homeCmdr = Commander::home ? Commander::home->getId() : -1;
			if (!pTeam || !commanderIdIs(static_cast<Mover*>(obj)->getCommander(), homeCmdr)) { c.result = "blocked"; c.note = "not a player unit"; return true; }
			for (long i = 0; i < pTeam->getRosterSize(); i++)
				if (Mover* m = static_cast<Mover*>(pTeam->getMover(i))) m->setSelected(false);
			obj->setSelected(true);
		} else {
			// Buildings are never in a roster; the cursor marks the object under the mouse selected+targeted (bars, brackets, name,
			// colour) and the per-frame extract clears it again, so the pin re-asserts it every poll.
			if (!keepPins) {
				for (const long pid : s_pinned)
					if (pid != id)
						if (GameObjectPtr prev = ObjectManager->findByPartId(pid)) { prev->setTargeted(false); prev->setSelected(false); }
				s_pinned.clear();
			}
			if (std::find(s_pinned.begin(), s_pinned.end(), id) == s_pinned.end()) s_pinned.push_back(id);
			if (const auto* ba = dynamic_cast<BldgAppearance*>(obj->getAppearance())) recBefore = ba->drawRecord_.selected;
			watch(id, "select-object");
			obj->setSelected(true);
			obj->setTargeted(true);
		}
		char buf[128];
		mc2::fmt::to_buf(buf, "id={:d} class={} selected={:d} rec.selected.before={:d}", mc2::fmt::as_i32(id), mc2::fmt::safe(getObjectClassName(obj->getObjectClass())), mc2::fmt::as_i32(obj->getSelected() ? 1 : 0), mc2::fmt::as_i32(recBefore));
		c.result = "ok"; c.note = buf;
		if (mc2_diag::tagRequested("CMD_VERB"))
			mc2::fmt::print(stderr, "[CMD_VERB] f={:d} select-object {}\n", mc2::fmt::as_u32(static_cast<unsigned long>(g_mc2FrameCounter.load(std::memory_order_relaxed))), buf);
		return true;
	}
	if (line.starts_with("walk-unit-offscreen ")) {
		if (!testGate(c)) return true;
		const auto wa = uicmd_verb::parseWalkArgs(line.c_str() + 20);
		if (!wa) {
			c.result = "blocked"; c.note = "walk-unit-offscreen <partId|name> <x,y>";
			return true;
		}
		const float x = wa->x, y = wa->y;
		const auto found = findMover(wa->unit);
		Mover* m = found.value_or(nullptr);
		const long homeCmdr = Commander::home ? Commander::home->getId() : -1;
		if (!m ||!commanderIdIs(m->getCommander(), homeCmdr)) { c.result = "blocked"; c.note = "no such player unit"; return true; }
		if (s_walk.active) { c.result = "blocked"; c.note = "a walk-unit-offscreen leg is already running"; return true; }
		s_walk = {};
		s_walk.active = true;
		s_walk.partId = m->getPartId();
		s_walk.origin = m->getPosition();
		s_walk.target = glm::vec3(x, y, 0.0f);
		s_walk.startFrame = g_mc2FrameCounter.load(std::memory_order_relaxed);
		UiCmdCtx sel{std::string("select-object ") + std::to_string(s_walk.partId)};
		uiCmdVerbs(sel);
		const std::string go = "order move " + std::to_string(x) + " " + std::to_string(y) + " walk";
		UiCmdCtx order{go};
		uiCmdWorld(order);
		c.result = order.result; c.note = "out leg: " + order.note;
		if (std::string_view(order.result) != "ok") s_walk = {};
		return true;
	}
	return false;
}

void commandVerbsReset() { s_verbs.reset(); }   // mission load: part ids are reused, pins and legs are not carried over

void MissionInterfaceManager::commandVerbsTick()
{
	printWatches();
	if (ObjectManager) for (auto it = s_pinned.begin(); it != s_pinned.end();) {
		if (GameObjectPtr o = ObjectManager->findByPartId(*it); o && !o->isMover()) {
			o->setSelected(true);
			o->setTargeted(true);
			// The sim worker's update may already have run this frame with the flags cleared by the last extract; push the
			// state straight into the appearance so the next extract commits it (what the cursor hover reaches via update).
			if (auto* app = o->getAppearance())
				app->setObjectParameters(o->getPosition(), o->getRotation(), DRAW_BARS | DRAW_TEXT | DRAW_BRACKETS | DRAW_COLORED,
					o->getTeamId(), Team::getRelation(o->getTeamId(), Team::home->getId()));
			++it;
		}
		else it = s_pinned.erase(it);
	}
	if (!s_walk.active || !ObjectManager) return;
	GameObjectPtr o = ObjectManager->findByPartId(s_walk.partId);
	if (!o || !o->getExists()) { s_walk = {}; return; }
	const glm::vec3 goal = s_walk.returning ? s_walk.origin : s_walk.target;
	const glm::vec3 p = o->getPosition();
	const float d = std::hypot(p.x - goal.x, p.y - goal.y);
	const uint32_t now = g_mc2FrameCounter.load(std::memory_order_relaxed);
	if (d > 48.0f && now - s_walk.startFrame < kWalkFrameCap) return;
	if (mc2_diag::tagRequested("CMD_VERB"))
		mc2::fmt::print(stderr, "[CMD_VERB] f={:d} walk-unit-offscreen id={:d} leg={} done dist={:.1f}\n", mc2::fmt::as_u32(static_cast<unsigned long>(now)),
			mc2::fmt::as_i32(s_walk.partId), mc2::fmt::safe(s_walk.returning ? "return" : "out"), d);
	if (s_walk.returning) { s_walk = {}; return; }
	s_walk.returning = true;
	s_walk.startFrame = now;
	UiCmdCtx sel{std::string("select-object ") + std::to_string(s_walk.partId)};
	uiCmdVerbs(sel);
	const std::string back = "order move " + std::to_string(s_walk.origin.x) + " " + std::to_string(s_walk.origin.y) + " walk";
	UiCmdCtx order{back};
	uiCmdWorld(order);
}

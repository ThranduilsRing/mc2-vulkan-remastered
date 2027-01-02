// Pilot mode glue: see pilot_drive.h. Control mapping lives in pilot_drive_core.h.
#include "unit_order_desk.h"
#include "pilot_drive.h"
#include "pilot_drive_core.h"
#include "pilot_journal.h"
#include "../GameOS/gameos/gos_joystick.h"
#include "../GameOS/gameos/gos_gamepad.h"
#include "../GameOS/gameos/gos_render.h"
#include "pilot_weapon_groups.h"
#include "pilot_targeting.h"
#include "math/sim_math.h"
#include "game_rules.h"
#include "mission.h"
#include "missiongui.h"
#include "loadscreen.h"
#include "pilot_hud_layout.h"
#include "pilot_camera.h"
#include "pilot_shot.h"
#include "pilot_flight.h"
#include "../GameOS/gameos/cockpit_frame.h"
#include "file.h"
#include "vfs.h"
#include "command_replay.h"
#include "net/runtime.h"

#include <cmath>
#include <typeinfo>
#include <unordered_map>

#include "../mclib/bdactor.h"   // TreeAppearance: a tree's shape box for the chase eye's blockers
#include "../mclib/terrain_runtime.h"   // render-only guard for a cliff above the gameplay surface
#include "gamecam.h"
#include "controlgui.h"
#include "render_view.h"
#include "mover.h"
#include "terrain.h"
#include "heat_model.h"
#include "package_chassis.h"
#include "../GameOS/gameos/debug_renderer.h"
#include "mech.h"
#include "mechicon.h"
#include <memory>
#include "mech3d.h"
#include "mech_internal.h"
#include "objmgr.h"
#include "team.h"
#include "mc2fmt.h"
#include "../mclib/userinput.h"
#include "../mclib/sim_overlap.h"
#include "../mclib/lod_pop_census.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include "Gates/gate.h"
#include "GuiRuntime/PlayerFrontEnd.h"
#include "GuiRuntime/PlayerSettings.h"
#include "Gates/render_options.h"
#include "GuiRuntime/GuiWindowPolicy.h"
#include "iff_palette.h"
#include "Gates/pilot_mouse.h"
#include "../GameOS/gameos/gos_visual_capture.h"
#include <imgui.h>
#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>
#include <format>
#include <vector>
#include "terrobj.h"
#include "terrain_dirty_queue.h"
#include <chrono>

extern float g_pilotJumpFlameScale;   // mclib/mech3d_render.cpp
extern bool g_pilotLiftJumpCull;   // mclib/mech3d_render.cpp
extern const void* g_pilotHiddenTrees[32];   // mclib/bdactor_render.cpp: the TreeAppearance pointers the draw skips this frame
extern int g_pilotHiddenTreeCount;

namespace mc2::pilot {
static void logHuts();
static std::vector<camera::Blocker> chaseBlockers(camera::Vec3 slot, float wupm, float armM);
namespace {

constexpr float kShoulderMeters = 7.0f;        // over-the-shoulder rig: eye and focus shifted this far to the mech's right, so the mech is out of the reticle
// Mouse gains: Gates/pilot_mouse.h (the shipped constants x the PilotMouseSens option, pitch sign flipped by PilotInvertY).
float clamp01(float v) { return v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v; }
constexpr float kCockpitEyeHeightMeters = 6.5f; // rough head height; replaced by the "cockpit" node when it resolves

struct Session {
	std::unordered_map<const GameObject*, float> wreckSince;
	BattleMech* mech = nullptr;
	View view = View::Tactical;
	State state;
	Input held;              // sampled this frame, consumed by the sim ticks that follow
	TickInput cur;           // what THIS sim tick consumes: live input, or the replay journal row
	bool wantToggle = false, wantView = false;
	int wantSwitch = 0;         // Tab +1 / Shift+Tab -1 pending for the next tick
	long noMechUntil = 0;       // F8 found no own mech: say so until this tick
	float hintFromTime = -1000.0f;   // mission time pilot mode was last left: the "Pilot mode on" hint shows for 8 s from it
	int sentGoal = -2;          // last gesture goal handed to the mech (-2 = none yet)
	JumpEdge jump;
	bool collided = false;      // the sim stopped the mech at an impassable cell this tick
	bool blocked = false;       // stopped by something: throttle dropped, legs stand, HUD says BLOCKED until the pilot lets go of W or turns
	int stalled = 0;            // consecutive ticks wanting to move without translating
	int lastGesture = 0;
	long hintsUntil = 0;        // H brings the full hint list back until this tick
	bool shoulder = true;       // chase view over the right shoulder (F7: shoulder, centred chase, cockpit, tactical)
	long possessTick = 0;   // sim tick of the last possession: the full control hints show for its first seconds
	bool prevToggleKey = false, prevViewKey = false;
	long tick = 0;
	// Stage 2: pilot-only heat (the MC2 sim has none that is not alpha-gated), the last aim result and the section of the shot in flight.
	std::int32_t heatMilli = 0;
	int sinkPercent = 100;
	bool shutdown = false;
	int section = -1;
	std::optional<float> firingRangeM;           // active only inside the pilot's fireWeapon call
	bool aimValid = false;
	glm::vec3 aimPoint{0.0f};
	const char* fireWarning = nullptr;
	float directMeters = 0.f;
	long lastFireTick = -1000;
	int lastFireGroup = -1;
	float mouseAccX = 0.0f, mouseAccY = 0.0f;   // pointer travel (fraction of the window) since the last sim tick
	float pitchNorm = 0.0f;                     // aim pitch, -1..1 of the chassis limit
	GameObjectPtr aimTarget = nullptr;          // what the reticle ray struck last tick (HUD bracket + range)
	float aimMeters = 0.0f;
	camera::Placement sight;                   // solved by the tick, consumed unchanged by the trace; the camera draws between two of them
	struct Drawn { const BattleMech* mech = nullptr; View view = View::Tactical; camera::Rig rig; camera::Vec3 foot; } sightNow, sightLast;
	glm::vec3 rangeOrigin{};                    // a jumping mech's animated rise can be absent from its map root
	bool insideBody = false;
	float zoom = 1.0f;
	int pendingWheel = 0;
	float previousArm = -1.0f;
	camera::JumpHeight jumpHeight;
	float torsoLimitDeg = 0.0f;
	BattleMech* relMech = nullptr;   // the mech just handed back: its first ticks under AI are logged
	int relTicks = 0;
	bool recenter = false;           // the tactical camera returns over the mech, not where the park pose left it
	glm::vec3 recenterPos{0.0f};
	// Weapon groups: the possessed mech's set, the sets of every mech possessed this mission (keyed by part id), the edit ops
	// sampled since the last sim tick, and the group buttons held last tick (a chain group fires on a fresh press).
	GroupSet groups;
	std::unordered_map<int, GroupSet> savedGroups;
	std::unordered_map<int, HeatSlot> savedHeat;   // heat and shutdown stay with the mech (keyed by part id like savedGroups)
	std::uint32_t pendingOps = 0;
	float shoulderSide = 1.0f;                  // +1 right shoulder, -1 left (Z swaps)
	int assistMode = 0;       // aim assist in force this tick: the option live, the journal row under replay
	int assistJournaled = -1; // last mode written to the journal this recording (-1 = none yet)
	int steerMode = 1;        // leg steering in force this tick: 0 Mouse, 1 Keys. The option live, the journal row under replay (Keys until a row says otherwise: recordings made before the option)
	int steerJournaled = -1;  // last steering mode written to the journal this recording (-1 = none yet)
	float mouseSens = 1.0f;   // pilot mouse settings in force this tick: the options live, the journal row under replay
	bool invertY = false;
	bool mouseFromJournal = false;   // replay: a row set them (recordings made before the row keep the live options)
	bool mouseJournaled = false;     // a row with the settings was written this recording
	float sensJournaled = 0.0f;      // the settings that row carried
	bool invertJournaled = false;
	bool turnedLegs = false;  // the legs were commanded to turn this tick (the stock brake must not hold them still)
	std::uint8_t prevFire = 0;
	bool prevAlpha = false;
	// Target lock: the part id of the locked enemy (0 = none), resolved to the object each sim tick, with its range and the keys edge-held for the sampler.
	int lockId = 0;
	MissileLock mlock;                          // LRM / Streak lock: reticle dwell state (derived from the sim each tick, never journaled)
	GameObjectPtr mlockTarget = nullptr;
	float moveLean = 0.0f;                      // A/D lean of the last driven tick (Mouse steering): part of the translation heading
	bool moveByMouse = false;                   // the last driven tick steered by mouse
	long noLockTick = -1000;                    // last tick a lock-required weapon was asked to fire without a lock (HUD flash)
	GameObjectPtr lockTarget = nullptr;
	float lockMeters = 0.0f;
	std::uint32_t lockOps = 0;
	LanceOrder lanceMode = LanceOrder::None;    // the last cockpit lance order, shown as the roster tag
	long lanceSentTick = -1000;                 // follow: the tick the lance was last sent to the pilot, and where the pilot stood then
	glm::vec3 lanceSentPos{0.0f};
	long orderMsgTick = -1000;                  // the tick of the last lance order the pilot gave: the HUD confirms it for a few seconds
	LanceOrder orderMsgOrder = LanceOrder::None;
	unsigned long onlySeatWid = 0;              // pilot only: the watch id of that mech, which a save names even after the mech is down
	int onlySeatPart = -1;                      // pilot only: the part id of the mech driven so far (kept through a down mech; a new session starts without)
	bool onlyNone = false;                      // pilot only: the force has no mech to drive (vehicles only), so the mission plays as usual
	int orderMsgSent = 0;                       // mechs that took it; -1 = refused (no reticle point / no lock)
};
Session g;

struct TacticalCameraSave { bool valid = false; float altitude = 0.0f, desired = 0.0f, angle = 0.0f, yaw = 0.0f; };
static TacticalCameraSave s_tacticalCam;   // the tactical camera height/angle/zoom to return to after a pilot view

float axis(bool plus, bool minus) { return (plus ? 1.0f : 0.0f) - (minus ? 1.0f : 0.0f); }

// The player's own commandable mechs, in object-manager order, as the pure chooser's candidates (allied AI shares the home team but not the commander).
int gatherCands(MechCand* c, int cap, BattleMech** mechs) {
	int n = 0;
	if (!ObjectManager || !Team::home || !Commander::home) return 0;
	for (int i = 0; i < ObjectManager->numMechs && n < cap; ++i) {
		BattleMech* m = ObjectManager->getMech(i);
		if (!m || m->getTeamId() != Team::home->getId()) continue;
		MechCand& k = c[n];
		k.id = m->getPartId();
		k.own = m->getCommanderId() == Commander::home->getId() && m->getPilot();
		k.selected = m->getSelected();
		k.alive = !m->isDestroyed();
		k.disabled = m->isDisabled();
		k.onGui = m->isOnGUI();
		mechs[n++] = m;
	}
	return n;
}

BattleMech* pickLanceMech() {
	MechCand c[128]; BattleMech* mechs[128];
	const int n = gatherCands(c, 128, mechs);
	const auto id = pickInitialMech({c, static_cast<std::size_t>(n)});
	const auto found = std::find_if(c, c + n, [id](const MechCand& k) { return id && k.id == *id; });
	return found == c + n ? nullptr : mechs[found - c];
}

// Pilot only: the seat is the mech driven so far, or the one a save names, else the first own mech of the dropped force (pickOnlySeat); a lost mech never passes the seat on.
unsigned long s_loadedSeatWid = 0;   // from the save just loaded (0 = none); read once, at the first seat taken
BattleMech* pickOnlyMech() {
	MechCand c[128]; BattleMech* mechs[128];
	const int n = gatherCands(c, 128, mechs);
	std::optional<int> kept;
	const unsigned long loadedWid = std::exchange(s_loadedSeatWid, 0UL);   // read once: never left over for a later session
	if (g.onlySeatPart >= 0) kept = g.onlySeatPart;
	else if (loadedWid) {
		if (GameObjectPtr o = ObjectManager ? ObjectManager->getByWatchID(loadedWid) : nullptr) kept = static_cast<int>(o->getPartId());
		else g.onlySeatWid = loadedWid;   // Keep the missing seat through the input and simulation picks.
	}
	if (g.onlySeatWid && !kept) return nullptr;
	const auto id = pickOnlySeat({c, static_cast<std::size_t>(n)}, kept);
	const auto found = std::find_if(c, c + n, [&id](const MechCand& k) { return id && k.id == *id; });
	if (kept && id && *id == *kept) { g.onlySeatPart = *kept; if (loadedWid && !g.onlySeatWid) g.onlySeatWid = loadedWid; }   // a seat found again after a load stays the seat of this session
	mc2::fmt::print_out("[PILOT v1] tick={} event=only_seat cands={} kept={} part={}\n", g.tick, n, kept ? *kept : -1, id ? *id : -1);
	return found == c + n ? nullptr : mechs[found - c];
}

// Pilot only: the player's mech is gone, so the mission is lost, as in MechWarrior 4. A mission already decided keeps its result.
void loseMission() {
	if (!mission || Mission::terminationCounterStarted) return;
	mc2::fmt::print_out("[PILOT v1] tick={} event=pilot_only_lost\n", g.tick);
	mission->forceTerminate(mis_PLAYER_LOST_BIG);
}

// Proof line: the tac-order codes of every own mech but the piloted one, so a swap script can check the lance orders survive.
void logLanceOrders(std::string_view at, const BattleMech* skip) {
	MechCand c[128]; BattleMech* mechs[128];
	const int n = gatherCands(c, 128, mechs);
	for (int i = 0; i < n; ++i) {
		if (!c[i].own || mechs[i] == skip) continue;
		MechWarriorPtr pilot = mechs[i]->getPilot();
		const int cur = pilot ? static_cast<int>(pilot->getCurTacOrder()->code) : -1;
		const int last = pilot ? static_cast<int>(pilot->getLastTacOrder()->code) : -1;
		mc2::fmt::print_out("[PILOT v1] tick={} event=lance_orders at={} part={} cur={} last={}\n", g.tick, at, c[i].id, cur, last);
	}
}

BattleMech* pickSwitchTarget(const BattleMech* cur, int dir) {
	MechCand c[128]; BattleMech* mechs[128];
	const int n = gatherCands(c, 128, mechs);
	const auto id = pickSwitchMech({c, static_cast<std::size_t>(n)}, cur ? const_cast<BattleMech*>(cur)->getPartId() : -1, dir);
	const auto found = std::find_if(c, c + n, [id](const MechCand& k) { return id && k.id == *id; });
	return found == c + n ? nullptr : mechs[found - c];
}

constexpr float kMuzzleMeters = 6.0f;      // weapons fire from about torso height toward the ray's impact point
constexpr float kMechSphereMeters = 7.0f;  // MC2 has no per-part collision: a mover is hit as a sphere of about its size

struct Aim { bool valid = false; glm::vec3 point{0.0f}; GameObjectPtr target = nullptr; float meters = 0.0f; float heightFrac = 0.5f; bool lockOnly = false; bool structureBlock = false; glm::vec3 eye{0.0f}, dir{0.0f}; };

// Missiles that need a lock, read from the component data (never the name): the LRM family and Streak SRM. Plain SRM dumb-fires.
bool lockRequired(BattleMech* m, long w) {
	MasterComponent& mc = MasterComponent::masterList[m->inventory[w].masterID];
	if (mc.getForm() != COMPONENT_FORM_WEAPON_MISSILE) return false;
	const WeaponAmmoType at = mc.getWeaponAmmoType();
	return at == WEAPON_AMMO_LRM || at == WEAPON_AMMO_ST || mc.getWeaponStreak();
}
// Longest reach in meters of the mech's working weapons (only lock-required ones when `lockOnly`), 0 when it has none.
float longestRangeM(BattleMech* m, bool lockOnly) {
	float best = 0.0f;
	for (long i = 0; i < m->numWeapons; ++i) {
		const long w = m->numOther + i;
		if (m->inventory[w].disabled || !m->inventory[w].health) continue;
		if (lockOnly && !lockRequired(m, w)) continue;
		best = std::max(best, weaponMaxRange(m->inventory[w].masterID));
	}
	return best;
}

// Pick volume of a building or turret (world units). A building with a footprint: an upright cylinder from its base to its top, radius its OBB radius
// (clamped 2..60 m, never under the extent radius). Anything else (turrets): the old extent sphere. WHY: see rayCylinderHit.
struct StructVolume { bool cylinder = false; float base[3] = {0, 0, 0}; float centre[3] = {0, 0, 0}; float r = 0.0f; float h = 0.0f; };
StructVolume structureVolume(const GameObjectPtr& o) {
	StructVolume v;
	const float wupm = worldUnitsPerMeter;
	const glm::vec3 p = o->getPosition();
	const float ext = std::max(o->getExtentRadius(), 4.0f * wupm);
	v.base[0] = p.x; v.base[1] = p.y; v.base[2] = p.z;
	v.r = ext; v.centre[0] = p.x; v.centre[1] = p.y; v.centre[2] = p.z + ext * 0.5f;
	if (auto* ba = dynamic_cast<BldgAppearance*>(o->getAppearance())) {
		const float top = ba->getTopZ() - p.z;
		if (top > 1.0f) {
			v.cylinder = true;
			v.r = std::max(std::clamp(ba->getRadius(), 2.0f * wupm, 60.0f * wupm), ext);
			v.h = std::max(top, ext);
			v.centre[2] = p.z + v.h * 0.5f;
		}
	}
	return v;
}

// World xy heading of the torso (the pilot's aim yaw) as a unit vector.
glm::vec2 torsoHeading(const BattleMech* m) {
	const glm::vec3 fv = const_cast<BattleMech*>(m)->getRotationVector();
	const float yaw = glm::degrees(mc2::sim::math::atan2(fv.x, -fv.y)) + m->torsoRotation;
	const float r = glm::radians(yaw);
	return {mc2::sim::math::sin(r), -mc2::sim::math::cos(r)};
}

glm::vec3 world(camera::Vec3 p) {
	return glm::vec3(p.x, p.y, p.z) * worldUnitsPerMeter;
}

camera::Vec3 metres(glm::vec3 p) {
	return {p.x / worldUnitsPerMeter, p.y / worldUnitsPerMeter, p.z / worldUnitsPerMeter};
}

bool fallen(GameObjectPtr o) {
	if (!o || !o->isMech() || !o->getAppearance()) return false;
	// A just-spawned contact need not have indexed its first gesture yet.
	const long gesture = o->getAppearance()->getCurrentGestureId();
	if (gesture < 0 || gesture >= MAX_MECH_ANIMATIONS) return false;
	const auto state = static_cast<BattleMech*>(o)->getBodyState();
	return state == MECH_STATUSCHUNK_BODYSTATE_FALLEN_FORWARD || state == MECH_STATUSCHUNK_BODYSTATE_FALLEN_BACKWARD;
}

bool jumpingMech(GameObjectPtr o) {
	if (!o || !o->isMech() || !o->getAppearance()) return false;
	const auto& anim = static_cast<const Appearance*>(o->getAppearance())->unitAnim();
	return anim.inJump || anim.jumpAirborne;
}

constexpr float kProneHalfHeightM = 2.5f;

// Never consult a presented pose, render LOD, visual terrain bake or frame clock here.
camera::Placement placeSight(BattleMech* m) {
	const glm::vec2 heading = torsoHeading(m);
	const float yaw = glm::degrees(mc2::sim::math::atan2(heading.x, -heading.y));
	const camera::Vec3 foot = metres(m->getPosition());
	auto* app = m->getAppearance();
	if (app) app->settleSimPose();
	const auto* pose = app && app->simPose->ready ? app->simPose.get() : nullptr;
	const auto height = [](camera::Vec3 p) {
		return std::max(Terrain::waterElevation, land->getTerrainElevation(world(p))) / worldUnitsPerMeter;
	};
	// Mech3DAppearance fixes the model radius at initialization.
	const float radiusM = app ? app->getRadius() / worldUnitsPerMeter : 0.f;
	const float size = camera::sizeScale(radiusM);
	const bool prone = fallen(m);
	camera::FlightCentre nodes{foot};
	if (pose) {
		nodes.include(metres(pose->cockpit));
		if (!nodes.count) {
			nodes.include(metres(pose->hitLeft));
			nodes.include(metres(pose->hitRight));
		}
		if (!nodes.count) for (const auto& node : pose->shapeNodes) nodes.include(metres(node));
	}
	const float fallback = kCockpitEyeHeightMeters * size;
	camera::Vec3 head = nodes.centre(false, prone ? kProneHalfHeightM : fallback);
	const float lift = g.jumpHeight.sample(nodes.count ? head.z - foot.z : 0.f, jumpingMech(m), fallback, prone);
	g.rangeOrigin = m->getPosition();
	g.rangeOrigin.z += lift * worldUnitsPerMeter;
	if (g.view == View::Cockpit) {
		head.z = std::max(head.z, height(head) + camera::kClearanceM);
		return {camera::cockpitRig(head, yaw, g.state.aimPitchDeg), {}};
	}
	const auto rig = camera::chaseRig(foot, yaw, g.state.aimPitchDeg, lift,
		g.shoulder ? kShoulderMeters * g.shoulderSide : 0.0f, size, g.zoom);
	const auto toEye = camera::sub(rig.eye, rig.slot);
	const float nominal = camera::len(toEye);
	const auto blockers = chaseBlockers(rig.slot, worldUnitsPerMeter, nominal);
	// Keep the lane's arm diagnostics on the geometry actually tested by this tick.
	static camera::Vec3 logged{1.e9f, 0, 0};
	if (std::fabs(rig.slot.x - logged.x) > 30.f || std::fabs(rig.slot.y - logged.y) > 30.f) {
		logged = rig.slot;
		const auto u = camera::mul(toEye, 1.f / nominal);
		for (const auto& b : blockers)
			mc2::fmt::print_out("[PILOTCAM v1] blocker c={:.1f},{:.1f},{:.1f} r={:.1f} h={:.1f} entry={:.1f}\n", b.c.x, b.c.y, b.c.z, b.r, b.h, camera::entryDistance(rig.slot, u, b));
	}
	static float s_loggedRadius = -1.f;
	if (std::fabs(radiusM - s_loggedRadius) > 0.01f) { s_loggedRadius = radiusM; mc2::fmt::print_out("[PILOTCAM v1] size radius={:.2f}m scale={:.2f} zoom={:.2f} arm={:.1f}m\n", radiusM, camera::sizeScale(radiusM), g.zoom, nominal); }
	auto result = camera::placeChase(rig, size, g.previousArm, blockers, height);
	g.previousArm = result.arm.distance;
	g.insideBody = result.arm.distance < camera::kMinEyeDistanceM * size;
	return result;
}

// The gesture's full-stride speed (the appearance type's end velocity, scaled by the engine), or `fallback` when the type has none.
float gestureTopSpeed(BattleMech* m, unsigned long gesture, float fallback) {
	auto* app = m ? m->getAppearance() : nullptr;
	auto* type = app ? dynamic_cast<Mech3DAppearanceType*>(app->getAppearanceType()) : nullptr;
	if (!type) return fallback;
	const float v = std::max(type->getEndVel(static_cast<long>(gesture)), type->getStartVel(static_cast<long>(gesture))) * m->engineSpeedScale();
	return v > 0.0f ? v : fallback;
}

// contactView includes presentation hysteresis, so it cannot decide a tick's target.
bool detectedEnemy(MoverPtr o, BattleMech* me) {
	return o && me && o->getExists() && o->isEnemy(me->getTeam()) && o->getContactInfo() &&
		mc2::contactVisibility(o->getContactStatus(me->getTeamId(), true)).blip;
}

bool flyer(GameObjectPtr o) {
	if (!o || !o->isMover()) return false;
	if (moveLevelForType(static_cast<MoverPtr>(o)->getMoveType()) == 2) return true;
	// The MW4 Renegade has no MoveType. Only the pilot needs its elevated
	// hull here, never change its pathfinding, orders or saved move type.
	if (o->getObjectClass() != GROUNDVEHICLE || !o->getAppearance()) return false;
	const auto& pose = *o->getAppearance()->simPose;
	return pose.ready && camera::raisedHull(pose.shapeNodes, pose.root.z, 2 * kMechSphereMeters * worldUnitsPerMeter);
}

bool animatedCentre(GameObjectPtr o) {
	return flyer(o) || jumpingMech(o) || fallen(o);
}

glm::vec3 aimCentre(GameObjectPtr o) {
	const glm::vec3 p = o->getPosition();
	constexpr float offset = 0.85f * kMechSphereMeters;
	const bool prone = fallen(o);
	if (!flyer(o) && !jumpingMech(o) && !prone) return p + glm::vec3(0, 0, offset * worldUnitsPerMeter);
	camera::FlightCentre centre{metres(p)};
	if (auto* app = o->getAppearance()) {
		app->settleSimPose();
		const auto& pose = *app->simPose;
		if (pose.ready) {
			centre.include(metres(pose.hitLeft));
			centre.include(metres(pose.hitRight));
			if (!centre.count) centre.include(metres(pose.cockpit));
			if (!centre.count) for (const auto& node : pose.shapeNodes) centre.include(metres(node));
		}
	}
	const float floor = std::max(Terrain::waterElevation, land->getTerrainElevation(p));
	return world(centre.centre(flyer(o) && p.z > floor + worldUnitsPerMeter, prone ? kProneHalfHeightM : offset));
}

float targetRangeM(glm::vec3 own, GameObjectPtr o) {
	return glm::length((animatedCentre(o) ? aimCentre(o) : o->getPosition()) - own) / worldUnitsPerMeter;
}

std::optional<float> surfaceDistance(camera::Vec3 eye, camera::Vec3 dir, float reach) {
	return camera::surfaceHit(eye, dir, reach, Terrain::worldUnitsPerVertex / worldUnitsPerMeter,
		Terrain::waterElevation / worldUnitsPerMeter,
		[](camera::Vec3 p) { return land->getTerrainElevation(world(p)) / worldUnitsPerMeter; });
}

// A screen capture cannot distinguish a contact outside the ray from a
// contact behind terrain or a rejected weapon window. Sample at the trigger.
bool traceTrigger() {
	return (g.cur.held.fireGroups || g.cur.held.alpha) &&
		((g.cur.held.fireGroups & ~g.prevFire) || (g.cur.held.alpha && !g.prevAlpha) || g.tick % 15 == 0) &&
		mc2::gate::get<"MC2_DEV">();
}

// The reticle ray: from the chase eye through the view axis (pitch of the chase rig plus the pilot's aim pitch), marched against the
// terrain height field and the enemy movers (sphere test). The result is the point the reticle shows and the shots are sent to.
Aim traceAim(BattleMech* m, float maxMeters) {
	Aim a;
	const float wupm = worldUnitsPerMeter;
	const glm::vec3 mp = g.rangeOrigin;
	const glm::vec3 eye = world(g.sight.rig.eye);
	const camera::Vec3 f = g.sight.rig.forward;
	const glm::vec3 dir(f.x, f.y, f.z);
	const auto surface = surfaceDistance(g.sight.rig.eye, f, maxMeters);
	const bool diagnose = traceTrigger();
	if (diagnose) {
		const auto e = g.sight.rig.eye;
		mc2::fmt::print_out("[PILOT v1] tick={} event=sight eye_m={:.3f},{:.3f},{:.3f} dir={:.6f},{:.6f},{:.6f} elevation={:.3f} torso_yaw={:.3f} surface_m={:.3f}\n",
			g.tick, e.x, e.y, e.z, f.x, f.y, f.z, -g.sight.rig.pitchDeg, m->torsoRotation, surface.value_or(-1.f));
	}
	float tBest = surface.value_or(maxMeters) * wupm;
	GameObjectPtr hit = nullptr;
	glm::vec3 hitCenter(0.0f);
	float halfHeight = kMechSphereMeters;
	// Enemy movers in front of the terrain hit.
	for (long i = 0, n = ObjectManager->getNumMovers(); i < n; ++i) {
		MoverPtr o = ObjectManager->getMover(i);
		if (!o || o == m || o->isDestroyed() || o->isDisabled() || !detectedEnemy(o, m)) continue;
		const glm::vec3 c = aimCentre(o);
		const float radiusZ = fallen(o) ? kProneHalfHeightM : kMechSphereMeters;
		const auto entry = camera::sightHit(g.sight.rig, metres(c), kMechSphereMeters, radiusZ);
		if (diagnose && flyer(o)) {
			const auto delta = (c - eye) / wupm;
			const float depth = glm::dot(delta, dir);
			mc2::fmt::print_out("[PILOT v1] tick={} event=air part={} centre_m={:.3f},{:.3f},{:.3f} root_z_m={:.3f} depth_m={:.3f} radial_m={:.3f} entry_m={:.3f}\n",
				g.tick, o->getPartId(), c.x/wupm, c.y/wupm, c.z/wupm, o->getPosition().z/wupm,
				depth, glm::length(delta - depth * dir), entry.value_or(-1.f));
		}
		if (entry && *entry * wupm < tBest) {
			tBest = *entry * wupm;
			hit = o;
			halfHeight = radiusZ;
			hitCenter = c - glm::vec3(0, 0, 0.85f * halfHeight * wupm);
		}
	}
	// Buildings and turrets (hangars, towers, bunkers): they block the ray; one that is not ours is also the target, so a shot at it goes through
	// the sim's own fire path and damages it by the stock rules.
	auto structure = [&](GameObjectPtr o) {
		if (!o || o->isDestroyed()) return;
		const StructVolume v = structureVolume(o);
		const glm::vec3 p = o->getPosition();
		const float e[3] = {eye.x, eye.y, eye.z}, d[3] = {dir.x, dir.y, dir.z};
		const float th = v.cylinder ? rayCylinderHit(e, d, v.base, v.r, v.h) : raySphereHit(e, d, v.centre, v.r);
		const bool ours = m->getTeam() && o->getTeam() == m->getTeam();
		const StructureStrike ss = structureStrike(th, tBest, ours);
		if (ss == StructureStrike::None) return;
		tBest = th; hitCenter = p;
		halfHeight = kMechSphereMeters;
		hit = ss == StructureStrike::Target ? o : nullptr;
		a.structureBlock = ss == StructureStrike::Block;
	};
	for (long i = 0, n = ObjectManager->getNumBuildings(); i < n; ++i) structure(ObjectManager->getBuilding(i));
	for (long i = 0, n = ObjectManager->getNumTurrets(); i < n; ++i) structure(ObjectManager->getTurret(i));
	// Force fire: a ray that strikes nothing (open sky) still names a point, at the reach of the longest weapon, so shots fly where the reticle points.
	if (!surface && !hit && !a.structureBlock) {
		const float reach = longestRangeM(m, false);
		tBest = std::min(tBest, camera::skyDistance(g.sight.rig, metres(mp), reach > 0 ? reach : 50.f) * wupm);
	}
	a.eye = eye; a.dir = dir;
	a.point = eye + dir * tBest;
	a.valid = true;
	a.target = hit;
	a.meters = animatedCentre(hit) ? targetRangeM(mp, hit) : glm::length(a.point - mp) / wupm;
	if (hit) a.heightFrac = glm::clamp((a.point.z - hitCenter.z) / (2.0f * halfHeight * wupm * 0.85f + 1e-3f), 0.0f, 1.0f);
	return a;
}

// Weapon groups by type (MW-style): 1 energy, 2 ballistic, 3 missile. Alpha strike = every weapon.
int groupOf(BattleMech* m, long w) {
	switch (MasterComponent::masterList[m->inventory[w].masterID].getForm()) {
		case COMPONENT_FORM_WEAPON_BALLISTIC: return 1;
		case COMPONENT_FORM_WEAPON_MISSILE: return 2;
		default: return 0;
	}
}

// Group set for a mech about to be possessed: its saved set from earlier in the mission when the loadout is unchanged, else the stock grouping.
void loadGroups(BattleMech* m) {
	std::uint8_t kinds[kMaxWeapons];
	const int n = static_cast<int>(std::min<long>(m->numWeapons, kMaxWeapons));
	for (int i = 0; i < n; ++i) kinds[i] = static_cast<std::uint8_t>(groupOf(m, m->numOther + i));
	const auto it = g.savedGroups.find(m->getPartId());
	const std::span<const std::uint8_t> loadout{kinds, static_cast<std::size_t>(n)};
	if (it != g.savedGroups.end()) {
		const auto& [partId, saved] = *it;
		g.groups = sameLoadout(saved, loadout) ? saved : makeGroupSet(loadout);
	} else {
		g.groups = makeGroupSet(loadout);
	}
	g.prevFire = 0;
	g.prevAlpha = false;
}
void saveGroups(const BattleMech* m) {
	if (!m) return;
	const int id = const_cast<BattleMech*>(m)->getPartId();
	g.savedGroups[id] = g.groups;
	g.savedHeat[id] = HeatSlot{g.heatMilli, g.shutdown, g.tick};
}

// The target a lock-required weapon flies at: HUD target lock when in 3D reach, else the reticle-dwell lock. One distance (3D) for choosing and checking.
struct MissileSel { MissileAim src = MissileAim::None; GameObjectPtr target = nullptr; float meters = 0.0f; };
MissileSel pickMissile(BattleMech* m, long w) {
	MissileSel r;
	const float lockM3 = g.lockTarget ? targetRangeM(g.rangeOrigin, g.lockTarget) : 0.0f;
	r.src = missileAimSource(g.lockTarget != nullptr, g.lockTarget && m->weaponInRange(w, lockM3, MapCellDiagonal), g.mlock.locked);
	r.target = r.src == MissileAim::TargetLock ? g.lockTarget : g.mlockTarget;
	r.meters = r.src == MissileAim::TargetLock ? lockM3 : (r.target ? targetRangeM(g.rangeOrigin, r.target) : 0.0f);
	return r;
}

// Heat capacity tracks refits and damage. Use the same integer tick for
// a mech being driven and for one cooling while another seat is occupied.
int cooledHeat(const BattleMech* m, int heat, int cap) {
	return mc2::heat::dissipate(heat, coolingCapacity(cap, m->chassisHeatPoints, g.sinkPercent), 20);
}

int coolCockpit(BattleMech* m) {
	const int cap = m->heatState.capacity > 0 ? m->heatState.capacity : mc2::heat::capacityMilli(30, 0);
	g.heatMilli = cooledHeat(m, g.heatMilli, cap);
	if (g.shutdown && g.heatMilli <= cap / 2) { g.shutdown = false; mc2::fmt::print_out("[PILOT v1] tick={} event=restart heat={}\n", g.tick, g.heatMilli); }
	if (!g.shutdown && g.heatMilli >= cap) {
		g.shutdown = true; g.state.throttle = 0.0f;
		mc2::fmt::print_out("[PILOT v1] tick={} event=shutdown heat={}/{}\n", g.tick, g.heatMilli, cap);
	}
	return cap;
}

void fireHeld(BattleMech* m, const Aim& aim, int cap) {
	g.fireWarning = nullptr;
	g.directMeters = aim.meters;
	if (!g.cur.held.alpha && !g.cur.held.fireGroups) return;
	if (g.shutdown) { g.fireWarning = "SHUTDOWN"; return; }
	const auto body = m->getBodyState();
	if (body == MECH_STATUSCHUNK_BODYSTATE_PARKED) { g.fireWarning = "PARKED"; return; }
	if (body == MECH_STATUSCHUNK_BODYSTATE_FALLEN_FORWARD || body == MECH_STATUSCHUNK_BODYSTATE_FALLEN_BACKWARD) {
		g.fireWarning = "FALLEN";
		return;
	}
	Volley volley;
	// One weapon through the same sim fire path every shot of the possessed mech uses; false when the sim refused (recycling etc.).
	auto tryFire = [&](int i, int grp) -> bool {
		const long w = m->numOther + i;
		if (m->inventory[w].disabled || !m->inventory[w].health || m->getWeaponShots(w) == 0) return false;
		const bool needLock = lockRequired(m, w);
		// A lock-required missile goes to the HUD target lock when it is in reach (arcing, so rocks on the way never catch it), else to the reticle-dwell lock.
		const MissileSel ms = needLock ? pickMissile(m, w) : MissileSel{};
		const MissileAim src = ms.src;
		GameObjectPtr const missileTarget = ms.target;
		if (needLock && src == MissileAim::None && g.lockTarget) {
			volley.check(false, true);
			return false;
		}
		if (needLock && src == MissileAim::None) { if (g.tick - g.noLockTick >= 20) mc2::fmt::print_out("[PILOT v1] tick={} event=nolock grp={} w={} (lock-required weapon, no lock: refused)\n", g.tick, grp, w); g.noLockTick = g.tick; return false; }   // LRM / Streak: no lock, no shot
		const float rangeM = needLock && missileTarget ? ms.meters : aim.meters;
		const bool inRange = m->weaponInRange(w, rangeM, MapCellDiagonal);
		if (traceTrigger()) {
			float lo, hi;
			weaponRangeWindow(m->inventory[w].masterID, lo, hi);
			mc2::fmt::print_out("[PILOT v1] tick={} event=window w={} dist_m={:.3f} min_m={:.3f} max_m={:.3f} buffer_m={:.3f} inRange={}\n",
				g.tick, w, rangeM, lo, hi, MapCellDiagonal, inRange);
		}
		if (!inRange) { volley.check(false, needLock || aim.lockOnly); return false; }
		float dmg = 0.0f;
		glm::vec3 pt = aim.point;
		g.section = (aim.target && !aim.lockOnly && missileSectionApplies(needLock, aim.target == missileTarget)) ? (aim.heightFrac > 0.62f ? MECH_HIT_SECTION_TOP : aim.heightFrac < 0.33f ? MECH_HIT_SECTION_BOTTOM : MECH_HIT_SECTION_MIDDLE) : -1;
		// Direct assist needs an endpoint for the muzzle check too. Only
		// the reticle's own contact gets a forced section and guaranteed hit.
		GameObjectPtr recipient = needLock ? missileTarget : aim.target;
		const bool directed = !aim.lockOnly && (!needLock || recipient == aim.target);
		const bool fixed = directed || !needLock || animatedCentre(recipient);
		if (!directed && fixed) pt = aimCentre(recipient);
		g.firingRangeM = rangeM;
		const long rc = m->fireWeapon(recipient, scenarioTime, w, 0, -1,
			fixed ? &pt : nullptr, dmg);
		g.firingRangeM.reset();
		const int section = g.section;
		g.section = -1;
		if (rc == kPilotShotBlocked) volley.masked = true;
		else volley.check(true, needLock || aim.lockOnly);
		if (rc != 0) {
			if (g.tick % 30 == 0) mc2::fmt::print_out("[PILOT v1] tick={} event=nofire grp={} w={} rc={}\n", g.tick, grp, w, rc);
			return false;
		}
		g.heatMilli += mc2::heat::weaponCost(m->getWeaponHeat(w));
		g.lastFireTick = g.tick;
		g.lastFireGroup = grp - 1;
		mc2::fmt::print_out("[PILOT v1] tick={} event=fire needlock={} locked={} grp={} w={} target={} dist={:.0f}m frac={:.2f} sect={} dmg={:.1f} heat={}/{}\n", g.tick, needLock ? 1 : 0, g.mlock.locked ? 1 : 0, grp, w,
			recipient ? recipient->getPartId() : 0, rangeM, aim.heightFrac, section, dmg, g.heatMilli, cap);
		return true;
	};
	int list[kMaxWeapons];
	const int nList = groupFireList(g.groups, g.cur.held.fireGroups, g.cur.held.alpha, list);
	for (int k = 0; k < nList; ++k) {
		int grp = 0;   // lowest held group the weapon belongs to (0 = alpha only), for the log
		for (int q = 0; q < kNumGroups; ++q) if ((g.groups.mask[list[k]] & (1u << q)) && (g.cur.held.fireGroups & ~g.groups.chain & (1u << q))) { grp = q + 1; break; }
		tryFire(list[k], grp);
	}
	// Chain groups: one weapon per press, then one per kChainDelayTicks while held, cycling through the members.
	for (int q = 0; q < kNumGroups; ++q) {
		if (!(g.cur.held.fireGroups & g.groups.chain & (1u << q))) continue;
		const bool fresh = !(g.prevFire & (1u << q));
		if (!chainDue(g.groups, q, g.tick, fresh)) continue;
		int cand[kMaxWeapons];
		const int nc = chainCandidates(g.groups, q, cand);
		for (int k = 0; k < nc; ++k)
			if (tryFire(cand[k], q + 1)) { chainFired(g.groups, q, cand[k], g.tick); break; }
	}
	g.fireWarning = volley.warning(g.lockTarget && !aim.target && !aim.structureBlock);
}

// ---- Lance orders ----
// F1-F4 send the player's other mechs the same pilot orders the tactical command bar issues (origin = commander). Follow sends each mech to its own
// slot beside the pilot and is repeated as the pilot moves; the rest are one-shot. Runs on the sim tick from the journaled ops, so a replay repeats it.
void issueLanceOrder(LanceOrder o, const Aim& aim, bool repeat) {
	if (o == LanceOrder::None || !g.mech || !land) return;
	MechCand c[128]; BattleMech* mechs[128];
	const int n = gatherCands(c, 128, mechs);
	const float wupm = worldUnitsPerMeter;
	const glm::vec3 pp = g.mech->getPosition();
	glm::vec3 centre = pp;
	GameObjectPtr tgt = nullptr;
	if (o == LanceOrder::Move) {
		if (!aim.valid) { mc2::fmt::print_out("[PILOT v1] tick={} event=lance order=move refused (no reticle point)\n", g.tick); g.orderMsgTick = g.tick; g.orderMsgOrder = o; g.orderMsgSent = -1; return; }
		centre = aim.point;
	} else if (o == LanceOrder::Attack) {
		tgt = g.lockTarget ? g.lockTarget : aim.target;
		if (!tgt || tgt->isDestroyed()) { mc2::fmt::print_out("[PILOT v1] tick={} event=lance order=attack refused (no lock)\n", g.tick); g.orderMsgTick = g.tick; g.orderMsgOrder = o; g.orderMsgSent = -1; return; }
	}
	g.lanceMode = o;
	mc2::order_desk::WriterScope door_(mc2::order_desk::OrderWriter::PilotLance);
	const auto attack = [](BattleMech* m, GameObjectPtr what) {
		TacticalOrder t;
		t.init(ORDER_ORIGIN_COMMANDER, TACTICAL_ORDER_ATTACK_OBJECT);
		t.targetWID = what->getWatchID();
		t.attackParams.type = ATTACK_TO_DESTROY;
		t.attackParams.method = ATTACKMETHOD_RANGED;
		t.attackParams.range = FIRERANGE_OPTIMAL;
		t.attackParams.pursue = true;
		t.moveParams.wayPath.mode[0] = TRAVEL_MODE_FAST;
		t.pack(nullptr, nullptr);
		m->handleTacticalOrder(t);
	};
	int sent = 0;
	for (int i = 0; i < n; ++i) {
		BattleMech* m = mechs[i];
		if (m == g.mech || !c[i].own || !c[i].alive || c[i].disabled || !m->getPilot()) continue;
		MechWarriorPtr pl = m->getPilot();
		bool regroup = false;
		if (o == LanceOrder::Free) {   // keeps the enemy it is on while that one lives, else takes the nearest detected one, else comes back to the pilot
			const TacticalOrder* cur = pl->getCurTacOrder();
			const GameObjectPtr on = repeat && cur->code == TACTICAL_ORDER_ATTACK_OBJECT ? ObjectManager->getByWatchID(cur->targetWID) : nullptr;
			if (on && !on->isDestroyed() && !on->isDisabled()) { ++sent; continue; }
			const auto metres = [m](const glm::vec3& p) { return glm::length(glm::vec2(p.x - m->getPosition().x, p.y - m->getPosition().y)) / worldUnitsPerMeter; };
			MoverPtr nearest = nullptr;
			for (long k = 0, nm = ObjectManager->getNumMovers(); k < nm; ++k) {
				MoverPtr e = ObjectManager->getMover(k);
				if (e && liveContact(e->isDestroyed(), e->isDisabled()) && detectedEnemy(e, m) && (!nearest || metres(e->getPosition()) < metres(nearest->getPosition()))) nearest = e;
			}
			if (nearest) { attack(m, nearest); ++sent; continue; }
			regroup = metres(pp) > kFreeRegroupMeters;
		}
		if (o == LanceOrder::Follow || o == LanceOrder::Move || regroup) {
			glm::vec3 d = centre;
			const float side = (sent % 2 == 0) ? 1.0f : -1.0f;
			d.x += side * (10.0f + 8.0f * static_cast<float>(sent / 2)) * wupm;   // each mech its own slot beside the point
			d.y -= 6.0f * static_cast<float>(sent / 2) * wupm;
			d.z = land->getTerrainElevation(d);
			pl->orderMoveToPoint(false, true, ORDER_ORIGIN_COMMANDER, d, -1, TACORDER_PARAM_RUN);
		} else if (o == LanceOrder::Attack) {
			attack(m, tgt);
		} else if (o == LanceOrder::Hold) {
			pl->orderStop(false, true);
		}
		++sent;
	}
	if (!repeat || sent == 0) mc2::fmt::print_out("[PILOT v1] tick={} event=lance order={} mechs={} point={:.0f},{:.0f}\n", g.tick, lanceOrderTag(o), sent, centre.x, centre.y);
	g.lanceSentTick = g.tick; g.lanceSentPos = pp;
	if (!repeat) { g.orderMsgTick = g.tick; g.orderMsgOrder = o; g.orderMsgSent = sent; }
}

// ---- Damage icons ----
// The stock mech damage icons (MechIcon, the same art and per-location recolour the tactical info panel draws): a front view and a rear
// view per chassis. Each panel owns a private MechIcon so the recolour never touches a roster slot's texture, and the icon exists for
// any mech, roster or not, so the target panel uses the same path.
struct DollIcon {
	std::unique_ptr<MechIcon> icon;
	BattleMech* mech = nullptr;
};
DollIcon s_ownIcon, s_tgtIcon;
DollIcon s_rosterIcon[8];   // one private icon per roster row (the lancemates' stock mech icons)

void dropIcon(DollIcon& d) {
	if (d.icon) d.icon->detachUnit();   // the mech may already be gone: the icon must not look at it again
	d.icon.reset();
	d.mech = nullptr;
}

MechIcon* iconFor(DollIcon& d, BattleMech* m) {
	if (d.mech != m) {
		dropIcon(d);
		if (m) {
			auto ic = std::make_unique<MechIcon>();
			ic->setLocationIndex(16);
			if (ic->init(m)) { ic->setDrawBack(true); d.icon = std::move(ic); }
			else ic->detachUnit();
			d.mech = m;
		}
	}
	if (d.icon) d.icon->update();
	return d.icon.get();
}

// The front (rear = false) or rear icon, fitted inside r keeping the icon's aspect and centred.
void drawDoll(ImDrawList* dl, const HudRect& r, MechIcon* icon, bool rear) {
	if (!icon) return;
	uint64_t tex = 0;
	float u0, v0, u1, v1;
	if (!(rear ? icon->getUnitIconBackTexUV(tex, u0, v0, u1, v1) : icon->getUnitIconTexUV(tex, u0, v0, u1, v1))) return;
	const float aspect = 32.0f / 38.0f;
	const float fullWidth = r.h * aspect;
	const float w = std::min(fullWidth, r.w);
	const float h = fullWidth > r.w ? w / aspect : r.h;
	const float x = r.x + (r.w - w) * 0.5f, y = r.y + (r.h - h) * 0.5f;
	dl->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), ImVec2(x, y), ImVec2(x + w, y + h), ImVec2(u0, v0), ImVec2(u1, v1));
}

float hudWidth(std::string_view s, float fs) {
	return s.empty() ? 0.0f : ImGui::GetFont()->CalcTextSizeA(fs, 1e6f, 0, s.data(), s.data() + s.size()).x;
}

std::string_view fitText(std::string_view s, float maxW, float fs);

// Mech names for the info panels: the long name and the variant.
std::string_view mechTitle(GameObjectPtr o, std::span<char> buf) {
	if (BattleMech* bm = dynamic_cast<BattleMech*>(o)) {
		*std::format_to_n(buf.data(), buf.size() - 1, "{}  {}", bm->getIfaceName() ? bm->getIfaceName() : "MECH",
			bm->getVariantName() ? bm->getVariantName() : "").out = '\0';
		return buf.data();
	}
	return o && o->getName() ? o->getName() : "TARGET";
}

// Top-right target panel: name and variant, range, and front + rear dolls of the locked (else reticle) target.
void drawTargetPanel(ImDrawList* dl, const HudLayout& L, GameObjectPtr t, float meters, bool locked, float fs, ImU32 shadow) {
	HudRect r = L.targetInfo;
	const float u = L.u;
	if (!t && ControlGui::instance && ControlGui::instance->isMoviePlaying()) {   // the comm video fills the top-right corner: the one-line panel goes under the compass
		r.w = 330.0f * u; r.x = L.compass.x + (L.compass.w - r.w) * 0.5f; r.y = L.compass.y + L.compass.h + 40.0f * u;
	}
	// A target that is not a mech has no damage doll: its panel shrinks to the name and range lines.
	const float shownH = !t ? fs + 12.0f * u : dynamic_cast<BattleMech*>(t) ? r.h : 2.0f * fs + 10.0f * u;   // no target: one line, not an empty box
	dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + shownH), IM_COL32(0, 0, 0, 120));
	auto text = [&](ImVec2 p, ImU32 c, std::string_view s) { if (s.empty()) return; dl->AddText(ImGui::GetFont(), fs, ImVec2(p.x + 1, p.y + 1), shadow, s.data(), s.data() + s.size()); dl->AddText(ImGui::GetFont(), fs, p, c, s.data(), s.data() + s.size()); };
	if (!t) {
		constexpr auto msg = "NO TARGET   (T next, R nearest)";
		text({r.x + (r.w - hudWidth(msg, fs)) * 0.5f, r.y + 6 * u}, IM_COL32(205, 235, 210, 245), msg);
		return;
	}
	char buf[128];
	text(ImVec2(r.x + 8.0f * u, r.y + 4.0f * u), locked ? IM_COL32(255, 120, 100, 245) : IM_COL32(255, 200, 60, 240), fitText(mechTitle(t, buf), std::ceil(r.w - 16 * u), fs));
	std::snprintf(buf, sizeof buf, "%s  RANGE %.0f m", locked ? "LOCKED" : "RETICLE", meters);
	text(ImVec2(r.x + 8.0f * u, r.y + 4.0f * u + fs + 2.0f * u), IM_COL32(220, 235, 225, 240), buf);
	const BattleMech* bm = dynamic_cast<BattleMech*>(t);
	if (!bm) return;
	const float top = r.y + 2.0f * fs + 12.0f * u, h = r.h - (top - r.y) - fs - 5 * u, w = r.w * 0.5f - 14.0f * u;
	MechIcon* ic = iconFor(s_tgtIcon, const_cast<BattleMech*>(bm));
	drawDoll(dl, {r.x + 8.0f * u, top, w, h}, ic, false);
	drawDoll(dl, {r.x + r.w * 0.5f + 6.0f * u, top, w, h}, ic, true);
	text(ImVec2(r.x + 8 * u + (w - hudWidth("FRONT", fs)) / 2, r.y + r.h - fs - 3.0f * u), IM_COL32(180, 200, 185, 220), "FRONT");
	text(ImVec2(r.x + r.w * 0.5f + 6 * u + (w - hudWidth("REAR", fs)) / 2, r.y + r.h - fs - 3.0f * u), IM_COL32(180, 200, 185, 220), "REAR");
}

// Bottom-left own-mech panel: the name above, then the same front and rear dolls as the target panel.
void drawOwnPanel(ImDrawList* dl, const HudLayout& L, const BattleMech* m, float fs, ImU32 shadow) {
	const HudRect& r = L.ownDoll;
	const float u = L.u;
	dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), IM_COL32(0, 0, 0, 120));
	auto text = [&](ImVec2 p, ImU32 c, std::string_view s) { if (s.empty()) return; dl->AddText(ImGui::GetFont(), fs, ImVec2(p.x + 1, p.y + 1), shadow, s.data(), s.data() + s.size()); dl->AddText(ImGui::GetFont(), fs, p, c, s.data(), s.data() + s.size()); };
	char buf[128];
	text(ImVec2(r.x + 8.0f * u, r.y + 4.0f * u), IM_COL32(150, 255, 170, 240), fitText(mechTitle(const_cast<BattleMech*>(m), buf), std::ceil(r.w - 16 * u), fs));
	const float top = r.y + fs + 12.0f * u, h = r.h - (top - r.y) - fs - 5 * u, w = r.w * 0.5f - 14.0f * u;
	MechIcon* ic = iconFor(s_ownIcon, const_cast<BattleMech*>(m));
	drawDoll(dl, {r.x + 8.0f * u, top, w, h}, ic, false);
	drawDoll(dl, {r.x + r.w * 0.5f + 6.0f * u, top, w, h}, ic, true);
	text(ImVec2(r.x + 8 * u + (w - hudWidth("FRONT", fs)) / 2, r.y + r.h - fs - 3.0f * u), IM_COL32(180, 200, 185, 220), "FRONT");
	text(ImVec2(r.x + r.w * 0.5f + 6 * u + (w - hudWidth("REAR", fs)) / 2, r.y + r.h - fs - 3.0f * u), IM_COL32(180, 200, 185, 220), "REAR");
}

mc2::iff::Relation pilotRelation(const GameObjectPtr& o) {
	if (!o || !Team::home) return mc2::iff::Relation::Neutral;
	TeamPtr t = o->getTeam();
	if (!t) return mc2::iff::Relation::Neutral;
	if (t->getId() == Team::home->getId())
		return (Commander::home && o->getCommanderId() == Commander::home->getId()) ? mc2::iff::Relation::Own : mc2::iff::Relation::Ally;
	if (t->isNeutral(Team::home)) return mc2::iff::Relation::Neutral;
	return t->isEnemy(Team::home) ? mc2::iff::Relation::Enemy : mc2::iff::Relation::Ally;
}

void drawPilotCue(ImDrawList* dl, mc2::iff::Relation rel, float cx, float cy, float half, ImU32 color, float thick) {
	mc2::iff::Segment seg[4];
	const int n = mc2::iff::cueSegments(mc2::iff::cueFor(rel), cx, cy, half, seg);
	for (int i = 0; i < n; ++i)
		dl->AddLine(ImVec2(seg[i].x0, seg[i].y0), ImVec2(seg[i].x1, seg[i].y1), color, thick);
}

// Top-centre compass strip: heading ticks (every 15 deg, a letter on the cardinals; +y is north, +x east) over +-90 degrees of the torso heading,
// a marker for the locked target (red, larger), and one for each other mover within the strip (enemies red, friendlies green).
void drawCompass(ImDrawList* dl, const HudLayout& L, BattleMech* me, glm::vec2 heading, GameObjectPtr lock, float fs, ImU32 shadow) {
	const HudRect& r = L.compass;
	const float u = L.u, span = 90.0f;
	dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), IM_COL32(0, 0, 0, 110));
	const float hdg = std::atan2(heading.x, heading.y) * 57.29577951f;   // degrees clockwise from north
	auto text = [&](ImVec2 p, ImU32 c, std::string_view s) { if (s.empty()) return; dl->AddText(ImGui::GetFont(), fs, ImVec2(p.x + 1, p.y + 1), shadow, s.data(), s.data() + s.size()); dl->AddText(ImGui::GetFont(), fs, p, c, s.data(), s.data() + s.size()); };
	for (int ang = 0; ang < 360; ang += 15) {
		float rel = static_cast<float>(ang) - hdg, fx = 0.0f;
		while (rel > 180.0f) rel -= 360.0f;
		while (rel < -180.0f) rel += 360.0f;
		if (!compassX(rel, span, fx)) continue;
		const float x = r.x + fx * r.w;
		const bool card = ang % 90 == 0, mid = ang % 45 == 0;
		dl->AddLine(ImVec2(x, r.y + r.h), ImVec2(x, r.y + r.h - (card ? 14.0f : mid ? 10.0f : 6.0f) * u), IM_COL32(190, 225, 200, 220), 1.5f * u);
		if (card) { const char* nm = ang == 0 ? "N" : ang == 90 ? "E" : ang == 180 ? "S" : "W"; const float lw = ImGui::GetFont()->CalcTextSizeA(fs, 1e6f, 0, nm).x; text(ImVec2(std::clamp(x - lw * 0.5f, r.x + 3.0f * u, r.x + r.w - lw - 3.0f * u), r.y + 2.0f * u), IM_COL32(255, 255, 255, 245), nm); }   // kept inside the bar so the ends do not cut E and W
	}
	dl->AddTriangleFilled(ImVec2(r.x + r.w * 0.5f - 5.0f * u, r.y - 11.0f * u), ImVec2(r.x + r.w * 0.5f + 5.0f * u, r.y - 11.0f * u), ImVec2(r.x + r.w * 0.5f, r.y - 1.0f * u), IM_COL32(255, 255, 255, 230));   // above the strip: its tip never reaches a cardinal letter
	const glm::vec3 mp = me->getPosition();
	if (const auto* pin = mc2::render_view::hud().fieldFocus()) {
		const glm::vec2 delta(pin->position - mp);
		const float angle = relBearingDeg(delta.x, delta.y, heading.x, heading.y);
		const float fx = std::clamp(angle / span, -1.0f, 1.0f);
		const float x = r.x + r.w * (0.5f + 0.5f * fx);
		const ImU32 gold = IM_COL32(255, 225, 60, 255);
		dl->AddCircleFilled(ImVec2(x, r.y + r.h), 4 * u, gold);
		const auto left = angle < -span ? "< " : "";
		const auto tail = std::format("  {:.0f} m{}", glm::length(delta) / worldUnitsPerMeter, angle > span ? " >" : "");
		const auto name = fitText(pin->description, r.w - hudWidth(left, fs) - hudWidth(tail, fs) - 8 * u, fs);
		const auto label = std::format("{}{}{}", left, name, tail);
		text({r.x + (r.w - hudWidth(label, fs)) / 2, r.y + r.h + 5 * u}, gold, label);
	}
	for (long i = 0, n = ObjectManager->getNumMovers(); i < n; ++i) {
		MoverPtr o = ObjectManager->getMover(i);
		if (!o || o == me || o->isDestroyed() || o->sensorHiddenByScript()) continue;
		if (o->isEnemy(me->getTeam()) && !o->contactView.blip) continue;   // an undetected enemy has no marker
		float fx = 0.0f;
		if (!compassX(relBearingDeg(o->getPosition().x - mp.x, o->getPosition().y - mp.y, heading.x, heading.y), span, fx)) continue;
		const bool foe = o->isEnemy(me->getTeam()), locked = (o == lock);
		const float x = r.x + fx * r.w, s = (locked ? 8.0f : 5.0f) * u, y = r.y + r.h - 4.0f * u;
		const ImU32 c = locked ? IM_COL32(255, 70, 60, 255) : foe ? IM_COL32(235, 110, 90, 230) : IM_COL32(110, 220, 130, 230);
		// with the shapes on, an enemy is the diamond alone and a friend the triangle alone, so the two really differ
		if (!(mc2::options::current().iffShapes && foe))
			dl->AddTriangleFilled(ImVec2(x - s, y - 2.0f * s), ImVec2(x + s, y - 2.0f * s), ImVec2(x, y), c);
		if (mc2::options::current().iffShapes) drawPilotCue(dl, pilotRelation(o), x, y - s, s, c, 1.5f * u);
	}
}

void drawPilotRadarCues(ImDrawList* dl, float x, float y, float size, const glm::vec3& centre, glm::vec2 heading, float rangeMeters) {
	const float R = rangeMeters * worldUnitsPerMeter;
	if (R <= 0.0f || size <= 0.0f) return;
	const glm::vec2 fwd = heading, rgt(heading.y, -heading.x);
	const ImVec2 mid(x + size * 0.5f, y + size * 0.5f);
	const float reach = size * 0.5f, sFull = size * 0.025f + 1.5f;
	dl->PushClipRect(ImVec2(x, y), ImVec2(x + size, y + size), true);
	// three passes: enemies (smaller), then friends, then the player's own mark on top so nothing hides it
	for (int pass = 0; pass < 3 && ObjectManager && Team::home; ++pass)
		for (long i = 0, n = ObjectManager->getNumMovers(); i < n; ++i) {
			MoverPtr m = ObjectManager->getMover(i);
			if (!m || m->sensorHiddenByScript() || !liveContact(m->isDestroyed(), m->isDisabled())) continue;
			const bool ours = m->getTeamId() == Team::home->id;
			if (!ours && !m->contactView.blip) continue;
			const bool self = m == g.mech;
			if ((self ? 2 : ours ? 1 : 0) != pass) continue;
			const float s = (ours ? sFull : sFull * 0.65f);
			const float dx = m->getPosition().x - centre.x, dy = m->getPosition().y - centre.y;
			const float lx = dx * rgt.x + dy * rgt.y, ly = dx * fwd.x + dy * fwd.y;
			if (std::fabs(lx) > R || std::fabs(ly) > R) continue;
			const ImVec2 p(mid.x + lx / R * reach, mid.y - ly / R * reach);
			const ImU32 c = ours ? IM_COL32(90, 240, 120, 255) : IM_COL32(255, 60, 50, 255);
			drawPilotCue(dl, pilotRelation(m), p.x, p.y, s, c, 1.5f * size / 190.0f);
		}
	dl->PopClipRect();
}

// The text cut with "..." so that it is at most maxW wide; text() takes a view, so the result lives in a small ring of strings.
std::string_view fitText(std::string_view s, float maxW, float fs) {
	static std::string ring[8];
	static unsigned next = 0;
	std::string& out = ring[next++ & 7];
	out = s;
	if (hudWidth(out, fs) <= maxW) return out;
	const float room = maxW - hudWidth("...", fs);
	if (room < 0) return {};
	const char* end = nullptr;
	ImGui::GetFont()->CalcTextSizeA(fs, room, 0, out.c_str(), nullptr, &end);
	out.resize(end - out.c_str());
	while (!out.empty() && out.back() == ' ') out.pop_back();
	out += "...";
	return out;
}

// Top-left lance roster: one row per mech of the player's team: possession mark, mech name, pilot, a health bar, and a state tag.
int drawRoster(ImDrawList* dl, const HudLayout& L, const BattleMech* me, float fs, ImU32 shadow) {
	const HudRect& r = L.roster;
	const float u = L.u, rowH = fs + 6.0f * u;
	auto text = [&](ImVec2 p, ImU32 c, std::string_view s) { if (s.empty()) return; dl->AddText(ImGui::GetFont(), fs, ImVec2(p.x + 1, p.y + 1), shadow, s.data(), s.data() + s.size()); dl->AddText(ImGui::GetFont(), fs, p, c, s.data(), s.data() + s.size()); };
	auto status = [&](BattleMech* m) {
		const auto pl = m->getPilot();
		if (m->isDestroyed()) return "DEAD";
		if (pl && pl->hasEjected()) return "EJECTED";
		if (m->isDisabled()) return "DOWN";
		MechCand mc; mc.own = Commander::home && m->getCommanderId() == Commander::home->getId() && pl; mc.alive = true; mc.disabled = false;   // the order skips another commander's mech
		return (m != me && takesLanceOrder(mc)) ? lanceOrderTag(g.lanceMode) : "";
	};
	float nameW = 0, pilotW = 0, tagW = 0;
	int count = 0;
	for (int i = 0; i < ObjectManager->numMechs && count < 8; ++i) {
		BattleMech* m = ObjectManager->getMech(i);
		if (!m || !Team::home || m->getTeamId() != Team::home->getId()) continue;
		MechWarriorPtr p0 = m->getPilot();
		nameW = std::max(nameW, ImGui::GetFont()->CalcTextSizeA(fs, 1e6f, 0, (std::string("> ") + (m->getVariantName() ? m->getVariantName() : "MECH")).c_str()).x);
		pilotW = std::max(pilotW, ImGui::GetFont()->CalcTextSizeA(fs, 1e6f, 0, p0 && p0->getName() ? p0->getName() : "").x);
		tagW = std::max(tagW, hudWidth(status(m), fs));
		++count;
	}
	if (tagW > 0) tagW += 6 * u;
	const float iconH = rowH - 2 * u, iconW = iconH * (32.0f / 38.0f);
	const float tx = r.x + iconW + 10 * u, gapW = 12 * u, bw = 60 * u;
	const float room = std::max(0.0f, L.compass.x - tx - 2 * gapW - bw - tagW - 18 * u);
	pilotW = std::min(pilotW, std::max(0.4f * room, room - nameW));
	nameW = std::min(nameW, room - pilotW);
	const float pilotX = tx + nameW + gapW, bx = pilotX + pilotW + gapW;
	int row = 0;
	for (int i = 0; i < ObjectManager->numMechs && row < 8; ++i) {
		BattleMech* m = ObjectManager->getMech(i);
		if (!m || !Team::home || m->getTeamId() != Team::home->getId()) continue;
		const float y = r.y + u + row * rowH;
		float cur = 0.0f, mx = 0.0f;
		for (int a = 0; a < NUM_MECH_ARMOR_LOCATIONS; ++a) { cur += m->armor[a].curArmor; mx += static_cast<float>(m->armor[a].maxArmor); }
		for (int b = 0; b < NUM_BODY_LOCATIONS; ++b) { cur += m->body[b].curInternalStructure; mx += static_cast<float>(m->body[b].maxInternalStructure); }
		const float hf = mx > 0.0f ? std::clamp(cur / mx, 0.0f, 1.0f) : 0.0f;
		MechWarriorPtr pl = m->getPilot();
		const bool ejected = pl && pl->hasEjected(), dead = m->isDestroyed();
		const ImU32 tc = (dead || ejected) ? IM_COL32(150, 90, 90, 230) : (m == me) ? IM_COL32(150, 255, 170, 245) : IM_COL32(220, 235, 225, 235);
		const char* st = status(m);
		dl->AddRectFilled({r.x, y - u}, {bx + bw + tagW + 6 * u, y + rowH - 3 * u}, IM_COL32(0, 0, 0, 105));
		drawDoll(dl, {r.x + 2 * u, y - u, iconW, iconH}, iconFor(s_rosterIcon[row], m), false);
		const auto name = std::string(m == me ? "> " : "  ") + (m->getVariantName() ? m->getVariantName() : "MECH");
		text({tx, y}, tc, fitText(name, nameW, fs));
		text({pilotX, y}, tc, fitText(pl && pl->getName() ? pl->getName() : "", pilotW, fs));
		dl->AddRectFilled(ImVec2(bx, y + 4.0f * u), ImVec2(bx + bw, y + rowH - 7.0f * u), IM_COL32(0, 0, 0, 170));
		dl->AddRectFilled(ImVec2(bx, y + 4.0f * u), ImVec2(bx + bw * hf, y + rowH - 7.0f * u), hf > 0.6f ? IM_COL32(90, 215, 120, 230) : hf > 0.3f ? IM_COL32(240, 170, 50, 230) : IM_COL32(235, 55, 45, 230));
		text(ImVec2(bx + bw + 6.0f * u, y), IM_COL32(255, 120, 100, 235), st);
		++row;
	}
	return row;
}

}  // namespace

float actualMps(BattleMech* m, float dt);

std::optional<float> firingRangeM(const GameObject* m) { return m && m == g.mech ? g.firingRangeM : std::nullopt; }
bool muzzleBlocked(glm::vec3 muzzle, GameObject* target, const glm::vec3* point) {
	// A direct-fire tracking missile can have a key lock without a fixed
	// sight point. Check its launch path without freezing the tracked bolt.
	glm::vec3 end;
	if (point) end = *point;
	else if (target && target->isMover()) end = aimCentre(target);
	else if (target) {
		const auto volume = structureVolume(target);
		end = {volume.centre[0], volume.centre[1], volume.centre[2]};
	} else return false;
	const auto from = metres(muzzle), to = metres(end);
	const bool blocked = camera::surfaceBlocks(from, to, surfaceDistance);
	if (traceTrigger())
		mc2::fmt::print_out("[PILOT v1] tick={} event=muzzle from_m={:.3f},{:.3f},{:.3f} to_m={:.3f},{:.3f},{:.3f} elevation={:.3f} blocked={}\n",
			g.tick, from.x, from.y, from.z, to.x, to.y, to.z, camera::shotElevation(from, to), blocked);
	return blocked;
}
Surface surfaceAt(glm::vec3 point) {
	return impactSurface(point.z, land->getTerrainElevation(point), Terrain::waterElevation,
		0.02f * worldUnitsPerMeter);
}
int forcedSection() { return g.section; }
bool pilotOnly() { return mc2::rules::current().pilotOnly && !mc2::net::active(); }
unsigned long onlySeatWatchId() { return pilotOnly() ? g.onlySeatWid : 0; }
void setLoadedSeat(unsigned long wid) { s_loadedSeatWid = wid; g.onlySeatPart = -1; g.onlySeatWid = 0; }   // a load starts the seat again from what its save names
bool ordersLocked() { return pilotOnly() && !g.onlyNone; }
bool requested() { return mc2::gate::get<"MC2_PILOT_MODE">() || mc2::options::current().pilotMode || pilotOnly(); }
bool enabled() { return pilotAvailable(requested(), mc2::net::active()); }

// F8 in a network match: pilot mode is off there, so say so for a few seconds and change nothing.
static bool s_netNoticePrevKey = false;
static std::chrono::steady_clock::time_point s_netNoticeUntil{};
bool isPossessed(const BattleMech* m) { return m && m == g.mech; }
bool pilotDrives(const BattleMech* m) { return pilotDrives(isPossessed(m), g.view != View::Tactical); }
// The possessed mech translates along the torso's ground heading (the camera's), not the legs': W goes where the view looks. Same Rotate() the legs vector uses.
glm::vec3 moveVector(const BattleMech* m) {
	glm::vec3 v(0.0f, -1.0f, 0.0f);
	Rotate(v, -moveYawDeg(m->rotation, m->torsoRotation, g.moveLean, g.moveByMouse));
	return v;
}
bool holdsBrake(const BattleMech* m) { return !isPossessed(m) || g.blocked || (g.state.throttle == 0.0f && g.cur.held.turn == 0.0f && !g.turnedLegs); }   // no path steps: the stock brake would pull a walking pilot mech back to stand every tick
static bool s_menuOpen = false;
static mc2::pilot::mouse::Tracker s_mouse;   // the pointer baseline: dropped whenever it means nothing (menu, focus, tactical)
void setMenuOpen(bool open) { s_menuOpen = open; if (open) gos::gamepad::setRumbleAllowedByGame(false); }   // the menu silences the pad at once, not at the next pilot step
bool menuOpen() { return s_menuOpen; }
// Trace only: where the pointer is in the menu / confirm dialog and which button it is over (the scripted-click proof reads these).
void noteMenuPointer(std::string_view what, float mx, float my, int hit, float x0, float y0, float x1, float y1) {
	static int s_lastHit = -99, s_lastBx = -1, s_lastBy = -1;
	const int bx = static_cast<int>(mx) / 8, by = static_cast<int>(my) / 8;
	if (hit == s_lastHit && bx == s_lastBx && by == s_lastBy) return;
	s_lastHit = hit; s_lastBx = bx; s_lastBy = by;
	mc2::fmt::print_out("[PILOT v1] tick={} event=menu_pointer what={} x={:.0f} y={:.0f} hit={} rect={:.0f},{:.0f},{:.0f},{:.0f}\n", g.tick, what, mx, my, hit, x0, y0, x1, y1);
}
bool commandKeyPasses(bool isPause) { return ordersLocked() ? isPause : commandKeyPassesInPilotView(g.view == View::Tactical || !g.mech, s_menuOpen, isPause); }
bool hidesGui() { return pilotOwnsScreen(g.mech != nullptr, g.view != View::Tactical && enabled(), s_menuOpen); }
static bool g_foliageFadeOn = true;
void setFoliageFade(bool on) { g_foliageFadeOn = on; }
void noteBolt(const GameObject* owner, float mx, float my, float mz, float tx, float ty, float tz) {
	if (!g.mech || owner != static_cast<const GameObject*>(g.mech)) return;
	const float w = worldUnitsPerMeter;
	const glm::vec3 mp = g.mech->getPosition();
	const glm::vec3 end(tx, ty, tz);
	mc2::fmt::print_out("[PILOT v1] tick={} event=bolt muzzle_m={:.1f},{:.1f},{:.1f} end_m={:.1f},{:.1f},{:.1f} aim_m={:.1f},{:.1f},{:.1f} end_vs_aim_m={:.2f} pitch={:.1f}\n", g.tick,
		(mx - mp.x) / w, (my - mp.y) / w, (mz - mp.z) / w, (tx - mp.x) / w, (ty - mp.y) / w, (tz - mp.z) / w,
		(g.aimPoint.x - mp.x) / w, (g.aimPoint.y - mp.y) / w, (g.aimPoint.z - mp.z) / w, glm::length(end - g.aimPoint) / w, g.state.aimPitchDeg);
}
void noteStockMouseDropped() { static long s_n = 0; mc2::fmt::print_out("[PILOT v1] event=stock_mouse_dropped n={} tick={}\n", ++s_n, g.tick); }
bool stockMouseReaches() { return stockMouseReachesGui(hidesGui()); }
bool possessing() { return g.mech && enabled(); }
// The frame's live-read decision, taken by the overlap hook on Main before the kick (no tick in flight) and honoured by drawHud:
// a tick that possesses a mech while this frame records cannot make this frame's HUD read it (the HUD comes one frame later).
static bool s_hudLive = true;            // true until the first hook call: a frame without the hook draws serially
static bool s_noMechBanner = false;      // presentation copy of noMechUntil > tick, taken in sampleFrameInput (Main, tick joined)
static bool s_pilotHint = false;         // presentation copy: "Pilot mode on" hint window (mission start / after leaving pilot mode)
static long s_hudTick = 0;               // g.tick snapshot taken with the latch (Main, no tick in flight): the HUD side never reads g.tick itself
// The one per-frame snapshot of worker-owned pilot state that draw reads (Main, before the kick, no tick in flight): the HUD and renderView never read
// g.mech / g.view / g.tick / g.relMech themselves, so a tick that possesses, releases or cycles the view mid-draw cannot reach them.
// updateFrontEnd publishes the camera before zero or more ticks run. Project
// that same tick's hit in drawHud, even if a turn or jump advanced meanwhile.
// Main only. Never dereference a saved target pointer after the tick.
struct FrameSight {
	const BattleMech* mech = nullptr;
	View view = View::Tactical;
	bool hideBody = false, aimValid = false;
	const char* fireWarning = nullptr;
	float directMeters = 0.f;
	glm::vec3 point{};
	float pitchDeg = 0, yawDeg = 0, pitchNorm = 0, aimMeters = 0;
	unsigned long targetId = 0;
	const GameObject* target = nullptr;
	GameObjectPtr aimTarget() const {
		if (target == g.aimTarget) return g.aimTarget;
		return targetId && ObjectManager ? ObjectManager->getByWatchID(targetId) : nullptr;
	}
};
static FrameSight s_frame;
static bool s_snapTaken = false;
static const BattleMech* s_hudMech = nullptr;          // g.mech at the snapshot
static const BattleMech* s_cockpitBodyMech = nullptr;  // the mech whose own body the cockpit view culls (null in every other view)
bool drawReadsLiveSim() {
	s_snapTaken = true;
	s_hudTick = g.tick;
	s_hudMech = g.mech;
	s_cockpitBodyMech = s_frame.hideBody ? s_frame.mech : nullptr;
	s_hudLive = hudReadsLiveSim(enabled(), g.mech != nullptr, releaseTracked(g.relMech != nullptr, g.relTicks));
	return s_hudLive;
}
bool hudLatchedLive() { return hudAssertsQuiescent(enabled(), s_hudLive); }
View view() { return g.view; }
bool hidesOwnBody(const BattleMech* m) { return ownBodyHiddenFromSnapshot(s_snapTaken, s_cockpitBodyMech, m, !s_snapTaken && isPossessed(m) && possessing() && (g.view == View::Cockpit || (g.view == View::Chase && g.insideBody))); }   // render side (renderView): the snapshot, not g.mech / g.view
std::optional<CockpitLens> cockpitLens() {
	if (!possessing() || g.view != View::Cockpit) return std::nullopt;
	constexpr float nearCm = 10.0f;
	return cockpitLensFor(nearCm, camera::kCockpitFovDeg, worldUnitsPerMeter);
}
unsigned long maskDrawFlags(const BattleMech* m, unsigned long f) { return (isPossessed(m) && hidesGui()) ? (f & ~0x07ul) : f; }   // DRAW_BARS | DRAW_TEXT | DRAW_BRACKETS (mclib/appear.h)

// The session holds raw object pointers across frames. A new mission, a load, or a removed mech leaves them dangling, so every entry point
// first drops them when the mech is no longer in the object manager's list or the mission clock went backwards (a new mission started).
// The tick entry points read the live clock; the presentation ones (Main) read the extracted one, each against its own last sample.
// WHY two entry points and no flag: the presentation one (sampleFrameInput, updateCamera, drawHud) must never name the live
// `scenarioTime`, and scripts/check-render-live-sim-globals.py scans it to keep it so. sampleFrameInput and updateCamera run in
// Mission::update after the previous tick was joined (gameosmain: joinTail / waitWorker), so no tick is in flight there
// (asserted below); drawHud runs inside draw_screen, which a tick overlaps under the early kick (ENGINE-ARCH-01.8), and
// the overlap hook drawReadsLiveSim defers that kick while pilot mode is on.
void validateSessionAt(float now, bool presentation) {
	static float s_lastSimTime = 0.0f, s_lastPresentTime = 0.0f;
	float& s_lastTime = presentation ? s_lastPresentTime : s_lastSimTime;
	bool inList = false;
	const bool relInList = [&] {
		if (!g.relMech) return true;
		for (int i = 0; ObjectManager && i < ObjectManager->numMechs; ++i) if (ObjectManager->getMech(i) == g.relMech) return true;
		return false;
	}();
	if (g.mech) for (int i = 0; ObjectManager && i < ObjectManager->numMechs; ++i) if (ObjectManager->getMech(i) == g.mech) { inList = true; break; }
	const bool stale = sessionStale(g.mech != nullptr, inList, now, s_lastTime) || !relInList;
	s_lastTime = now;
	if (!stale) return;
	mc2::fmt::print_out("[PILOT v1] tick={} event=session_reset pilot_only={}\n", g.tick, pilotOnly() ? 1 : 0);
	const long keepTick = g.tick;
	dropIcon(s_ownIcon); dropIcon(s_tgtIcon); for (DollIcon& ri : s_rosterIcon) dropIcon(ri);
	g = Session{};
	g.tick = keepTick;
	s_tacticalCam = {};
}
void validateSessionSim() { validateSessionAt(scenarioTime, false); }
void validateSessionPresentation() { validateSessionAt(mc2::render_view::clock().scenarioTime, true); }

void sampleFrameInput() {
	mc2::overlap::assertSimQuiescent("pilot::sampleFrameInput");   // Main, logic phase: the input accumulators and the session are the tick's, and no tick may be reading them
	validateSessionPresentation();
	if (userInput && mc2::net::active() && requested()) {
		const bool f8 = userInput->getKeyDown(KEY_F8);
		if (f8 && !s_netNoticePrevKey) s_netNoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(4);
		s_netNoticePrevKey = f8;
	} else s_netNoticePrevKey = false;
	s_noMechBanner = g.noMechUntil > g.tick;
	const float hintNow = mc2::render_view::clock().scenarioTime;
	s_pilotHint = enabled() && !mc2::render_view::hud().ended && !g.mech && loadingDoorsOpen() &&
		(hintNow < 8.0f || (g.hintFromTime > -900.0f && hintNow >= g.hintFromTime && hintNow < g.hintFromTime + 8.0f));
	if (!enabled() || !userInput) return;
	if (s_menuOpen) { g.mouseAccX = g.mouseAccY = 0.0f; s_mouse.step(false, 0.0f, 0.0f); return; }   // the in-mission menu owns keys and mouse: no steering, no fire
	{   // frame cost per view: wall time between render frames, averaged over 120-frame windows
		static auto s_prev = std::chrono::steady_clock::now();
		static int s_key = -2, s_n = 0;
		static double s_sum = 0.0, s_max = 0.0;
		const auto now = std::chrono::steady_clock::now();
		const double ms = std::chrono::duration<double, std::milli>(now - s_prev).count();
		s_prev = now;
		const int key = g.mech ? static_cast<int>(g.view) : -1;
		static const bool s_fplod = mc2_diag::tagRequested("FPLOD");
		if (key != s_key) { s_key = key; s_n = 0; s_sum = s_max = 0.0; if (s_fplod) (void)mc2::lodpop::census().take(); }
		else if (++s_n > 10) {
			if (s_n == 11 && s_fplod) (void)mc2::lodpop::census().take();   // window = the 120 measured frames only
			s_sum += ms; s_max = std::max(s_max, ms);
			if (s_n == 130) {
				const char* viewName = key < 0 ? "tactical-unpossessed" : key == 0 ? "tactical-possessed" : key == 1 ? "chase" : "cockpit";
				mc2::fmt::print_out("[PILOT v1] event=perf view={} frames=120 avg_ms={:.2f} max_ms={:.2f}\n", viewName, s_sum / 120.0, s_max);
				if (s_fplod) {   // ENGINE-ARCH-02.5: LOD swaps near the eye over the same 120 frames (mclib/lod_pop_census.h)
					const mc2::lodpop::Window w = mc2::lodpop::census().take();
					mc2::fmt::print_out("[FPLOD v1] view={} frames=120 near_m=50 bldg_near={} tree_near={} mech_near={} bldg_all={} tree_all={} mech_all={}\n",
						viewName, w.closeToEye[0], w.closeToEye[1], w.closeToEye[2], w.all[0], w.all[1], w.all[2]);
				}
				s_n = 10; s_sum = s_max = 0.0;
			}
		}
	}
	const bool toggleKey = userInput->getKeyDown(KEY_F8);
	const bool viewKey = userInput->getKeyDown(KEY_F7);
	if (toggleKey && !g.prevToggleKey && f8Possesses(userInput->shift(), true) && !ordersLocked()) g.wantToggle = true;   // Shift+F8 is the weapon range rings (mechcmd2_frame.cpp); prevToggleKey stays the raw key so letting go of Shift first does not possess
	if (viewKey && !g.prevViewKey) g.wantView = true;
	if (pilotOnly() && !g.mech && eye && !eye->inMovieMode && !Mission::terminationCounterStarted) {   // at the start (after the opening film) and after a load: take the seat
		g.onlyNone = !pickOnlyMech() && !g.onlySeatWid;
		if (!g.onlyNone) g.wantToggle = true;
	}
	{   // Tab / Shift+Tab: the next / previous own mech, only while a pilot view owns the keyboard
		static bool s_tabPrev = false;
		const bool tabNow = userInput->getKeyDown(KEY_TAB);
		if (tabNow && !s_tabPrev && !ordersLocked() && g.mech && g.view != View::Tactical) g.wantSwitch = userInput->shift() ? -1 : 1;
		s_tabPrev = tabNow;
	}
	g.prevToggleKey = toggleKey;
	g.prevViewKey = viewKey;

	MoveKeys mk;
	mk.w = userInput->getKeyDown(KEY_W); mk.a = userInput->getKeyDown(KEY_A); mk.s = userInput->getKeyDown(KEY_S);
	mk.d = userInput->getKeyDown(KEY_D); mk.x = userInput->getKeyDown(KEY_X) || userInput->getKeyDown(KEY_BACK);   // Backspace is a second full-stop key (journaled with X)
	mk.shift = userInput->shift();
	if (g.mech && g.view == View::Chase) {
		g.pendingWheel = camera::accumulateWheel(g.pendingWheel, userInput->getMouseWheelDelta());
	}
	Input in = inputFromMoveKeys(mk);
	in.twistKey = axis(userInput->getKeyDown(KEY_Q), userInput->getKeyDown(KEY_E));
	// Mouse: RELATIVE movement since the last frame, accumulated until a sim tick consumes it (a pointer parked at an edge, or one
	// that never moved, must not read as a held twist). Right = twist right, up = aim up.
	const float nx = userInput->normMouseX(), ny = userInput->normMouseY();
	const bool pilotView = g.mech && g.view != View::Tactical;
	const auto md = s_mouse.step(pilotView && !gos_WindowUnfocused() && !s_menuOpen && !(mission && mission->missionInterface && mission->missionInterface->isPaused()), nx, ny);   // focus, menu, pause, tactical: the baseline is dropped
	g.mouseAccX += md.dx; g.mouseAccY += md.dy;
	gos::gamepad::setRumbleAllowedByGame(pilotView && !s_menuOpen && !Mission::terminationCounterStarted && !mc2::render_view::hud().ended && !(mission && mission->missionInterface && mission->missionInterface->isPaused()));   // quiet in the menu, on pause, on the results and off the pilot views
	// The pad feeds relative deltas only. The absolute pointer above never sees them.
	if (pilotView)
		gos::gamepad::frameInput().addPilotAim(g.mouseAccX, g.mouseAccY);
	if (pilotView && (std::fabs(nx - 0.5f) > 0.25f || std::fabs(ny - 0.5f) > 0.25f)) {   // the pointer is hidden and only its travel counts: bring it back to the middle before it parks at a window edge
		userInput->setMousePos(0.5f * userInput->logicalW(), 0.5f * userInput->logicalH());   // a no-op under automation (cursor control suppressed)
		s_mouse.recentred(!gos_CursorCaptureForbidden(graphics::getSDLWindow(), nullptr));   // the condition gos_SetMousePosition itself returns early on
	}
	// Weapon groups: LMB / RMB / MMB, mirrored on N / V / B for scripted runs (Space is the jump key); F is the alpha strike.
	if (userInput->getMouseLeftButtonState() == MC2_MOUSE_DOWN || userInput->getKeyDown(KEY_N)) in.fireGroups |= 1;
	if (userInput->getMouseRightButtonState() == MC2_MOUSE_DOWN || userInput->getKeyDown(KEY_V)) in.fireGroups |= 2;
	if (userInput->getKeyDown(KEY_MMOUSE) || userInput->getKeyDown(KEY_B)) in.fireGroups |= 4;
	if (userInput->getKeyDown(KEY_G)) in.fireGroups |= 8;
	in.alpha = userInput->getKeyDown(KEY_F);
	{   // Weapon-list edits (edge-triggered, OR-ed until a sim tick consumes them): [ ] move the highlight, 1-4 put the highlighted weapon in / out
		// of that group, Shift+1-4 toggle chain fire for the group, Home restores the stock grouping.
		static bool s_prev[8] = {};
		const bool now[8] = {userInput->getKeyDown(KEY_LBRACKET), userInput->getKeyDown(KEY_RBRACKET), userInput->getKeyDown(KEY_HOME),
			userInput->getKeyDown(KEY_1), userInput->getKeyDown(KEY_2), userInput->getKeyDown(KEY_3), userInput->getKeyDown(KEY_4), false};
		const bool shift = userInput->shift();
		if (now[0] && !s_prev[0]) g.pendingOps |= kOpHighlightPrev;
		if (now[1] && !s_prev[1]) g.pendingOps |= kOpHighlightNext;
		if (now[2] && !s_prev[2]) g.pendingOps |= kOpResetDefaults;
		for (int q = 0; q < kNumGroups; ++q)
			if (now[3 + q] && !s_prev[3 + q]) g.pendingOps |= shift ? opToggleChain(q) : opToggleMember(q);
		for (int i = 0; i < 8; ++i) s_prev[i] = now[i];
		// Numpad 0-9 set the throttle (the last press of the tick wins).
		if (userInput->getKeyDown(KEY_C)) g.pendingOps |= kOpCenterTorso; else g.pendingOps &= ~kOpCenterTorso;   // held, not an edge
		static bool s_prevPad[10] = {};
		for (int n = 0; n < 10; ++n) {
			const bool d = userInput->getKeyDown(static_cast<gosEnum_KeyIndex>(KEY_NUMPAD0 + n));
			if (d && !s_prevPad[n]) g.pendingOps = (g.pendingOps & ~(0xFu << 11)) | opSetThrottle(n);
			s_prevPad[n] = d;
		}
	}
	{   // Target keys (edge-triggered, journaled with the weapon ops): T next, Shift+T previous, R nearest, Y under the reticle, U clear.
		static bool s_prevT[4] = {};
		const bool nowT[4] = {userInput->getKeyDown(KEY_T), userInput->getKeyDown(KEY_R), userInput->getKeyDown(KEY_Y), userInput->getKeyDown(KEY_U)};
		const bool shift = userInput->shift();
		if (nowT[0] && !s_prevT[0]) g.pendingOps |= shift ? kOpTargetPrev : kOpTargetNext;
		if (nowT[1] && !s_prevT[1]) g.pendingOps |= kOpTargetNearest;
		if (nowT[2] && !s_prevT[2]) g.pendingOps |= kOpTargetReticle;
		if (nowT[3] && !s_prevT[3]) g.pendingOps |= kOpTargetClear;
		static bool s_prevZ = false;
		const bool zNow = userInput->getKeyDown(KEY_Z);
		if (zNow && !s_prevZ && g.mech && g.view != View::Tactical) g.pendingOps |= kOpShoulderSwap;
		s_prevZ = zNow;
		for (int i = 0; i < 4; ++i) s_prevT[i] = nowT[i];
	}
	in.jump = userInput->getKeyDown(KEY_J) || userInput->getKeyDown(KEY_SPACE);   // Space is the jump key, J stays as an alias
	{   // Lance orders (edge-triggered, journaled with the weapon ops): F1 follow me, F2 move to the reticle point, F3 attack the lock, F4 hold, F5 free fire (pilot only).
		static bool s_prevF[5] = {};
		const bool nowF[5] = {userInput->getKeyDown(KEY_F1), userInput->getKeyDown(KEY_F2), userInput->getKeyDown(KEY_F3), userInput->getKeyDown(KEY_F4), pilotOnly() && userInput->getKeyDown(KEY_F5)};
		static const std::uint32_t kF[5] = {kOpLanceFollow, kOpLanceMove, kOpLanceAttack, kOpLanceHold, kOpLanceFree};
		for (int i = 0; i < 5; ++i) {
			if (nowF[i] && !s_prevF[i] && g.mech && g.view != View::Tactical) g.pendingOps |= kF[i];
			s_prevF[i] = nowF[i];
		}
	}
	{ static bool s_hPrev = false; const bool hNow = userInput->getKeyDown(KEY_P) || userInput->getKeyDown(KEY_H); /* P toggles the hint list, H is an alias */ if (hNow && !s_hPrev) g.hintsUntil = (g.tick < g.hintsUntil) ? 0 : g.tick + 1200; s_hPrev = hNow; }   // UI only: not sim state, not journaled
	if (const gos::joystick::State& js = gos::joystick::state(); js.present) {   // EXPERIMENTAL joystick / HOTAS: added to the keys and the mouse, through the same fields and journal
		using namespace gos::joystick;
		in.turn = clampf(in.turn + js.turn, -1.0f, 1.0f);
		in.twistKey = clampf(in.twistKey + js.twist, -1.0f, 1.0f);
		g.mouseAccY -= js.aim * 0.6f * js.dt;   // aim up = the pointer travelling up the window, 0.6 windows per second at full travel
		auto held = [&](Button b) { return (js.buttons & (1u << b)) != 0; };
		if (held(kFire1)) in.fireGroups |= 1;
		if (held(kFire2)) in.fireGroups |= 2;
		if (held(kFire3)) in.fireGroups |= 4;
		if (held(kJump)) in.jump = true;
		if (held(kStop)) in.fullStop = true;
		if (held(kReverse) && in.throttleKey == 0.0f) in.throttleKey = -1.0f;
		if (held(kCenter)) g.pendingOps |= kOpCenterTorso;
		if (js.lever >= 0.0f) g.pendingOps = (g.pendingOps & ~(0xFu << 11)) | opSetThrottle(static_cast<int>(js.lever * 9.0f + 0.5f));   // the numpad cruise, 10 steps
		static bool s_jPrev[3] = {};
		const bool jNow[3] = {held(kLock), held(kView), held(kTake)};
		if (jNow[0] && !s_jPrev[0]) g.pendingOps |= kOpTargetNext;
		if (jNow[1] && !s_jPrev[1]) g.wantView = true;
		if (jNow[2] && !s_jPrev[2] && !ordersLocked()) g.wantToggle = true;
		for (int i = 0; i < 3; ++i) s_jPrev[i] = jNow[i];
	}
	g.held = in;
}

void possess(BattleMech* m) {
	g.mech = m;
	if (pilotOnly()) { g.onlySeatPart = static_cast<int>(m->getPartId()); g.onlySeatWid = m->getWatchID(); }
	gos::joystick::rearm();   // a lever left where it stands does nothing until it moves
	g.jump.possess();   // clears only the pending press: a key still held through F8/Tab is not a new press (record and playback both end the possess tick with prev = held)
	g.possessTick = g.tick; g.hintsUntil = g.tick + 600;   // 20 s of hints
	g.sentGoal = -2;
	g.state = State{};
	g.lockId = 0; g.lockTarget = nullptr; g.mlock = MissileLock{}; g.mlockTarget = nullptr; g.lanceMode = LanceOrder::None;
	g.lastFireGroup = -1;
	loadGroups(m);
	g.blocked = false; g.stalled = 0; g.collided = false; g.pitchNorm = 0.0f;   // per-mech: the last mech's block and aim pitch must not carry over
	{   // heat and shutdown stay with the mech: a fresh mech runs cool, a mech come back to has cooled for the ticks away
		const int cap = m->heatState.capacity > 0 ? m->heatState.capacity : mc2::heat::capacityMilli(30, 0);
		const auto* package = m->chassisStem.empty() ? packageChassisByTypeNum(m->getTypeHandle()) : packageChassisByStem(m->chassisStem);
		g.sinkPercent = package ? package->pilotSinkPercent : 100;
		const auto it = g.savedHeat.find(m->getPartId());
		HeatSlot h;
		if (it != g.savedHeat.end()) h = heatAfterAway(it->second, g.tick, cap - cooledHeat(m, cap, cap), cap);
		g.heatMilli = h.heatMilli; g.shutdown = h.shutdown;
	}
	g.previousArm = -1.0f;
	g.jumpHeight = {};
	{ const int pc = g.cur.camera ? g.cur.camera - 1 : std::clamp(mc2::options::current().pilotCamera, 0, 2); g.view = pc == 2 ? View::Cockpit : View::Chase; g.shoulder = pc == 1; g.shoulderSide = 1.0f; }   // the option picks the first view
	logHuts();
	logLanceOrders("possess", m);
	mc2::fmt::print_out("[PILOT v1] tick={} event=possess early={} part={} jets={} canRun={} maxMps={:.2f} walkMps={:.2f} runMps={:.2f} wupm={:.2f}\n", g.tick, (mc2::overlap::onSimWorker() && !s_hudLive) ? 1 : 0, m->getPartId(), m->canJump() ? 1 : 0, m->canRun() ? 1 : 0, m->calcMaxSpeed(),
		m->getAppearance() ? m->getAppearance()->getVelocityOfGesture(GestureWalk) : -1.0f, m->getAppearance() ? m->getAppearance()->getVelocityOfGesture(GestureRun) : -1.0f, worldUnitsPerMeter);
	for (long i = 0; i < m->numWeapons; ++i) {   // ammo trace: what the weapon table shows against what the sim holds
		const long w = m->numOther + i;
		MasterComponent& mc = MasterComponent::masterList[m->inventory[w].masterID];
		const int ai = static_cast<int>(m->inventory[w].ammoIndex);
		mc2::fmt::print_out("[PILOT v1] event=ammo_dbg w={} name={} ammoType={} shots={} ammoIdx={} cur={} max={}\n", w, mc.getName() ? mc.getName() : "?", static_cast<int>(mc.getWeaponAmmoType()), m->getWeaponShots(w), static_cast<int>(m->inventory[w].ammoIndex),
			(ai >= 0 && ai < MAX_AMMO_TYPES) ? static_cast<int>(m->ammoTypeTotal[ai].curAmount) : -1, (ai >= 0 && ai < MAX_AMMO_TYPES) ? static_cast<int>(m->ammoTypeTotal[ai].maxAmount) : -1);
	}
}

// The option was switched off while a mech is possessed: the AI takes the mech back with a stop order and the tactical screen returns.
void releaseWhenDisabled() {
	if (!g.mech) return;
	validateSessionSim();
	if (!g.mech) return;
	if (g.mech->getPilot()) g.mech->getPilot()->orderStop(false, true);
	g.mech->setDrawBars(true); g.mech->setDrawBrackets(true); g.mech->setDrawText(true);
	mc2::fmt::print_out("[PILOT v1] tick={} event=release reason=option_off\n", g.tick);
	saveGroups(g.mech);
	auto heat = std::move(g.savedHeat);
	const long keepTick = g.tick;
	dropIcon(s_ownIcon); dropIcon(s_tgtIcon); for (DollIcon& ri : s_rosterIcon) dropIcon(ri);
	const bool restoreCamera = g.view != View::Tactical;
	const auto position = g.mech->getPosition();
	g = Session{};
	g.recenter = restoreCamera;
	g.recenterPos = position;
	g.tick = keepTick;
	g.savedHeat = std::move(heat);
}

void simTickBegin() {
	if (!enabled()) {
		releaseWhenDisabled();
		for (auto& [id, heat] : g.savedHeat) if (g.tick - heat.leftTick < 600) --heat.leftTick;
		return;
	}
	validateSessionSim();
	++g.tick;
	{   // The tick's whole pilot input in one value: live (journaled while a replay records) or read back from the journal.
		const int prevAssistJ = g.assistJournaled, prevSteerJ = g.steerJournaled;
		const float prevSensJ = g.sensJournaled;
		const bool prevMouseJ = g.mouseJournaled, prevInvertJ = g.invertJournaled;
		TickInput t;
		t.held = g.held; t.mouseAccX = g.mouseAccX; t.mouseAccY = g.mouseAccY; t.toggle = g.wantToggle; t.view = g.wantView; t.sw = g.wantSwitch;
		t.wheel = g.pendingWheel;
		g.pendingWheel = 0;
		if (t.toggle || t.sw) t.camera = 1 + std::clamp(mc2::options::current().pilotCamera, 0, 2);
		t.wops = (g.mech && g.view != View::Tactical) ? g.pendingOps : 0u;   // weapon edits only count while a pilot view is up
		if (pilotOnly() && g.mech && g.tick == g.possessTick + 1) t.wops |= kOpLanceFollow;   // the lance follows from the start; journaled like the key
		g.pendingOps = 0;
		g.mouseAccX = g.mouseAccY = 0.0f; g.wantToggle = g.wantView = false; g.wantSwitch = 0;
		if (!mc2::replay::playing()) {
			g.assistMode = clampAimAssist(mc2::options::current().pilotAimAssist);
			if (!mc2::replay::active()) g.assistJournaled = -1;
			else if (g.assistJournaled != g.assistMode) { t.assist = g.assistMode + 1; g.assistJournaled = g.assistMode; }
			g.steerMode = std::clamp(mc2::options::current().pilotSteering, 0, 1);
			if (!mc2::replay::active()) g.steerJournaled = -1;
			else if (g.steerJournaled != g.steerMode) { t.steer = g.steerMode + 1; g.steerJournaled = g.steerMode; }
			g.mouseSens = mc2::options::current().pilotMouseSens; g.invertY = mc2::options::current().pilotInvertY;
			if (!mc2::replay::active()) g.mouseJournaled = false;
			else if (!g.mouseJournaled || g.sensJournaled != g.mouseSens || g.invertJournaled != g.invertY) {
				t.mouseSet = true; t.mouseSens = g.mouseSens; t.invertY = g.invertY;
				g.mouseJournaled = true; g.sensJournaled = g.mouseSens; g.invertJournaled = g.invertY;
			}
		} else if (!g.mouseFromJournal) { g.mouseSens = mc2::options::current().pilotMouseSens; g.invertY = mc2::options::current().pilotInvertY; }
		if (mc2::replay::playing()) {
			const auto row = mc2::replay::pilotPlayback(static_cast<std::uint64_t>(g.tick));
			t = (row ? decodeTick(*row) : std::optional<TickInput>(TickInput{})).value_or(TickInput{});
		} else if (mc2::replay::active()) {
			if (journalWorthy(t, g.mech != nullptr)) mc2::replay::journalPilot(static_cast<std::uint64_t>(g.tick), encodeTick(t));
			else { g.assistJournaled = prevAssistJ; g.steerJournaled = prevSteerJ; g.sensJournaled = prevSensJ; g.mouseJournaled = prevMouseJ; g.invertJournaled = prevInvertJ; }   // settings-only: no row; the settings ride the first gameplay row
		}
		g.cur = t;
		g.zoom = camera::wheelZoom(g.zoom, t.wheel);
		if (t.steer) { g.steerMode = std::clamp(t.steer - 1, 0, 1); mc2::fmt::print_out("[PILOT v1] tick={} event=steer mode={}\n", g.tick, g.steerMode); }
		if (t.mouseSet && mc2::replay::playing()) { g.mouseSens = t.mouseSens; g.invertY = t.invertY; g.mouseFromJournal = true; }
		if (t.assist) { g.assistMode = clampAimAssist(t.assist - 1); mc2::fmt::print_out("[PILOT v1] tick={} event=assist mode={}\n", g.tick, g.assistMode); }
		g.jump.tick(t.held.jump);   // a press, not a hold: one hop per press
		if (!g.mech || g.view == View::Tactical) g.jump.pending = false;   // a press in the tactical view is not a pilot jump
	}
	if (g.mech && (g.mech->isDestroyed() || g.mech->isDisabled())) {
		mc2::fmt::print_out("[PILOT v1] tick={} event=lost reason=mech_down\n", g.tick);
		saveGroups(g.mech);
		g.hintFromTime = scenarioTime;
		g.recenter = true; g.recenterPos = g.mech->getPosition();   // the same tactical camera restoration as a manual release
		g.mech = nullptr;
		g.view = View::Tactical;
		if (pilotOnly()) loseMission();
	}
	if (g.cur.toggle) {
		if (g.mech) {
			// Hand back: the AI takes the mech again with a stop order (it keeps its own targets and the rest of its brain).
			g.mech->getPilot()->orderStop(false, true);
			mc2::fmt::print_out("[PILOT v1] tick={} event=release\n", g.tick);
			logLanceOrders("release", g.mech);
			saveGroups(g.mech);
			g.relMech = g.mech; g.relTicks = 200; g.recenter = true; g.recenterPos = g.mech->getPosition();
			g.hintFromTime = scenarioTime;
			g.mech = nullptr;
			g.view = View::Tactical;
		} else if (BattleMech* m = pilotOnly() ? pickOnlyMech() : pickLanceMech()) {
			if (m->isDestroyed() || m->isDisabled()) loseMission();   // pilot only: a save made after the loss
			else possess(m);
		} else if (pilotOnly() && g.onlySeatWid) {
			loseMission();
		} else {
			g.noMechUntil = g.tick + 150;
			mc2::fmt::print_out("[PILOT v1] tick={} event=nomech\n", g.tick);
		}
	}
	if (g.cur.sw && g.mech && g.view != View::Tactical) {   // Tab: leave this mech to the AI (stop order: it stands and fights on its own) and take the next one
		if (BattleMech* m = pickSwitchTarget(g.mech, g.cur.sw)) {
			mc2::fmt::print_out("[PILOT v1] tick={} event=switch from={} to={}\n", g.tick, g.mech->getPartId(), m->getPartId());
			g.mech->getPilot()->orderStop(false, true);
			saveGroups(g.mech);
			g.mech->setDrawBars(true); g.mech->setDrawBrackets(true); g.mech->setDrawText(true);
			const View keep = g.view;
			const bool shoulder = g.shoulder;
			const float side = g.shoulderSide;
			possess(m);
			g.view = keep;
			g.shoulder = shoulder;
			g.shoulderSide = side;
		}
	}
	if (g.relMech && g.relTicks > 0 && (--g.relTicks % 25) == 0)
		mc2::fmt::print_out("[PILOT v1] tick={} event=after_release pos={:.1f},{:.1f} speed={:.2f}\n", g.tick, g.relMech->getPosition().x, g.relMech->getPosition().y, g.relMech->getSpeed());
	if (g.relMech && g.relTicks <= 0) g.relMech = nullptr;   // tracking over: the early kick must come back (hudReadsLiveSim reads relMech)
	if (g.cur.view) {
		if (g.mech) if (g.view == View::Chase && g.shoulder) g.shoulder = false; else if (g.view == View::Tactical) { g.view = View::Chase; g.shoulder = true; } else if (g.view == View::Cockpit && ordersLocked()) { g.view = View::Chase; g.shoulder = true; } else g.view = (g.view == View::Chase) ? View::Cockpit : View::Tactical;
		if (g.mech && g.view == View::Tactical) { g.recenter = true; g.recenterPos = g.mech->getPosition(); }
		g.previousArm = -1.0f;
		mc2::fmt::print_out("[PILOT v1] tick={} event=view view={}\n", g.tick, g.view == View::Chase ? "chase" : g.view == View::Cockpit ? "cockpit" : "tactical");
	}
	const int cockpitCap = g.mech ? coolCockpit(g.mech) : 0;
	if (g.mech && g.view != View::Tactical) {
		if (g.cur.wops & kOpShoulderSwap) g.shoulderSide = -g.shoulderSide;
		g.pitchNorm = clamp01(g.pitchNorm - g.cur.mouseAccY * mouse::pitchGain(g.mouseSens, g.invertY));
		g.state.aimPitchDeg = camera::aimPitch(g.pitchNorm, g.view == View::Chase);
		g.sight = placeSight(g.mech);
		g.sightLast = g.sightNow;
		g.sightNow = {g.mech, g.view, g.sight.rig, metres(g.mech->getPosition())};
		if (g.sightLast.mech != g.mech || g.sightLast.view != g.view) g.sightLast = g.sightNow;   // a new mech or view starts at once
		const Aim aim = traceAim(g.mech, std::max(1500.0f, longestRangeM(g.mech, false) + 150.0f));
		g.aimValid = aim.valid; g.aimPoint = aim.point; g.aimTarget = aim.target; g.aimMeters = aim.meters;
		if (g.tick % 25 == 0) {
				float nearest = -1.0f; int enemies = 0;
				for (long i = 0, n = ObjectManager->getNumMovers(); i < n; ++i) {
					MoverPtr o = ObjectManager->getMover(i);
					if (!o || o == g.mech || o->isDestroyed() || !o->isEnemy(g.mech->getTeam())) continue;
					++enemies;
					const float dm = glm::length(glm::vec2(o->getPosition().x - g.mech->getPosition().x, o->getPosition().y - g.mech->getPosition().y)) / worldUnitsPerMeter;
					if (nearest < 0.0f || dm < nearest) nearest = dm;
				}
				mc2::fmt::print_out("[PILOT v1] aim valid={} target={} dist={:.0f}m frac={:.2f} pitch={:.1f} enemies={} nearest={:.0f}m\n", aim.valid, aim.target ? aim.target->getPartId() : 0, aim.meters, aim.heightFrac, g.state.aimPitchDeg, enemies, nearest);
			}
		applyOps(g.groups, g.cur.wops);
		if (g.lanceMode != LanceOrder::None && g.tick % 60 == 0) {   // where the lance is, for the box proofs
			MechCand c[128]; BattleMech* mechs[128];
			const int nm = gatherCands(c, 128, mechs);
			for (int i = 0; i < nm; ++i)
				if (mechs[i] != g.mech && c[i].own) mc2::fmt::print_out("[PILOT v1] tick={} lancemate id={} pos={:.0f},{:.0f} dist={:.0f}m\n", g.tick, c[i].id, mechs[i]->getPosition().x, mechs[i]->getPosition().y, glm::length(glm::vec2(mechs[i]->getPosition().x - g.mech->getPosition().x, mechs[i]->getPosition().y - g.mech->getPosition().y)) / worldUnitsPerMeter);
		}
		{   // Target lock: a pure function of the live enemies and this tick's journaled ops; the sim's own current target follows it.
			std::vector<TargetCand> cand;
			cand.reserve(ObjectManager->getNumMovers());
			const glm::vec3 mp = g.rangeOrigin;
			for (long i = 0, n = ObjectManager->getNumMovers(); i < n; ++i) {
				MoverPtr o = ObjectManager->getMover(i);
				if (!o || o == g.mech || !liveContact(o->isDestroyed(), o->isDisabled()) || !detectedEnemy(o, g.mech)) continue;   // a wreck or an enemy that drops off sensors leaves the set: pickTarget clears its lock
				cand.push_back({static_cast<int>(o->getPartId()), targetRangeM(mp, o)});
			}
			const int before = g.lockId;
			g.lockId = pickTarget(g.cur.wops & kTargetOpsMask, cand, g.lockId, aim.target ? aim.target->getPartId() : 0);
			g.lockTarget = nullptr; g.lockMeters = 0.0f;
			if (g.lockId)
				for (long i = 0, n = ObjectManager->getNumMovers(); i < n; ++i) {
					MoverPtr o = ObjectManager->getMover(i);
					if (o && o->getPartId() == g.lockId) {
						g.lockTarget = o;
						g.lockMeters = targetRangeM(mp, o);
						break;
					}
				}
			if (g.lockId != before) {
				if (g.mech->getPilot()) g.mech->getPilot()->setCurrentTarget(g.lockTarget);
				mc2::fmt::print_out("[PILOT v1] tick={} event=target id={} dist={:.0f}m\n", g.tick, g.lockId, g.lockMeters);
			}
		}
		if (const LanceOrder lo = lanceOrderOf(g.cur.wops); lo != LanceOrder::None) {
			issueLanceOrder(lo, aim, false);
		} else if (g.lanceMode == LanceOrder::Follow &&
				   followDue(g.tick - g.lanceSentTick, glm::length(glm::vec2(g.mech->getPosition().x - g.lanceSentPos.x, g.mech->getPosition().y - g.lanceSentPos.y)) / worldUnitsPerMeter)) {
			issueLanceOrder(LanceOrder::Follow, aim, true);
		} else if (g.lanceMode == LanceOrder::Free && g.tick - g.lanceSentTick >= kFollowReissueTicks) {
			issueLanceOrder(LanceOrder::Free, aim, true);
		}
		{   // Missile lock (LRM / Streak): reticle dwell on a detected, in-range target, then a wide hold cone and a grace period; see lockStep. Pure function of sim state.
			const float reach = longestRangeM(g.mech, true);
			LockSample ls;
			GameObjectPtr acquired = nullptr;   // what a lock completed on this tick (the reticle's target, or the nearest in-cone candidate)
			if (reach > 0.0f) {
				const glm::vec3 own = g.rangeOrigin;
				const auto angleTo = [&](const GameObjectPtr& o) {
					const glm::vec3 toT = aimCentre(o) - aim.eye;
					const float len = glm::length(toT);
					return len > 1.0e-3f ? glm::degrees(mc2::sim::math::acos(glm::clamp(glm::dot(toT / len, aim.dir), -1.0f, 1.0f))) : 180.0f;
				};
				const auto inReach = [&](const GameObjectPtr& o, const StructVolume* vol = nullptr) {   // a structure is in reach when its near surface is
					if (!vol) return targetRangeM(own, o) <= reach + MapCellDiagonal;
					const float p[3] = {own.x, own.y, own.z};
					return distToVolume(p, vol->cylinder, vol->base, vol->centre, vol->r, vol->h) / worldUnitsPerMeter <= reach;
				};
				if (g.mlock.locked) {
					const GameObjectPtr o = g.mlockTarget;
					if (o && liveContact(o->isDestroyed(), o->isMover() && static_cast<MoverPtr>(o)->isDisabled(), o->getExists())) {
						ls.targetExists = true;
						const bool seen = !o->isMover() || detectedEnemy(static_cast<MoverPtr>(o), g.mech);
						const StructVolume hv = o->isMover() ? StructVolume{} : structureVolume(o);
						if (seen && inReach(o, o->isMover() ? nullptr : &hv)) {
							ls.heldValid = true;
							if (o->isMover()) ls.heldAngleDeg = aim.target == o ? 0.0f : angleTo(o);
							else {   // a structure is held by its volume, not its base point
								const StructVolume& v = hv;
								const float e[3] = {aim.eye.x, aim.eye.y, aim.eye.z}, d[3] = {aim.dir.x, aim.dir.y, aim.dir.z};
								ls.heldAngleDeg = angleToVolumeDeg(e, d, v.centre, std::max(v.r, v.h * 0.5f));
							}
						}
					}
				} else if (aim.target && !aim.lockOnly && aim.meters <= reach + MapCellDiagonal) { ls.reticleId = static_cast<std::uint32_t>(aim.target->getPartId()); ls.targetExists = true; }
				else {   // nothing under the reticle: the nearest detected enemy inside the acquire cone, with nothing of the ray's in front of it
					const float rayLen = glm::length(aim.point - aim.eye) + 2.0f * kMechSphereMeters * worldUnitsPerMeter;
					float bestAng = kLockAcquireDeg;
					for (long i = 0, n = ObjectManager->getNumMovers(); i < n; ++i) {
						MoverPtr o = ObjectManager->getMover(i);
						if (!o || o == g.mech || o->isDestroyed() || o->isDisabled() || !detectedEnemy(o, g.mech) || !inReach(o)) continue;
						const float ang = angleTo(o);
						if (ang >= bestAng || glm::length(aimCentre(o) - aim.eye) > rayLen) continue;
						bestAng = ang; acquired = o;
					}
					if (!acquired) {   // a mover in the cone beats a structure; else the non-friendly building or turret whose volume is nearest the ray (ties: lower part id)
						float bestStruct = kLockAcquireDeg;
						const auto consider = [&](const GameObjectPtr& o) {
							if (!o || o->isDestroyed() || (g.mech->getTeam() && o->getTeam() == g.mech->getTeam())) return;
							const StructVolume v = structureVolume(o);
							if (!inReach(o, &v)) return;
							const float e[3] = {aim.eye.x, aim.eye.y, aim.eye.z}, d[3] = {aim.dir.x, aim.dir.y, aim.dir.z};
							const float rEff = std::max(v.r, v.h * 0.5f);
							if (glm::length(glm::vec3(v.centre[0], v.centre[1], v.centre[2]) - aim.eye) - rEff > rayLen) return;
							const float ang = angleToVolumeDeg(e, d, v.centre, rEff);
							if (ang > bestStruct || (ang == bestStruct && acquired && o->getPartId() >= acquired->getPartId())) return;
							if (ang >= kLockAcquireDeg) return;
							bestStruct = ang; acquired = o;
						};
						for (long i = 0, n = ObjectManager->getNumBuildings(); i < n; ++i) consider(ObjectManager->getBuilding(i));
						for (long i = 0, n = ObjectManager->getNumTurrets(); i < n; ++i) consider(ObjectManager->getTurret(i));
					}
					if (acquired) { ls.reticleId = static_cast<std::uint32_t>(acquired->getPartId()); ls.targetExists = true; }
				}
			}
			const bool wasLocked = g.mlock.locked;
			const long dwellBefore = static_cast<long>(g.mlock.dwell);
			g.mlock = lockStep(g.mlock, ls);
			if (g.mlock.locked && !wasLocked) g.mlockTarget = acquired ? acquired : aim.target;
			if (!g.mlock.locked) g.mlockTarget = nullptr;
			if (dwellBefore == 0 && g.mlock.dwell > 0) mc2::fmt::print_out("[PILOT v1] tick={} event=mlock_dwell_start reticle={} reach={:.0f}m\n", g.tick, ls.reticleId, reach);
			if (dwellBefore > 0 && g.mlock.dwell == 0 && !g.mlock.locked) mc2::fmt::print_out("[PILOT v1] tick={} event=mlock_dwell_lost after={} ticks\n", g.tick, dwellBefore);
			if (g.mlock.locked != wasLocked) mc2::fmt::print_out("[PILOT v1] tick={} event=mlock locked={} id={} reason={}\n", g.tick, g.mlock.locked ? 1 : 0, g.mlock.id,
				g.mlock.locked ? "dwell" : (!ls.targetExists ? "destroyed" : (!ls.heldValid ? "undetected-or-out-of-range" : "reticle-left")));
		}
		Aim shot = aim;
		// Even at point-blank range, a manual miss stays on the sight.
		if (aimFallsBackToLock(g.assistMode, shot.target != nullptr, g.lockTarget != nullptr, shot.structureBlock) &&
			!camera::surfaceBlocks(g.sight.rig.eye, metres(aimCentre(g.lockTarget)), surfaceDistance)) {
			shot.target = g.lockTarget;
			shot.meters = g.lockMeters;
			shot.lockOnly = true;
		}
		if (shot.valid) fireHeld(g.mech, shot, cockpitCap);
		g.prevFire = g.cur.held.fireGroups;
		g.prevAlpha = g.cur.held.alpha;
	}
	if (g.mech) {
		const mc2::sim::UnitAnimState& sa = *g.mech->getAppearance()->simulationAnimation();
		mc2::fmt::print_out("[PILOT v1] tick={} pos={:.1f},{:.1f} rot={:.1f} torso={:.1f} thr={:.2f} spd={:.2f} gest={} blk={} vmag={:.2f} cg={} cgoal={} turn={:.0f} cf={:.2f} rev={}\n", g.tick,
			g.mech->getPosition().x, g.mech->getPosition().y, g.mech->getRotation(), g.state.torsoDeg, g.state.throttle, actualMps(g.mech, 1.0f / 30.0f), g.lastGesture, g.blocked ? 1 : 0, g.mech->getAppearance()->getVelocityMagnitude(), g.mech->getAppearance()->getCurrentGestureId(), g.mech->getAppearance()->getCurrentGestureGoal(),
			g.cur.held.turn, sa.currentFrame, sa.inReverse ? 1 : 0);
	}
}

// Ground speed in metres per second: the mover's velocity is world units per sim frame.
float actualMps(BattleMech* m, float dt) { return m ? glm::length(m->getVelocity()) / (std::max(dt, 1.0e-4f) * worldUnitsPerMeter) : 0.0f; }

// One-time list of the quonset huts (and their mesh footprint cells) so a drive row can aim at them.
static void logHuts() {
	static bool s_done = false;
	if (s_done) return;
	s_done = true;
	auto one = [](TerrainObject* o) {
		if (!o || !o->getName()) return;
		std::string n = o->getName();
		for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		if (n.find("quon") == std::string::npos) return;
		const glm::vec3 p = o->getPosition();
		mc2::fmt::print_out("[PILOT v1] hut name={} pos={:.1f},{:.1f} mesh_cells rows {}-{} cols {}-{} extentRadius={:.1f}m\n", o->getName(), p.x, p.y, o->cellFootprint[0], o->cellFootprint[2], o->cellFootprint[1], o->cellFootprint[3], o->getExtentRadius() / worldUnitsPerMeter);
	};
	for (long i = 0; i < ObjectManager->getNumTerrainObjects(); ++i) one(ObjectManager->getTerrainObject(i));
	for (long i = 0; i < ObjectManager->getNumBuildings(); ++i) one(ObjectManager->getBuilding(i));
}

// WHAT: diagnostic dump of what blocks the possessed mech: the blocked cell, the static objects whose cell footprint (the visible mesh's covered cells) lies
// within a few cells of it, and an ASCII map of the passable grid around the wanted cell (M mech, X wanted cell, B blocked inside an object's mesh footprint,
// # blocked with no object footprint over it, . passable, o object footprint cell that is passable).
// WHY: the owner got "hung" beside the quonset huts with no visible blocker; this shows whether the map blocks more cells than the mesh covers.
static void dumpBlocker(const BattleMech* cm, const glm::vec3& wanted, std::string_view why) {
	BattleMech* m = const_cast<BattleMech*>(cm);
	int mr = 0, mc = 0, wr = 0, wc = 0;
	land->worldToCell(m->getPosition(), mr, mc);
	land->worldToCell(wanted, wr, wc);
	mc2::fmt::print_out("[PILOT v1] tick={} event=blockdump why={} mech_cell={},{} want_cell={},{} want_passable={} pos={:.1f},{:.1f}\n", g.tick, why, mr, mc, wr, wc, GameMap->getPassable(wr, wc) ? 1 : 0, m->getPosition().x, m->getPosition().y);
	struct Fp { int r0, c0, r1, c1; };
	std::vector<Fp> nearFps;
	auto scan = [&](TerrainObject* o) {
		if (!o) return;
		const int r0 = o->cellFootprint[0], c0 = o->cellFootprint[1], r1 = o->cellFootprint[2], c1 = o->cellFootprint[3];
		if (r1 < 0 || r1 < r0 || c1 < c0) return;
		if (wr < r0 - 4 || wr > r1 + 4 || wc < c0 - 4 || wc > c1 + 4) return;
		nearFps.push_back({r0, c0, r1, c1});
		const glm::vec3 p = o->getPosition();
		const float cellM = Terrain::worldUnitsPerCell / worldUnitsPerMeter;
		mc2::fmt::print_out("[PILOT v1]   object name={} pos={:.1f},{:.1f} mesh_cells rows {}-{} cols {}-{} ({}x{} cells = {:.1f}x{:.1f} m) extentRadius={:.1f}m dist_from_mech={:.1f}m\n", o->getName() ? o->getName() : "?", p.x, p.y, r0, r1, c0, c1,
			r1 - r0 + 1, c1 - c0 + 1, (r1 - r0 + 1) * cellM, (c1 - c0 + 1) * cellM, o->getExtentRadius() / worldUnitsPerMeter, glm::length(glm::vec2(p.x - m->getPosition().x, p.y - m->getPosition().y)) / worldUnitsPerMeter);
	};
	for (long i = 0; i < ObjectManager->getNumTerrainObjects(); ++i) scan(ObjectManager->getTerrainObject(i));
	for (long i = 0; i < ObjectManager->getNumBuildings(); ++i) scan(ObjectManager->getBuilding(i));
	for (int r = wr - 8; r <= wr + 8; ++r) {
		std::string line;
		for (int c = wc - 12; c <= wc + 12; ++c) {
			bool inFp = false;
			for (const Fp& f : nearFps) if (r >= f.r0 && r <= f.r1 && c >= f.c0 && c <= f.c1) inFp = true;
			const bool pass = GameMap->getPassable(r, c);
			line += (r == mr && c == mc) ? 'M' : (r == wr && c == wc) ? 'X' : pass ? (inFp ? 'o' : '.') : (inFp ? 'B' : '#');
		}
		mc2::fmt::print_out("[PILOT v1]   map r{:4d} {}\n", r, line);
	}
}

void noteSlid(const BattleMech* m, float wantedX, float wantedY) {
	if (!pilotDrives(m)) return;
	static long s_n = 0;
	if (++s_n % 10 == 1) mc2::fmt::print_out("[PILOT v1] tick={} event=slid n={}\n", g.tick, s_n);
	static long s_dumps = 0;
	if (s_n % 40 == 1 && s_dumps < 12) { ++s_dumps; dumpBlocker(m, glm::vec3(wantedX, wantedY, 0.0f), "slide"); }
}
// WHAT: the stock collision response turns a light mech 'turnAround' degrees when its extent sphere meets a tree or terrain object (it lets the AI slide off). A pilot
// steers himself, so the possessed mech is not turned: the deflection was the 75-degree heading snap with no blocker in sight. Also logs the collider.
bool suppressCollisionTurn(const BattleMech* m, const GameObject* collider, float turnAround) {
	if (!pilotDrives(m) || !collider) return false;
	GameObject* o = const_cast<GameObject*>(collider);
	const glm::vec3 p = o->getPosition();
	const glm::vec3 mp = const_cast<BattleMech*>(m)->getPosition();
	mc2::fmt::print_out("[PILOT v1] tick={} event=collision_turn_suppressed collider={} class={} pos={:.1f},{:.1f} extentRadius={:.1f}m dist={:.1f}m mech_extent={:.1f}m turn_would_be={:.1f}deg\n", g.tick, o->getName() ? o->getName() : "?", getObjectClassName(o->getObjectClass()), p.x, p.y,
		o->getExtentRadius() / worldUnitsPerMeter, glm::length(glm::vec2(p.x - mp.x, p.y - mp.y)) / worldUnitsPerMeter, const_cast<BattleMech*>(m)->getExtentRadius() / worldUnitsPerMeter, turnAround);
	return true;
}

void noteBlocked(const BattleMech* m, float wantedX, float wantedY) {
	if (!pilotDrives(m)) return;
	static long s_dumps = 0;
	if (!g.collided && !g.blocked && s_dumps < 12) { ++s_dumps; dumpBlocker(m, glm::vec3(wantedX, wantedY, 0.0f), "blocked"); }
	g.collided = true;
}

bool takeJumpRequest(const BattleMech* m) {
	if (!isPossessed(m) || g.view == View::Tactical || !g.jump.pending) return false;   // a press taken in the same tick as F7 to tactical is no pilot jump
	g.jump.pending = false;
	return true;
}

std::optional<std::array<float, 2>> pickJump(BattleMech* m) {
	if (g.shutdown) return std::nullopt;   // no jump jets on a heat shutdown
	const glm::vec2 h = torsoHeading(m);
	const float wupm = worldUnitsPerMeter;
	const float range = m->getJumpRange();
	float gx = 0.0f, gy = 0.0f;
	const auto goal = pickJumpGoal(m->getPosition().x, m->getPosition().y, h.x, h.y, range, g.aimValid ? g.aimMeters * wupm : -1.0f, 8.0f * wupm,
		[&](float x, float y) {
			gx = x;
			gy = y;
			return GameMap->getPassable(glm::vec3(x, y, land->getTerrainElevation(glm::vec3(x, y, 0.0f))));
		});
	mc2::fmt::print_out("[PILOT v1] tick={} event=jump ok={} range={:.0f}m goal={:.1f},{:.1f}\n", g.tick, goal.has_value(), range / wupm, gx, gy);
	return goal;
}

DriveOut driveStep(float turnRate, float torsoLimit, float torsoRate, float torsoDeg, bool canRun, float dt) {
	Chassis c;
	c.turnRateDegPerSec = turnRate;
	c.torsoYawLimitDeg = torsoLimit;
	c.torsoYawRateDegPerSec = torsoRate;
	c.canRun = canRun;
	g.torsoLimitDeg = torsoLimit;
	g.state.torsoDeg = torsoDeg;   // the model's own torso angle is the truth; the core integrates from it
	Input in = g.cur.held;
	in.centerTorso = (g.cur.wops & kOpCenterTorso) != 0;
	if (const int step = throttleStepOf(g.cur.wops); step >= 0) in.setThrottle = throttleForStep(step);
	if (g.view == View::Tactical) { in = Input{}; in.fullStop = true; }   // the tactical camera owns the keyboard: the mech holds a full stop
	in.steerByMouse = g.steerMode == 0 && g.view != View::Tactical;
	// The settings in force this tick (simTickBegin): the options live, read per tick so they apply at once; the journal's under replay.
	if (g.view != View::Tactical) in.mouseX = clamp01(-g.cur.mouseAccX * mc2::pilot::mouse::twistGain(g.mouseSens));   // the tactical camera owns the pointer: zero up to the core
	if (g.shutdown) { in.fullStop = true; in.fullThrottle = false; in.throttleKey = 0.0f; }   // a shut-down mech coasts to a halt
	{   // Blocked: the sim's collision stop, or no translation for a while although the throttle asks for it. Drop the setting and stand.
		const bool wants = g.state.throttle != 0.0f && !g.shutdown && g.view != View::Tactical;
		const bool stuck = stallStep(g.stalled, wants, actualMps(g.mech, dt));
		if (g.collided || stuck) {
			if (!g.blocked) mc2::fmt::print_out("[PILOT v1] tick={} event=blocked reason={} thr={:.2f}\n", g.tick, g.collided ? "collision" : "stall", g.state.throttle);
			g.stalled = 0;
		}
		blockStep(g.state, in, g.blocked, g.collided || stuck);
		g.collided = false;
	}
	const Output o = step(g.state, in, c, dt);
	if (g.state.throttle != 0.0f || in.turn == 0.0f) g.moveLean = leanFor(in.turn, g.state.throttle);   // the lean the step turned the legs by; stopping with A held keeps it to the end
	g.moveByMouse = in.steerByMouse;
	g.lastGesture = o.gesture;
	g.turnedLegs = o.rotate != 0.0f;
	const int goal = gestureFor(o.gesture, g.blocked);
	const int send = goal;   // re-issued every tick: the brake (mech_update.cpp) was what dropped the gait to stand, see holdsBrake
	g.sentGoal = goal;
	return {send, o.throttlePct, o.rotate, o.rotateTorso};
}

// A tree's height and crown radius in metres from its shape's box (shape space: y up, the foot at the origin); both 0 when there is no box.
static void treeBoundsM(TerrainObject* o, float& top, float& radius) {
	top = radius = 0.0f;
	auto* ta = dynamic_cast<TreeAppearance*>(o->getAppearance());
	if (!ta || !ta->treeShape) return;
	const glm::vec3 lo = ta->treeShape->GetMinBox(), hi = ta->treeShape->GetMaxBox(), c = ta->treeShape->GetRootNodeCenter();
	top = hi.y - lo.y;
	const float reach = std::max({std::fabs(lo.x), std::fabs(hi.x), std::fabs(lo.z), std::fabs(hi.z)});
	const float centreOff = std::max(std::fabs(c.x), std::fabs(c.z));
	radius = reach + centreOff;
	top /= worldUnitsPerMeter; radius /= worldUnitsPerMeter;   // the shape box is in world units
}

// Static blockers use mission geometry. Movable obstructions are hidden for the draw
// instead of repeatedly collapsing and releasing the arm as the lance crosses it.
static std::vector<camera::Blocker> chaseBlockers(camera::Vec3 slot, float wupm, float armM) {
	std::vector<camera::Blocker> bs;
	static camera::Vec3 logged{1.e9f, 0, 0};
	const bool log = std::fabs(slot.x - logged.x) > 30.f || std::fabs(slot.y - logged.y) > 30.f;
	if (log) logged = slot;
	auto consider = [&](GameObjectPtr o) {
		if (!o || o->isDestroyed() || !o->getExists()) return;
		const auto p = metres(o->getPosition());
		const float radius = std::clamp(o->getExtentRadius() / wupm, 2.0f, 60.0f);
		const float reach = armM + radius + camera::kEyeMarginM;
		const float dx = p.x - slot.x, dy = p.y - slot.y;
		if (dx * dx + dy * dy > reach * reach) return;
		if (o->getObjectClass() == TREE || o->getObjectClass() == TREEBUILDING) {
			// Only the trunk is solid. Crown geometry and visibility belong to updateFoliageFade.
			const float top = std::max(8.0f, 2 * radius);
			bs.push_back({p, 1.0f, top});
			if (log) mc2::fmt::print_out("[PILOTCAM v1] tree name={} pos={:.1f},{:.1f} class={} extent={:.1f}m top={:.1f}m radius={:.1f}m\n", o->getName() ? o->getName() : "?", p.x * wupm, p.y * wupm, static_cast<int>(o->getObjectClass()), o->getExtentRadius() / wupm, top, radius);
			return;
		}
		const StructVolume v = structureVolume(o);
		if (v.cylinder) bs.push_back({p, v.r / wupm, v.h / wupm});
		else bs.push_back({{p.x, p.y, v.centre[2] / wupm}, v.r / wupm, 0});
	};
	for (long i = 0, n = ObjectManager->getNumBuildings(); i < n; ++i) consider(ObjectManager->getBuilding(i));
	for (long i = 0, n = ObjectManager->getNumTurrets(); i < n; ++i) consider(ObjectManager->getTurret(i));
	for (long i = 0, n = ObjectManager->getNumTerrainObjects(); i < n; ++i) consider(ObjectManager->getTerrainObject(i));
	return bs;
}

// Foliage fade (pilot views only): a tree whose crown holds the eye or lies on the eye-to-mech line is not drawn, so the mech stays visible in or under foliage.
// The static-world residency would keep drawing a settled tree, so every tree that enters or leaves the hidden set is re-marked dirty (it is visited again).
static void updateFoliageFade(bool active, camera::Vec3 eyeM, camera::Vec3 targetM, float wupm) {
	static std::vector<long> s_hiddenHandles;
	std::vector<long> now;
	const void* ptrs[32];
	int n = 0;
	if (active && g_foliageFadeOn && ObjectManager) {
		for (long i = 0, cnt = ObjectManager->getNumTerrainObjects(); i < cnt && n < 32; ++i) {
			TerrainObject* o = ObjectManager->getTerrainObject(i);
			if (!o || o->isDestroyed()) continue;
			const ObjectClass cls = o->getObjectClass();
			if (cls != TREE && cls != TREEBUILDING) continue;
			const glm::vec3 p = o->getPosition();
			const float px = p.x / wupm, py = p.y / wupm;
			const float abx = targetM.x - eyeM.x, aby = targetM.y - eyeM.y, ab2 = abx * abx + aby * aby;   // cheap reject: xy distance to the line's segment
			const float t = ab2 > 1e-4f ? std::clamp(((px - eyeM.x) * abx + (py - eyeM.y) * aby) / ab2, 0.0f, 1.0f) : 0.0f;
			const float dx = px - (eyeM.x + t * abx), dy = py - (eyeM.y + t * aby);
			if (dx * dx + dy * dy > 30.0f * 30.0f) continue;
			float top = 0.0f, radius = 0.0f;
			treeBoundsM(o, top, radius);
			if (top <= 0.0f || radius <= 0.0f) continue;
			const camera::Crown crown{{px, py, p.z / wupm}, radius, p.z / wupm + 0.3f * top, p.z / wupm + top};
			if (!camera::segmentTouchesCrown(eyeM, targetM, crown, 1.0f)) continue;
			now.push_back(o->getHandle());
			TreeAppearance* ta = dynamic_cast<TreeAppearance*>(o->getAppearance());
			if (!ta) continue;
			ptrs[n++] = ta;
		}
	}
	std::sort(now.begin(), now.end());
	if (now != s_hiddenHandles) {
		std::vector<long> diff;
		std::set_symmetric_difference(now.begin(), now.end(), s_hiddenHandles.begin(), s_hiddenHandles.end(), std::back_inserter(diff));
		for (long h : diff) mc2::terrainDirtyQueue().mark(h);
		mc2::fmt::print_out("[PILOTCAM v1] foliage hidden={} (was {}) eye={:.1f},{:.1f},{:.1f}\n", now.size(), s_hiddenHandles.size(), eyeM.x, eyeM.y, eyeM.z);
		s_hiddenHandles = now;
	}
	for (int i = 0; i < n; ++i) g_pilotHiddenTrees[i] = ptrs[i];
	g_pilotHiddenTreeCount = n;
}

// Written on Main with the tick joined. RenderView only compares identities, never
// follows a pointer back into the simulation or changes a mover's visibility flags.
static std::vector<const GameObject*> s_obstructions;
bool hidesObstruction(const GameObject* mover) {
	return std::find(s_obstructions.begin(), s_obstructions.end(), mover) != s_obstructions.end();
}

// A ground-path helicopter has no altitude for the vehicle death physics
// to lose. Lower only its drawn hull and bounds. Leave native flyers with
// their own crash animation and keep an existing fall going on leaving F8.
float wreckDrop(GameObject* o) {
	if (!g.mech && g.wreckSince.empty()) return 0;
	if (!o->isDestroyed() || o->getObjectClass() != GROUNDVEHICLE ||
		moveLevelForType(static_cast<MoverPtr>(o)->getMoveType()) == 2 || !flyer(o)) return 0;
	if ((!g.mech || g.view == View::Tactical) && !g.wreckSince.contains(o)) return 0;
	const float now = mc2::render_view::clock().scenarioTime;
	const auto [it, inserted] = g.wreckSince.try_emplace(o, now);
	if (inserted) return 0;
	const auto& [vehicle, start] = *it;
	const float height = (aimCentre(o).z - o->getPosition().z) / worldUnitsPerMeter;
	return camera::wreckDrop(height, now - start) * worldUnitsPerMeter;
}

static void collectObstructions(camera::Vec3 eye, const camera::Rig& view) {
	if (!ObjectManager) return;
	for (long i = 0, count = ObjectManager->getNumMovers(); i < count; ++i) {
		MoverPtr o = ObjectManager->getMover(i);
		if (!o || o == g.mech || !o->getExists() || !o->getAppearance()) continue;
		if (flyer(o) || jumpingMech(o)) {
			glm::vec3 centre = aimCentre(o);
			centre.z -= wreckDrop(o);
			flightBounds.push_back({o->getAppearance(), centre});
			const camera::Blocker hull{camera::sub(metres(centre), {0, 0, kMechSphereMeters}), kMechSphereMeters, 2 * kMechSphereMeters};
			if (camera::obscuresPilot(eye, view.slot, view.forward, hull, !o->isEnemy(g.mech->getTeam())))
				s_obstructions.push_back(o);
			continue;
		}
		const float r = std::max(o->getAppearance()->getRadius() / worldUnitsPerMeter, o->isMech() ? 6.0f : 3.0f);
		const camera::Blocker body{metres(o->getPosition()), r * 0.85f + 0.5f, r * (o->isMech() ? 1.8f : 1.0f)};
		if (camera::obscuresPilot(eye, view.slot, view.forward, body, !o->isEnemy(g.mech->getTeam())))
			s_obstructions.push_back(o);
	}
}

static float s_cameraAlpha = 1.0f;
static int s_cameraPending = 0;
void setCameraTime(float alpha, int pendingTicks) { s_cameraAlpha = alpha; s_cameraPending = pendingTicks; }

void updateCamera(GameCamera& cam) {
	mc2::overlap::assertSimQuiescent("pilot::updateCamera");   // Main, logic phase (GameCamera::update): reads the possessed mech and the session
	validateSessionPresentation();
	gos::visual_capture::gameOwnsCamera = hidesGui();
	g_pilotLiftJumpCull = g.mech && g.view != View::Tactical;
	g_pilotJumpFlameScale = (g.mech && g.view != View::Tactical) ? 0.7f : 1.0f;   // owner: the jet flame "a tad smaller" in the pilot views; the tactical view keeps the stock size
	{   // the pilot views look almost vertically above the horizon; the stock tactical camera stops at its own limit, restored on leaving
		static float s_stockMinPersp = Camera::MIN_PERSPECTIVE;
		static bool s_widened = false;
		const bool want = g.mech && g.view != View::Tactical;
		if (want && !s_widened) { s_stockMinPersp = Camera::MIN_PERSPECTIVE; Camera::MIN_PERSPECTIVE = std::min(Camera::MIN_PERSPECTIVE, camera::kPitchMinDeg); s_widened = true; }
		else if (!want && s_widened) { Camera::MIN_PERSPECTIVE = s_stockMinPersp; s_widened = false; }
	}
	const bool tacticalView = !g.mech || g.view == View::Tactical;
	s_frame = {};
	s_obstructions.clear();
	flightBounds.clear();
	cam.setPilotEyePlaced(!tacticalView);
	if (tacticalView) {
		if (g.recenter) {   // back over the mech that was driven, with the tactical camera height, angle and zoom from before F8
			cam.setPosition(g.recenterPos, false);
			if (s_tacticalCam.valid) {
				cam.setRotation(glm::vec3(s_tacticalCam.angle, s_tacticalCam.yaw, s_tacticalCam.altitude));
				cam.setCameraAltitudeDesired(s_tacticalCam.desired);
			}
			g.recenter = false;
		}
		s_tacticalCam = {true, cam.getCameraAltitude(), cam.getCameraAltitudeDesired(), cam.getProjectionAngle(), cam.getCameraRotation()};
		updateFoliageFade(false, {}, {}, 1.0f);
		return;
	}
	if (!s_tacticalCam.valid) s_tacticalCam = {true, cam.getCameraAltitude(), cam.getCameraAltitudeDesired(), cam.getProjectionAngle(), cam.getCameraRotation()};
	const float wupm = worldUnitsPerMeter;
	// The tick already placed the eye; the frame only moves it along with the drawn mech. The aim point moves
	// with the view axis, so the drawn centre stays on the point tested by traceAim.
	const auto stood = g.sightNow.foot, now = metres(g.mech->getPosition());
	const auto step = camera::sub(now, stood);
	const camera::Rig drawn = g.sightNow.mech != g.mech || g.sightNow.view != g.view ? g.sight.rig
		: s_cameraPending > 0   // this frame's ticks run after the camera: go on at the last step's speed
			? camera::drawnRig(g.sightNow.rig, stood, g.sightNow.rig, stood, camera::add(now, camera::mul(step, s_cameraPending - 1 + s_cameraAlpha)), 1.0f)
			: camera::drawnRig(g.sightLast.rig, g.sightLast.foot, g.sightNow.rig, stood, camera::add(stood, camera::mul(step, s_cameraAlpha)), s_cameraAlpha);
	const float along = camera::dot(camera::sub(metres(g.aimPoint), g.sight.rig.eye), g.sight.rig.forward);
	const camera::Vec3 aim = camera::add(metres(g.aimPoint), camera::sub(camera::add(drawn.eye, camera::mul(drawn.forward, along)),
		camera::add(g.sight.rig.eye, camera::mul(g.sight.rig.forward, along))));
	const auto view = camera::displayRig(drawn, aim,
		g.view == View::Chase ? camera::kPitchMaxDeg : camera::kCockpitDownDeg, [=](camera::Vec3 p) {
			return TerrainRuntime::sampleVisibleGroundHeight(world(p)) / wupm + 0.5f;
		});
	const glm::vec3 eye = world(view.eye);
	const glm::vec3 focus = world(view.focus);
	const float pitch = view.pitchDeg;
	s_frame = {g.mech, g.view, g.view == View::Cockpit || g.insideBody, g.aimValid, g.fireWarning, g.directMeters,
		world(aim), pitch, view.yawDeg, g.pitchNorm, g.aimMeters, g.aimTarget ? g.aimTarget->getWatchID(false) : 0ul, g.aimTarget};
	cam.setPositionUnclamped(focus);
	cam.overrideFocusZ(focus.z);
	const glm::vec3 rot(pitch, view.yawDeg, camera::kFocusAheadM * wupm);
	cam.setRotation(rot);
	collectObstructions(metres(eye), view);
	updateFoliageFade(true, metres(eye), g.view == View::Chase ? view.slot : metres(eye), wupm);
	cam.freezeScriptedCameraForCapture();
	// Presented animation is diagnostic only. Keep the turn17/back17 field layout.
	if (auto* oa = static_cast<const ObjectAppearance*>(g.mech->getAppearance())) {
		static long frameNumber = 0;
		const auto& sim = oa->unitAnim();
		const auto& drawn = oa->presentedAnimation();
		const auto mp = oa->position;
		const auto sp = g.mech->getPosition();
		const float legsRot = oa->rotation;
		glm::vec3 fv(0.f, -1.f, 0.f);
		Rotate(fv, -legsRot);
		const float legsYaw = glm::degrees(std::atan2(fv.x, -fv.y));
		const float headZ = oa->simPose->ready ? oa->simPose->cockpit.z : sp.z + kCockpitEyeHeightMeters * wupm;
		const float lift = g.view == View::Chase ? std::max(0.f, (view.slot.z - camera::kAnchorHeightM *
			camera::sizeScale(g.mech->getAppearance()->getRadius() / wupm)) * wupm - sp.z) : 0.f;
		if (frameNumber % 15 == 0)
			mc2::fmt::print_out("[PILOTCAM v1] anchor sim={:.1f},{:.1f} drawn={:.1f},{:.1f} app={}\n", sp.x / worldUnitsPerMeter, sp.y / worldUnitsPerMeter, oa->position.x / worldUnitsPerMeter, oa->position.y / worldUnitsPerMeter, typeid(*oa).name());
		mc2::fmt::print_out("[PILOTCAM v1] f={} tick={} turn={:.0f} goal={} clip={} rot_sim={:.3f} rot_drawn={:.3f} torso_sim={:.3f} torso_drawn={:.3f} aim_sim={:.3f} aim_drawn={:.3f} cf_sim={:.2f} cf_drawn={:.2f} rev={} cam={:.3f} focus={:.4f},{:.4f},{:.4f} rot={:.4f},{:.4f},{:.4f} mech={:.4f},{:.4f} z_drawn={:.4f} z_sim={:.4f} z_eye={:.4f} lift={:.4f} jump={} eye={:.1f},{:.1f},{:.1f} arm={:.1f}{}{}\n", ++frameNumber, g.tick, g.cur.held.turn, g.lastGesture, static_cast<long>(sim.currentGestureId),
			g.mech->getRotation(), legsRot, g.mech->torsoRotation, drawn.torsoRotation, legsYaw + g.mech->torsoRotation, legsYaw + (drawn.torsoRotation), sim.currentFrame, drawn.currentFrame, sim.inReverse ? 1 : 0, view.yawDeg,
			focus.x, focus.y, focus.z, rot.x, rot.y, rot.z, mp.x, mp.y, mp.z, g.mech->getPosition().z, headZ, lift, sim.inJump ? 1 : 0, eye.x, eye.y, eye.z, g.view == View::Chase ? g.sight.arm.distance : 0.0f, (g.view == View::Chase && g.sight.arm.pulled) ? " pull" : "", (g.view == View::Chase && g.sight.arm.blocked) ? " blocked" : "");
	}
}

// Screen-space pilot HUD (ImGui foreground list): reticle with a cannot-bear state, target bracket + range, speed/throttle, heat, armour.
// Pilot display option: Automatic shows the MechWarrior 4 display in a mod whose campaign_group is "MechWarrior 4", ours elsewhere.
static bool mw4DisplayWanted() {
	const int opt = mc2::options::current().pilotDisplay;
	if (opt != 0) return opt == 2;
	static std::string s_mod;
	static bool s_known = false, s_mw4 = false;
	const std::string mod = PlayerFrontEnd::activeModId();
	if (!s_known || mod != s_mod) {   // the scan reads the mods folder: once per active mod
		s_known = true; s_mod = mod; s_mw4 = false;
		if (!mod.empty()) for (const auto& m : PlayerFrontEnd::scanModCampaigns("mods", false, mod)) if (m.id == mod && m.group == "MechWarrior 4") s_mw4 = true;
	}
	return s_mw4;
}

static void fillMw4Weapon(Mw4Weapon& o, BattleMech* m, long w) {
	MasterComponent& mc = MasterComponent::masterList[m->inventory[w].masterID];
	mw4DisplayName(o.name, sizeof o.name, mc.getName() ? mc.getName() : "");
	o.dead = m->inventory[w].disabled || !m->inventory[w].health;
	const float rt = mc.getWeaponRecycleTime() > 0.0f ? mc.getWeaponRecycleTime() : 1.0f;
	const float left = m->inventory[w].readyTime - mc2::render_view::clock().scenarioTime;
	o.fill = o.dead ? 0.0f : left <= 0.0f ? 1.0f : std::clamp(1.0f - left / rt, 0.0f, 1.0f);
	const long shots = m->getWeaponShots(w);
	o.empty = shots == 0;
	if (shots >= 0 && shots < 9999) std::snprintf(o.ammo, sizeof o.ammo, "%ld", shots); else std::snprintf(o.ammo, sizeof o.ammo, "--");
}

static void fillMw4Doll(Mw4Doll& d, MechIcon* ic, bool rear) {
	uint64_t tex = 0;
	float u0, v0, u1, v1;
	if (ic && (rear ? ic->getUnitIconBackTexUV(tex, u0, v0, u1, v1) : ic->getUnitIconTexUV(tex, u0, v0, u1, v1))) d = {tex, u0, v0, u1, v1};
}

static float armorFrac(const BattleMech* m, int loc) {
	const auto& a = m->armor[loc];
	return a.maxArmor > 0 ? static_cast<float>(a.curArmor) / static_cast<float>(a.maxArmor) : 0.0f;
}

static float pilotRadarRange(const BattleMech* mech) {
	const auto& row = mc2::render_view::hud().mover(mech);
	return radarRange(mw4SensorMission(), row.sensorRange, row.sensorBroken);
}

// The MechWarrior 4 display: reads the same values the standard panels read and hands them to pilot_hud_mw4.cpp as plain numbers.
static void drawMw4Display(ImDrawList* dl, ImVec2 org, float Wv, float Hv, ImVec2 ret, bool lockOn, ImVec4 lockBox) {
	BattleMech* me = g.mech;
	Mw4Frame f;
	f.radarRangeM = pilotRadarRange(me);
	const glm::vec2 hd = torsoHeading(me);
	const glm::vec3 mp = me->getPosition();
	const float wupm = worldUnitsPerMeter;
	f.headingDeg = std::atan2(hd.x, hd.y) * 57.29577951f;
	const glm::vec2 rgt(hd.y, -hd.x);
	auto blip = [&](float dx, float dy, char kind) {   // world offsets (units) into the own frame (metres, right / ahead)
		if (f.nBlips < 96) f.blips[f.nBlips++] = {(dx * rgt.x + dy * rgt.y) / wupm, (dx * hd.x + dy * hd.y) / wupm, kind};
	};
	const auto& hud = mc2::render_view::hud();
	for (const auto& pin : hud.fieldMarkers) {
		const float dx = pin.position.x - mp.x, dy = pin.position.y - mp.y;
		if (f.nBlips < 96) {
			blip(dx, dy, pin.primary ? 'o' : 'n');
			f.blips[f.nBlips - 1].label = pin.markerText.c_str();
		}
		if (!pin.primary) continue;
		f.hasObjective = true;
		f.objRelDeg = relBearingDeg(dx, dy, hd.x, hd.y);
		f.objMeters = std::sqrt(dx * dx + dy * dy) / wupm;
		std::snprintf(f.objName, sizeof f.objName, "%s", pin.description.c_str());
	}
	if (!f.hasObjective) for (const auto& row : hud.objectives) {   // fallback for missions without a selected field marker
		if (!row.visible || !row.active || row.hidden || (f.hasObjective && !row.primary)) continue;
		const float dx = row.position.x - mp.x, dy = row.position.y - mp.y;
		f.hasObjective = true;
		f.objRelDeg = relBearingDeg(dx, dy, hd.x, hd.y);
		f.objMeters = std::sqrt(dx * dx + dy * dy) / wupm;
		mw4DisplayName(f.objName, sizeof f.objName, !row.description.empty() ? std::string_view(row.description) : std::string_view(row.markerText));
		if (row.primary) { blip(dx, dy, 'o'); break; }
	}
	for (long i = 0, n = ObjectManager->getNumMovers(); i < n; ++i) {
		MoverPtr o = ObjectManager->getMover(i);
		if (!o || o == me || o->sensorHiddenByScript() || !liveContact(o->isDestroyed(), o->isDisabled(), o->getExists())) continue;
		const bool foe = o->isEnemy(me->getTeam());
		if (foe && !o->contactView.blip) continue;
		const float odx = o->getPosition().x - mp.x, ody = o->getPosition().y - mp.y;
		if (!mw4BlipInRange((odx * rgt.x + ody * rgt.y) / wupm, (odx * hd.x + ody * hd.y) / wupm, f.radarRangeM)) continue;   // out of range: no slot
		blip(o->getPosition().x - mp.x, o->getPosition().y - mp.y, foe ? 'e' : 'f');
	}
	const int cap = me->heatState.capacity > 0 ? me->heatState.capacity : mc2::heat::capacityMilli(30, 0);
	f.heatFrac = static_cast<float>(g.heatMilli) / static_cast<float>(cap);
	f.heatPct = static_cast<int>(f.heatFrac * 100.0f + 0.5f);
	f.shutdown = g.shutdown;
	f.hasJets = me->canJump(); f.inFlight = me->inJump;
	f.throttle = std::fabs(g.state.throttle); f.reverse = g.state.throttle < 0.0f;
	f.kph = mpsToKph(actualMps(me, 1.0f / 30.0f));
	f.numGroups = kNumGroups;
	f.nWeapons = std::min(g.groups.n, 16);
	for (int i = 0; i < f.nWeapons; ++i) {
		fillMw4Weapon(f.weapons[i], me, me->numOther + i);
		f.weapons[i].groupMask = g.groups.mask[i];
	}
	if (g.tick - g.lastFireTick < 30) f.firingGroup = g.lastFireGroup;
	for (int i = 0; i < ObjectManager->numMechs && f.nLance < 8; ++i) {
		BattleMech* m = ObjectManager->getMech(i);
		if (!m || !Team::home || m->getTeamId() != Team::home->getId()) continue;
		Mw4Roster& r = f.lance[f.nLance++];
		MechWarriorPtr pl = m->getPilot();
		mw4DisplayName(r.name, sizeof r.name, pl && pl->getName() ? pl->getName() : "");
		mw4DisplayName(r.mech, sizeof r.mech, m->getVariantName() ? m->getVariantName() : "MECH");
		r.me = m == me; r.dead = m->isDestroyed() || m->isDisabled() || (pl && pl->hasEjected());
	}
	GameObjectPtr shown = g.lockTarget ? g.lockTarget : s_frame.aimTarget();
	f.hasTarget = shown != nullptr; f.targetLocked = g.lockTarget != nullptr;
	f.targetMeters = g.lockTarget ? g.lockMeters : s_frame.aimMeters;
	if (shown) {
		mw4DisplayName(f.targetName, sizeof f.targetName, shown->getName() ? shown->getName() : "TARGET");
		if (BattleMech* tm = dynamic_cast<BattleMech*>(shown)) {
			mw4DisplayName(f.targetName, sizeof f.targetName, tm->getIfaceName() ? tm->getIfaceName() : "MECH");
			fillMw4Doll(f.targetDoll, iconFor(s_tgtIcon, tm), false);
			f.nTargetWeapons = static_cast<int>(std::min<long>(tm->numWeapons, 8));
			for (int i = 0; i < f.nTargetWeapons; ++i) fillMw4Weapon(f.targetWeapons[i], tm, tm->numOther + i);
		}
	}
	mw4DisplayName(f.ownName, sizeof f.ownName, me->getIfaceName() ? me->getIfaceName() : "MECH");
	fillMw4Doll(f.ownFront, iconFor(s_ownIcon, me), false);
	static const int kFront[8] = {MECH_ARMOR_LOCATION_HEAD, MECH_ARMOR_LOCATION_CTORSO, MECH_ARMOR_LOCATION_LTORSO, MECH_ARMOR_LOCATION_RTORSO, MECH_ARMOR_LOCATION_LARM, MECH_ARMOR_LOCATION_RARM, MECH_ARMOR_LOCATION_LLEG, MECH_ARMOR_LOCATION_RLEG};
	static const int kRear[8] = {-1, MECH_ARMOR_LOCATION_RCTORSO, MECH_ARMOR_LOCATION_RLTORSO, MECH_ARMOR_LOCATION_RRTORSO, -1, -1, -1, -1};
	for (int i = 0; i < 8; ++i) {
		f.armorFront[i] = armorFrac(me, kFront[i]);
		if (kRear[i] >= 0) f.armorRear[i] = armorFrac(me, kRear[i]);
	}
	f.retX = ret.x; f.retY = ret.y;
	f.torsoDeg = g.state.torsoDeg; f.torsoLimitDeg = g.torsoLimitDeg; f.pitchNorm = s_frame.pitchNorm;
	f.aimValid = s_frame.aimValid; f.aimMeters = s_frame.aimMeters; f.fireWarning = s_frame.fireWarning;
	f.locked = lockOn; f.lockX0 = lockBox.x; f.lockY0 = lockBox.y; f.lockX1 = lockBox.z; f.lockY1 = lockBox.w;
	f.missileLock = g.mlock.locked; f.noLock = g.tick - g.noLockTick < 20; f.blocked = g.blocked;
	drawMw4Hud(dl, org.x, org.y, Wv, Hv, f);
	if (g.tick - g.orderMsgTick < 90 && g.orderMsgOrder != LanceOrder::None) {   // the lance order just given, confirmed under the heading strip
		const char* what = g.orderMsgOrder == LanceOrder::Follow ? "FOLLOW ME" : g.orderMsgOrder == LanceOrder::Move ? "MOVE TO RETICLE" : g.orderMsgOrder == LanceOrder::Attack ? "ATTACK MY LOCK" : g.orderMsgOrder == LanceOrder::Free ? "FREE FIRE" : "HOLD POSITION";
		const Mw4Layout L = makeMw4Layout(Wv, Hv, f.nWeapons);
		const float fz = 16.0f * L.u;
		const ImVec2 sz = ImGui::GetFont()->CalcTextSizeA(fz, 1e9f, 0.0f, what);
		dl->AddText(ImGui::GetFont(), fz, ImVec2(org.x + L.heading.x + (L.heading.w - sz.x) * 0.5f, org.y + L.heading.y + L.heading.h + 4.0f * L.u), g.orderMsgSent < 0 ? IM_COL32(255, 130, 100, 245) : IM_COL32(110, 255, 110, 245), what);
	}
}

static std::shared_ptr<const cockpit::Model> loadInterior(const std::string& path) {
	const auto entry = mc2::vfs::lookup(path);
	if (!entry || entry->provider != mc2::vfs::Provider::Mod) return {};
	File file;
	if (file.open(path.c_str()) != NO_ERR || !file.getLength() || file.getLength() > (64u << 20)) return {};
	std::vector<uint8_t> bytes(file.getLength());
	if (file.read(bytes.data(), static_cast<long>(bytes.size())) != static_cast<long>(bytes.size())) return {};
	auto model = cockpit::parseGlb(bytes);
	if (!model) {
		mc2::fmt::print_out("[COCKPIT] {} skipped: {}\n", path, model.error());
		return {};
	}
	return std::make_shared<cockpit::Model>(std::move(*model));
}

static void queueInterior(BattleMech* mech) {
	// A stand-in type can name a different mech. Use the same override as BattleMech::rederiveHeatCapacity.
	const char* type = mech->getObjectType() ? mech->getObjectType()->getAppearanceTypeName() : nullptr;
	static cockpit::InteriorCache cache;
	const auto& model = cache.resolve(mech->chassisStem, type, mc2::vfs::generation(), loadInterior);
	if (!model) return;

	const auto light = eye->currentLighting();
	const auto direction = camera::eyeDirection({light.sunDir[0], light.sunDir[1], light.sunDir[2]}, s_frame.yawDeg, -s_frame.pitchDeg);
	cockpit::Frame frame{model, {direction.x, direction.y, direction.z}};
	frame.focal = 1.0f / std::tan(camera::rad(camera::kCockpitFovDeg * 0.5f));
	for (int i = 0; i < 3; ++i) {
		frame.sun[i] = light.sun[i] / 255.0f;
		frame.sky[i] = light.amb[i] / 255.0f;
	}
	cockpit::queueFrame(std::move(frame));
}

void drawHud(GameTacMap* radarSource) {
	if (s_hudLive) validateSessionPresentation();   // without a mech the tick may be in flight (early kick): the session is the tick's
	if (s_hudLive && s_frame.view == View::Cockpit && s_cockpitBodyMech && s_cockpitBodyMech == s_frame.mech && s_frame.mech == g.mech && eye && mc2::options::current().cockpitFrame)
		queueInterior(g.mech);
	// The pilot HUD lives in ImGui's foreground draw list, which is drawn after every ImGui window: over the in-mission menu and its
	// ABORT / EXIT confirm dialog (owner 2026-12-07: "the reticle draws over the exit menu yes/no"). While any of them is up the pilot
	// yields the screen whole (reticle, lock ring, range text, panels); the menu path already hands keys and pointer back.
	static bool s_hidden = false;
	const bool hide = s_menuOpen || (ImGui::GetCurrentContext() && ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel));
	if (hide != s_hidden) { s_hidden = hide; mc2::fmt::print_out("[PILOT v1] tick={} event=hud_hidden menu={} popup={}\n", s_hudTick, s_menuOpen ? 1 : 0, (!s_menuOpen && hide) ? 1 : 0); }
	if (hide) return;
	if (mc2::net::active() && requested() && std::chrono::steady_clock::now() < s_netNoticeUntil && ImGui::GetCurrentContext()) {
		const ImGuiViewport* v = ImGui::GetMainViewport();
		const float fz = 18.0f * v->Size.y / 1080.0f;
		const char* msg = "Pilot mode is not available in multiplayer";
		const ImVec2 sz = ImGui::GetFont()->CalcTextSizeA(fz, 1e9f, 0.0f, msg);
		const ImVec2 p(v->Pos.x + (v->Size.x - sz.x) * 0.5f, v->Pos.y + v->Size.y * 0.08f);
		ImDrawList* nd = ImGui::GetForegroundDrawList();
		nd->AddText(ImGui::GetFont(), fz, ImVec2(p.x + 1, p.y + 1), IM_COL32(0, 0, 0, 200), msg);
		nd->AddText(ImGui::GetFont(), fz, p, IM_COL32(120, 255, 140, 240), msg);
	}
	if (enabled() && (!s_hudLive || !s_hudMech) && ImGui::GetCurrentContext() && !mc2::render_view::hud().ended) {   // never over another page (results)
		if (s_pilotHint || s_noMechBanner) {
			const ImGuiViewport* v = ImGui::GetMainViewport();
			const float fz = 18.0f * v->Size.y / 1080.0f;
			namespace gpad = gos::gamepad;
			const int takeSrc = gpad::g_bindings.src[static_cast<size_t>(gpad::kTakeMech)];
			const bool takeUsable = takeSrc >= 0 && takeSrc < gpad::kSourceCount && gpad::takeMechTacticalEligible(gpad::g_bindings, takeSrc);   // a trigger or a tactical button cannot take a mech from this view
			char hintBuf[96];
			const char* msg = mc2::pilot::pilotHintText(s_noMechBanner, gpad::state().connected, takeUsable ? gpad::sourceLabel(takeSrc) : nullptr, hintBuf);
			const ImVec2 sz = ImGui::GetFont()->CalcTextSizeA(fz, 1e9f, 0.0f, msg);
			const ImVec2 p(v->Pos.x + (v->Size.x - sz.x) * 0.5f, v->Pos.y + v->Size.y * 0.08f);
			ImDrawList* nd = ImGui::GetForegroundDrawList();
			nd->AddText(ImGui::GetFont(), fz, ImVec2(p.x + 1, p.y + 1), IM_COL32(0, 0, 0, 200), msg);
			nd->AddText(ImGui::GetFont(), fz, p, IM_COL32(120, 255, 140, 240), msg);
		}
	}
	if (!s_hudLive) return;
	mc2::overlap::assertSimQuiescent("pilot::drawHud live");   // before any read of g.mech: the live HUD may never overlap a tick (MC2_SIM_OVERLAP_AUDIT=2 fences kick to join)
	if (!enabled() || !s_hudMech || !g.mech || s_frame.mech != g.mech || s_frame.view == View::Tactical || !ImGui::GetCurrentContext() || !eye || mc2::render_view::hud().ended || Camera::inMovieMode) return;   // the mission has ended: the results screen owns the picture; the black film bands of a mission start or film are still open: the display waits
	ImDrawList* dl = ImGui::GetForegroundDrawList();
	const ImGuiViewport* vp = ImGui::GetMainViewport();
	const float W = vp->Size.x, H = vp->Size.y;
	const float sx = W / static_cast<float>(std::max<long>(Environment.screenWidth, 1)), sy = H / static_cast<float>(std::max<long>(Environment.screenHeight, 1));
	// Every HUD rectangle is laid out in the part of the window the player can see (the window clipped to its display), like the video panel.
	float visL = 0.0f, visT = 0.0f, visR = 1.0f, visB = 1.0f;
	gos_GetVisibleRectFractions(&visL, &visT, &visR, &visB);
	const ImVec2 org(vp->Pos.x + visL * W, vp->Pos.y + visT * H);
	const float Wv = std::max(1.0f, (visR - visL) * W);
	const float Hv = std::max(1.0f, (visB - visT) * H);
	const float u = Hv / 1080.0f;   // HUD scale: authored at 1080p
	const ImU32 ok = IM_COL32(90, 255, 120, 235), bad = IM_COL32(255, 70, 60, 235), shadow = IM_COL32(0, 0, 0, 170);
	const ImU32 col = s_frame.fireWarning ? bad : ok;
	const float fs = std::max(15.0f * u, 12.0f);   // text size scales with the window height like the rest of the HUD (the default font is 13 px), never under 12 px (small labels at 1280x800)
	auto text = [&](ImVec2 p, ImU32 cc, std::string_view s) { if (s.empty()) return; dl->AddText(ImGui::GetFont(), fs, ImVec2(p.x + 1, p.y + 1), shadow, s.data(), s.data() + s.size()); dl->AddText(ImGui::GetFont(), fs, p, cc, s.data(), s.data() + s.size()); };
	auto toScreen = [&](glm::vec3 w, ImVec2& out) {
		Stuff::Vector4D sc{};
		if (!eye->projectForScreenXY(w, sc)) return false;
		out = ImVec2(vp->Pos.x + sc.x * sx, vp->Pos.y + sc.y * sy);
		return true;
	};
	// Project a screen-vertical diameter. A world-vertical segment collapses
	// to a point when looking straight up at a helicopter.
	const auto bracketEnds = [&](GameObjectPtr o, ImVec2& foot, ImVec2& head) {
		const glm::vec3 c = aimCentre(o);
		const auto up = camera::screenUp(s_frame.pitchDeg, s_frame.yawDeg);
		const glm::vec3 half = world(camera::mul(up, 0.85f * (fallen(o) ? kProneHalfHeightM : kMechSphereMeters)));
		if (toScreen(c - half, foot) && toScreen(c + half, head)) return true;
		// A close hull can span the window. Only the actual ray contact
		// can supply a fallback when even the centre is outside the view.
		ImVec2 mid;
		if (!toScreen(c, mid) && (o != s_frame.aimTarget() || !toScreen(s_frame.point, mid))) return false;
		foot = ImVec2(mid.x, mid.y + 0.25f * Hv);
		head = ImVec2(mid.x, mid.y - 0.25f * Hv);
		return true;
	};
	if (g.mech && s_frame.view == View::Chase) {   // proof trace: where the mech's cockpit node lands on screen (fractions of the window) and the eye the engine actually used
		ImVec2 ms(0, 0);
		auto* ap = g.mech->getAppearance();
		const glm::vec3 n = ap ? ap->getNodeNamePosition("cockpit") : glm::vec3(0.0f);
		const bool onScr = ap && toScreen(n, ms);
		const glm::vec3 eyePos = eye->getCameraOrigin();
		mc2::fmt::print_out("[PILOTCAM v1] screen mech_node_ok={} fx={:.3f} fy={:.3f} node_z={:.1f} eye_phys=({:.1f},{:.1f},{:.1f}) shiftZ={:.1f} jump={}\n", onScr ? 1 : 0, (ms.x - vp->Pos.x) / W, (ms.y - vp->Pos.y) / H, n.z, eyePos.x, eyePos.y, eyePos.z, eye->getCameraShiftZ(), (ap && ap->isInJump()) ? 1 : 0);
	}
	// Reticle: where the shots go (the ray's impact point), so it sits on whatever the mech would hit.
	ImVec2 c(vp->Pos.x + W * 0.5f, vp->Pos.y + H * 0.5f);
	// The default centre is not evidence of a successful projection. Report
	// a failed projection as aimValid=0 in the F9 trace used for the 1% check.
	const bool projected = s_frame.aimValid && toScreen(s_frame.point, c);
	if (mc2::gate::get<"MC2_DEV">() && userInput) {   // dev proof (F9 toggles): magenta cross = the raw pointer, yellow cross = screen centre (camera axis); reticle position is logged next to them
		static bool s_on = false, s_prev = false;
		const bool k = userInput->getKeyDown(KEY_F9);
		if (k && !s_prev) s_on = !s_on;
		s_prev = k;
		if (s_on) {
			const ImVec2 m(vp->Pos.x + userInput->normMouseX() * W, vp->Pos.y + userInput->normMouseY() * H);
			const ImVec2 ctr(vp->Pos.x + W * 0.5f, vp->Pos.y + H * 0.5f);
			auto cross = [&](ImVec2 p, ImU32 cc) { dl->AddLine(ImVec2(p.x - 18, p.y), ImVec2(p.x + 18, p.y), cc, 2.0f); dl->AddLine(ImVec2(p.x, p.y - 18), ImVec2(p.x, p.y + 18), cc, 2.0f); };
			cross(m, IM_COL32(255, 0, 255, 255));
			cross(ctr, IM_COL32(255, 255, 0, 255));
			static long s_n = 0;
			if (++s_n % 20 == 0)
				mc2::fmt::print_out("[PILOT v1] event=reticle_dbg view={} W={:.0f} H={:.0f} ret={:.1f},{:.1f} mouse={:.1f},{:.1f} axis={:.1f},{:.1f} aimValid={} aimM={:.1f}\n", static_cast<int>(s_frame.view), W, H, c.x - vp->Pos.x, c.y - vp->Pos.y, m.x - vp->Pos.x, m.y - vp->Pos.y, ctr.x - vp->Pos.x, ctr.y - vp->Pos.y, projected ? 1 : 0, s_frame.aimMeters);
		}
	}
	if (mw4DisplayWanted()) {   // the MechWarrior 4 display replaces the standard panels whole (pilot_hud_mw4.cpp)
		bool lockOn = false;
		ImVec4 box(0, 0, 0, 0);
		if (g.lockTarget) {
			ImVec2 foot, head;
			if (bracketEnds(g.lockTarget, foot, head)) {
				const float hh = std::max(std::fabs(foot.y - head.y), 18.0f * u), top = std::min(foot.y, head.y), hw = hh * 0.55f;
				lockOn = true; box = ImVec4(foot.x - hw, top, foot.x + hw, top + hh);
			}
		}
		drawMw4Display(dl, org, Wv, Hv, c, lockOn, box);
		return;
	}
	const float r = 14.0f * u, gap = 5.0f * u, arm = 12.0f * u;
	auto line2 = [&](ImVec2 a, ImVec2 b, ImU32 cc, float th) { dl->AddLine(ImVec2(a.x + 1, a.y + 1), ImVec2(b.x + 1, b.y + 1), shadow, th + 1.0f); dl->AddLine(a, b, cc, th); };
	dl->AddCircle(ImVec2(c.x + 1, c.y + 1), r, shadow, 28, 3.0f * u);
	dl->AddCircle(c, r, col, 28, 2.0f * u);
	line2({c.x - r - arm, c.y}, {c.x - r + gap * 0.0f, c.y}, col, 2.0f * u);
	line2({c.x + r, c.y}, {c.x + r + arm, c.y}, col, 2.0f * u);
	line2({c.x, c.y + r}, {c.x, c.y + r + arm}, col, 2.0f * u);
	if (g.mlock.locked) {   // missile lock held: a solid outer ring and a LOCK tag
		const ImU32 lk = IM_COL32(255, 70, 60, 250);
		dl->AddCircle(c, r + 8.0f * u, lk, 32, 3.0f * u);
		text(ImVec2(c.x - hudWidth("LOCK", fs) / 2, c.y - r - 30.0f * u), lk, "LOCK");
	} else if (g.mlock.dwell > 0) {   // acquiring: an arc that closes over the 0.5 s dwell
		const float fr = std::clamp(static_cast<float>(g.mlock.dwell) / static_cast<float>(kLockDwellTicks), 0.0f, 1.0f);
		dl->PathArcTo(c, r + 8.0f * u, -1.5707963f, -1.5707963f + 6.2831853f * fr, 32);
		dl->PathStroke(IM_COL32(255, 190, 60, 240), 0, 3.0f * u);
	}
	if (g.tick - g.noLockTick < 20) text(ImVec2(c.x - hudWidth("NO LOCK", fs) / 2, c.y + r + arm + fs + 6 * u), IM_COL32(255, 190, 60, 240), "NO LOCK");
	if (s_frame.fireWarning) {
		line2({c.x - r * 0.7f, c.y - r * 0.7f}, {c.x + r * 0.7f, c.y + r * 0.7f}, bad, 3.0f * u);
		const float width = ImGui::GetFont()->CalcTextSizeA(fs, 1e9f, 0.f, s_frame.fireWarning).x;
		text(ImVec2(c.x - width * 0.5f, c.y + r + arm + 4.0f * u), bad, s_frame.fireWarning);
	}
	{   // range ticks round the ring, and a ready pip per weapon group (lit = every member recycled and working, amber = recycling, dim = empty group)
		for (int k = 0; k < 12; ++k) {
			const float an = k * 0.5235988f, c0 = std::cos(an), s0 = std::sin(an), len = (k % 3 == 0) ? 7.0f : 4.0f;
			dl->AddLine(ImVec2(c.x + c0 * (r + 2.0f * u), c.y + s0 * (r + 2.0f * u)), ImVec2(c.x + c0 * (r + 2.0f * u + len * u), c.y + s0 * (r + 2.0f * u + len * u)), col, 1.5f * u);
		}
		for (int q = 0; q < kNumGroups; ++q) {
			int members = 0, ready = 0;
			for (int i = 0; i < g.groups.n; ++i) {
				if (!(g.groups.mask[i] & (1u << q))) continue;
				++members;
				const long w = g.mech->numOther + i;
				if (g.mech->inventory[w].disabled || !g.mech->inventory[w].health || g.mech->getWeaponShots(w) == 0) continue;
				if (g.mech->inventory[w].readyTime - mc2::render_view::clock().scenarioTime <= 0.0f) ++ready;
			}
			const ImU32 pc = members == 0 ? IM_COL32(60, 70, 62, 160) : ready == members ? IM_COL32(90, 240, 120, 245) : IM_COL32(240, 170, 50, 235);
			const ImVec2 p0(c.x + r + arm + 10.0f * u, c.y - 22.0f * u + q * 12.0f * u);
			dl->AddRectFilled(p0, ImVec2(p0.x + 9.0f * u, p0.y + 9.0f * u), pc);
			dl->AddRect(p0, ImVec2(p0.x + 9.0f * u, p0.y + 9.0f * u), IM_COL32(0, 0, 0, 220), 0.0f, 0, 1.0f * u);
		}
	}
	HudLayout L = makeHudLayout(Wv, Hv);
	for (auto* rect : {&L.ownDoll, &L.targetInfo, &L.roster, &L.compass, &L.weaponTable}) {
		rect->x += org.x;
		rect->y += org.y;
	}
	const ImVec2 ic(L.ownDoll.x + 44 * u, L.ownDoll.y - 68 * u);
	{   // torso-vs-legs indicator: the legs point up, the torso needle swings by the twist angle (limit ticks at the chassis limit)
		const float ir = 38.0f * u, lim = glm::radians(g.torsoLimitDeg), tw = glm::radians(g.state.torsoDeg);
		dl->AddCircleFilled(ic, ir + 3.0f * u, IM_COL32(0, 0, 0, 120), 28);
		dl->AddCircle(ic, ir, IM_COL32(120, 160, 130, 200), 28, 1.5f * u);
		line2({ic.x, ic.y + ir * 0.35f}, {ic.x, ic.y - ir}, IM_COL32(120, 190, 255, 230), 3.0f * u);   // legs heading
		for (int sgn = -1; sgn <= 1; sgn += 2) line2({ic.x + std::sin(sgn * lim) * ir * 0.8f, ic.y - std::cos(sgn * lim) * ir * 0.8f}, {ic.x + std::sin(sgn * lim) * ir, ic.y - std::cos(sgn * lim) * ir}, IM_COL32(255, 200, 60, 220), 2.0f * u);
		line2(ic, {ic.x + std::sin(-tw) * ir * 0.9f, ic.y - std::cos(-tw) * ir * 0.9f}, col, 2.5f * u);   // torso heading (twist left = needle left)
		char tb[24]; std::snprintf(tb, sizeof(tb), "TORSO %+.0f", g.state.torsoDeg);
		text(ImVec2(ic.x - hudWidth(tb, fs) / 2, ic.y + ir + 6.0f * u), IM_COL32(200, 235, 205, 235), tb);
	}
	if (g.torsoLimitDeg > 1.0f && std::fabs(g.state.torsoDeg) >= g.torsoLimitDeg - 1.0f)
		text({c.x - hudWidth("TWIST LIMIT", fs) / 2, c.y - r - arm - 24 * u - (g.mlock.locked ? fs + 2 * u : 0)},
			IM_COL32(255, 200, 60, 240), "TWIST LIMIT");
	// World-space brackets: the locked target (red, with a LOCK tag) and what the reticle ray strikes (yellow).
	auto bracketOf = [&](GameObjectPtr o, ImU32 tc, std::string_view tag, float meters) {
		ImVec2 foot, head;
		if (!bracketEnds(o, foot, head)) return;
		const float hh = std::max(std::fabs(foot.y - head.y), 18.0f * u);
		const float top = std::min(foot.y, head.y);
		const float hw = hh * 0.55f, cx = foot.x, bot = top + hh, k = hh * 0.22f;
		auto corner = [&](float x, float y, float dx, float dy) { line2({x, y}, {x + dx * k, y}, tc, 2.0f * u); line2({x, y}, {x, y + dy * k}, tc, 2.0f * u); };
		corner(cx - hw, top, 1, 1); corner(cx + hw, top, -1, 1); corner(cx - hw, bot, 1, -1); corner(cx + hw, bot, -1, -1);
		const auto tail = std::format("  {:.0f} m", meters);
		const auto name = fitText(o->getName() ? o->getName() : "TARGET", Wv - hudWidth(tag, fs) - hudWidth(tail, fs) - 8 * u, fs);
		const auto label = std::format("{}{}{}", tag, name, tail);
		const float x = std::clamp(cx - hw, org.x, org.x + std::max(0.0f, Wv - hudWidth(label, fs) - 1));
		const float y = bot + 4 * u + fs < org.y + Hv ? bot + 4 * u : top - fs - 4 * u;
		text({x, std::clamp(y, org.y, org.y + std::max(0.0f, Hv - fs - 1))}, tc, label);
	};
	if (g.lockTarget) bracketOf(g.lockTarget, IM_COL32(255, 70, 60, 245), "LOCK ", g.lockMeters);
	if (radarSource) {   // bottom-centre radar: the tactical map rotated heading-up with a view cone (the torso heading is up, the cone is the aim arc)
		const HudRect& rr = L.radar;
		const float rsz = rr.w * 0.78f, rx = org.x + rr.x + (rr.w - rsz) * 0.5f, ry = org.y + rr.y + rr.h - rsz + 20.0f * u, rangeM = pilotRadarRange(g.mech);   // smaller and at the screen edge: the chase view's 'Mech stands whole above it
		const glm::vec2 hd = torsoHeading(g.mech);
		radarSource->drawPilotRadar(dl, rx, ry, rsz, g.mech->getPosition(), hd, rangeM, 35.0f);
		if (mc2::options::current().iffShapes) drawPilotRadarCues(dl, rx, ry, rsz, g.mech->getPosition(), hd, rangeM);
	}
	drawOwnPanel(dl, L, g.mech, fs, shadow);
	const int rosterRows = drawRoster(dl, L, g.mech, fs, shadow);
	drawCompass(dl, L, g.mech, torsoHeading(g.mech), g.lockTarget, fs, shadow);
	{
		const bool order = g.tick - g.orderMsgTick < 90 && g.orderMsgOrder != LanceOrder::None;
		const float pinH = mc2::render_view::hud().fieldFocus() ? fs + 6 * u : 0;
		const float below = L.compass.y + L.compass.h;
		GameObjectPtr shown = g.lockTarget ? g.lockTarget : s_frame.aimTarget();
		if (ControlGui::instance && ControlGui::instance->isMoviePlaying()) {
			if (shown) L.targetInfo.y += 136 * u;
			else {
				L.targetInfo.x = L.compass.x + (L.compass.w - L.targetInfo.w) / 2;
				L.targetInfo.y = below + 40 * u + (order ? pinH : 0);
			}
		}
		drawTargetPanel(dl, L, shown, g.lockTarget ? g.lockMeters : s_frame.aimMeters, g.lockTarget != nullptr, fs, shadow);
		if (order) {
			char msg[96];
			const char* what = g.orderMsgOrder == LanceOrder::Follow ? "FOLLOW ME" : g.orderMsgOrder == LanceOrder::Move ? "MOVE TO RETICLE" : g.orderMsgOrder == LanceOrder::Attack ? "ATTACK MY LOCK" : g.orderMsgOrder == LanceOrder::Free ? "FREE FIRE" : "HOLD POSITION";
			if (g.orderMsgSent < 0) std::snprintf(msg, sizeof msg, "LANCE: %s - REFUSED (%s)", what, g.orderMsgOrder == LanceOrder::Attack ? "no lock" : "no reticle point");
			else std::snprintf(msg, sizeof msg, "LANCE: %s  (%d mech%s)", what, g.orderMsgSent, g.orderMsgSent == 1 ? "" : "s");
			const float mfs = fs * 1.15f;
			const ImVec2 sz = ImGui::GetFont()->CalcTextSizeA(mfs, 1e9f, 0.0f, msg);
			const ImVec2 p(L.compass.x + (L.compass.w - sz.x) / 2, below + 8 * u + pinH);
			dl->AddRectFilled(ImVec2(p.x - 8.0f * u, p.y - 3.0f * u), ImVec2(p.x + sz.x + 8.0f * u, p.y + sz.y + 3.0f * u), IM_COL32(0, 0, 0, 140));
			dl->AddText(ImGui::GetFont(), mfs, ImVec2(p.x + 1, p.y + 1), shadow, msg);
			dl->AddText(ImGui::GetFont(), mfs, p, g.orderMsgSent < 0 ? IM_COL32(255, 130, 100, 245) : IM_COL32(150, 255, 170, 245), msg);
		}
	}
	if (auto* contact = s_frame.aimTarget()) {
		if (contact != g.lockTarget) bracketOf(contact, IM_COL32(255, 200, 60, 240), "", s_frame.aimMeters);
	} else if (s_frame.aimValid) {
		char buf[32];
		std::snprintf(buf, sizeof(buf), "%.0f m", s_frame.aimMeters);
		text(ImVec2(c.x + (s_frame.fireWarning ? 90.f : 50.f) * u, c.y + 27.0f * u), IM_COL32(150, 255, 170, 230), buf);   // clear the group pips and longer range warnings
	}
	// Readouts, bottom-left: speed, throttle bar, heat bar, armour.
	const float bw = 250.0f * u, bh = 20.0f * u, bx = org.x + Wv * 0.5f - bw - 150.0f * u, by = org.y + Hv - 110.0f * u;   // speed block: left of the (future) bottom-centre radar, as in the owner's layout reference
	const float hx = org.x + Wv * 0.5f + 150.0f * u;   // heat / armour block: right of it
	float barX = bx, barW = bw;
	auto bar = [&](float y, float frac, ImU32 cc, std::string_view label, std::string_view val) {
		dl->AddRectFilled(ImVec2(barX - 2, y - 2), ImVec2(barX + barW + 2, y + bh + 2), IM_COL32(0, 0, 0, 150));
		dl->AddRectFilled(ImVec2(barX, y), ImVec2(barX + barW * std::clamp(frac, 0.0f, 1.0f), y + bh), cc);
		// white on a black outline: readable on the yellow, orange and green fills as well as on the empty part of the bar
		auto outlined = [&](ImVec2 p, std::string_view s) {
			if (s.empty()) return;
			for (const ImVec2 d : {ImVec2(-1, 0), ImVec2(1, 0), ImVec2(0, -1), ImVec2(0, 1), ImVec2(-1, -1), ImVec2(1, 1), ImVec2(-1, 1), ImVec2(1, -1)})
				dl->AddText(ImGui::GetFont(), fs, ImVec2(p.x + d.x, p.y + d.y), IM_COL32(0, 0, 0, 255), s.data(), s.data() + s.size());
			dl->AddText(ImGui::GetFont(), fs, p, IM_COL32(255, 255, 255, 255), s.data(), s.data() + s.size());
		};
		outlined(ImVec2(barX + 6.0f * u, y + 2.0f * u), label);
		outlined(ImVec2(barX + barW - 6 * u - hudWidth(val, fs), y + 2.0f * u), val);
	};
	char val[48];
	const float spd = actualMps(g.mech, 1.0f / 30.0f);   // m/s (the sim runs at 30 Hz)
	std::snprintf(val, sizeof(val), "SPEED %.0f km/h", mpsToKph(spd));
	if (g.blocked) {
		const float radarLeft = org.x + L.radar.x + 0.11f * L.radar.w;
		text({(bx + bw + radarLeft - hudWidth("BLOCKED", fs)) / 2, by + 2 * u}, IM_COL32(255, 90, 60, 250), "BLOCKED");
	}
	bar(by, std::fabs(g.state.throttle), IM_COL32(60, 180, 255, 210), g.state.throttle < 0.0f ? "REVERSE" : "THROTTLE", val);
	{   // target speed the throttle asks for, and the top speed tick on the bar
		// The appearance's velocity of a gesture ramps with the animation frame (zero while standing), so the top speeds come from the type's end velocities.
		const float runMps = gestureTopSpeed(g.mech, GestureRun, g.mech->calcMaxSpeed());
		const float walkMps = gestureTopSpeed(g.mech, GestureWalk, runMps);
		const float tgt = targetSpeedMps(g.state.throttle, g.mech->canRun(), walkMps, runMps);
		char tv[64];
		std::snprintf(tv, sizeof(tv), "SET SPEED %.0f   MAX %.0f km/h", mpsToKph(tgt), mpsToKph(runMps));
		text(ImVec2(bx + 6.0f * u, by - 20.0f * u), IM_COL32(170, 220, 255, 235), tv);
	}
	const int cap = g.mech->heatState.capacity > 0 ? g.mech->heatState.capacity : mc2::heat::capacityMilli(30, 0);
	const float hf = static_cast<float>(g.heatMilli) / static_cast<float>(cap);
	std::snprintf(val, sizeof(val), "%.0f%%", hf * 100.0f);
	barX = hx;
	barW = std::min(bw, L.weaponTable.x - 8 * u - 2 - hx);
	bar(by, hf, hf > 0.8f ? IM_COL32(255, 80, 50, 220) : IM_COL32(255, 170, 40, 210), g.shutdown ? "HEAT  SHUTDOWN" : "HEAT", val);
	float armor = 0.0f, armorMax = 0.0f;
	for (int i = 0; i < NUM_MECH_ARMOR_LOCATIONS; ++i) { armor += g.mech->armor[i].curArmor; armorMax += g.mech->armor[i].maxArmor; }
	std::snprintf(val, sizeof(val), "%.0f%%", armorMax > 0.0f ? 100.0f * armor / armorMax : 0.0f);
	bar(by + 30.0f * u, armorMax > 0.0f ? armor / armorMax : 0.0f, IM_COL32(120, 220, 120, 200), "ARMOR", val);
	if (!g.shutdown && hf > 0.8f) text(ImVec2(hx, by - 20.0f * u), IM_COL32(255, 80, 50, 240), "HEAT WARNING");
	{   // Jump jets: the sim has no fuel or recharge model (a hop is allowed whenever the mech can jump and is not already in the air), so the gauge shows availability only.
		const bool jets = g.mech->canJump(), air = g.mech->inJump;
		text(ImVec2(bx + 90.0f * u, by + 32.0f * u), !jets ? IM_COL32(120, 130, 120, 200) : (air || g.shutdown) ? IM_COL32(240, 170, 50, 240) : IM_COL32(90, 240, 120, 240), !jets ? "JUMP  NO JETS" : air ? "JUMP  IN FLIGHT" : g.shutdown ? "JUMP  SHUTDOWN" : "JUMP  READY  (J)");
	}
	const char* vn = s_frame.view == View::Cockpit ? "COCKPIT" : "CHASE";
	text(ImVec2(bx + 6 * u, by + 32 * u), IM_COL32(150, 255, 170, 230), vn);
	// Weapon list, right side: per weapon the group marks (1-4, C = chain), name, ammo, recycle bar, and whether it reaches the reticle point.
	{
		const int nw = g.groups.n;
		const float rowH = fs + 6.0f * u, pw = L.weaponTable.w - 30 * u, ph = rowH * (nw + 1) + 10.0f * u;
		const float nameW = 158.0f * u, cdX = 100.0f * u + nameW + 6.0f * u, grpX = cdX + 70.0f * u + 28.0f * u;   // columns: ammo, range, weapon (room for "Machine Gun Array"), cooldown, group
		const float wx = L.weaponTable.x + 22 * u, wy = L.weaponTable.y - ph;
		dl->AddRectFilled(ImVec2(wx - 22.0f * u, wy - 6.0f * u), ImVec2(wx + pw + 8.0f * u, wy + ph), IM_COL32(0, 0, 0, 140));   // the left edge holds the red X of an unusable weapon
		text(ImVec2(wx, wy - rowH - 8.0f * u), IM_COL32(255, 215, 90, 235), aimAssistTag(g.assistMode));
		const float cdHead = cdX + (70 * u - hudWidth("COOLDOWN", fs)) / 2;
		const float grpHead = grpX + (69 * u - hudWidth("GROUP", fs)) / 2;
		for (const auto& hc : {std::pair<float, const char*>{0.0f, "AMMO"}, {50 * u, "RANGE"}, {100 * u, "WEAPON"}, {cdHead, "COOLDOWN"}, {grpHead, "GROUP"}})
			text(ImVec2(wx + hc.first, wy), IM_COL32(150, 255, 170, 230), hc.second);
		if (g.groups.chain) {
			char chn[24];
			std::snprintf(chn, sizeof(chn), "chain:%s%s%s%s", (g.groups.chain & 1) ? "1 " : "", (g.groups.chain & 2) ? "2 " : "", (g.groups.chain & 4) ? "3 " : "", (g.groups.chain & 8) ? "4" : "");
			text(ImVec2(wx + pw - ImGui::GetFont()->CalcTextSizeA(fs, 1e6f, 0, chn).x, wy - rowH - 8.0f * u), IM_COL32(150, 255, 170, 230), chn);
		}
		for (int i = 0; i < nw; ++i) {
			const long w = g.mech->numOther + i;
			const float y = wy + rowH * (i + 1);
			const bool hl = i == g.groups.highlight;
			if (hl) dl->AddRectFilled(ImVec2(wx - 4.0f * u, y - 1.0f * u), ImVec2(wx + pw + 4.0f * u, y + rowH - 3.0f * u), IM_COL32(60, 110, 70, 150));
			char marks[8];
			for (int q = 0; q < kNumGroups; ++q) marks[q] = (g.groups.mask[i] & (1u << q)) ? static_cast<char>('1' + q) : '.';
			marks[kNumGroups] = 0;
			MasterComponent& mc = MasterComponent::masterList[g.mech->inventory[w].masterID];
			const bool dead = g.mech->inventory[w].disabled || !g.mech->inventory[w].health;
			const bool lockReq = lockRequired(g.mech, w);
			const MissileSel ms = lockReq ? pickMissile(g.mech, w) : MissileSel{};
			const bool reach = lockReq ? ms.src != MissileAim::None && g.mech->weaponInRange(w, ms.meters, MapCellDiagonal) : s_frame.aimValid && g.mech->weaponInRange(w, s_frame.directMeters, MapCellDiagonal);
			const float rt = mc.getWeaponRecycleTime() > 0.0f ? mc.getWeaponRecycleTime() : 1.0f;
			const float left = g.mech->inventory[w].readyTime - mc2::render_view::clock().scenarioTime;
			const float ready = dead ? 0.0f : left <= 0.0f ? 1.0f : std::clamp(1.0f - left / rt, 0.0f, 1.0f);
			const long shots = g.mech->getWeaponShots(w);
			char ammo[16];
			if (shots >= 0 && shots < 9999) std::snprintf(ammo, sizeof(ammo), "%ld", shots); else std::snprintf(ammo, sizeof(ammo), "--");
			const ImU32 tc = dead ? IM_COL32(150, 90, 90, 220) : reach ? IM_COL32(210, 255, 215, 240) : IM_COL32(200, 160, 120, 220);
			const float bx0 = wx + cdX, bw0 = 70.0f * u;
			dl->AddRectFilled(ImVec2(bx0, y + 3.0f * u), ImVec2(bx0 + bw0, y + rowH - 6.0f * u), IM_COL32(0, 0, 0, 160));
			dl->AddRectFilled(ImVec2(bx0, y + 3.0f * u), ImVec2(bx0 + bw0 * ready, y + rowH - 6.0f * u), ready >= 1.0f ? IM_COL32(90, 230, 120, 220) : IM_COL32(240, 190, 60, 220));
			const bool noLock = !dead && lockReq && ms.src == MissileAim::None;
			if (noLock) dl->AddRectFilled({wx - 4 * u, y - u}, {wx + pw + 4 * u, y + rowH - 3 * u}, IM_COL32(0, 0, 0, 150));
			{   // group matrix: cells 1-4, a member's cell is lit
				for (int q = 0; q < kNumGroups; ++q) {
					const float cx = wx + grpX + q * 18.0f * u;
					const bool in = (g.groups.mask[i] & (1u << q)) != 0;
					dl->AddRectFilled(ImVec2(cx, y + 2.0f * u), ImVec2(cx + 15.0f * u, y + rowH - 5.0f * u), in ? IM_COL32(230, 200, 70, 230) : IM_COL32(0, 0, 0, 140));
					char dg[2] = {static_cast<char>('1' + q), 0};
					text(ImVec2(cx + (15 * u - hudWidth(dg, fs)) / 2, y), in ? IM_COL32(20, 20, 20, 255) : IM_COL32(150, 170, 150, 200), dg);
				}
			}
			text(ImVec2(wx + 100.0f * u, y), tc, fitText(mc.getName() ? mc.getName() : "", nameW, fs));   // cut with "..." only past the cooldown column
			text({wx + hudWidth("AMMO", fs) - hudWidth(ammo, fs), y}, tc, ammo);
			char rg[16];
			std::snprintf(rg, sizeof(rg), "%d", static_cast<int>(weaponMaxRange(mc.getMasterID())));
			text({wx + 50 * u + hudWidth("RANGE", fs) - hudWidth(rg, fs), y}, tc, rg);
			if (noLock)
				text({bx0 + (bw0 - hudWidth("NO LOCK", fs)) / 2, y}, IM_COL32(255, 190, 60, 240), "NO LOCK");
			if (!reach && !dead) text(ImVec2(wx - 14.0f * u, y), IM_COL32(255, 120, 90, 230), "X");   // inside the panel's widened left edge   // X = reticle point out of range
		}
	}
	// The key list shares the left side with the roster above and the torso dial below.
	const bool full = g.tick < g.hintsUntil;
	if (full) {
		const bool jets = g.mech->canJump();
		const char* lines[24]; int n = 0;
		lines[n++] = "W walk  Shift+W run";   lines[n++] = "S   reverse";       lines[n++] = g.steerMode == 0 ? "A / D   lean legs off aim" : "A / D   turn legs";      lines[n++] = "Mouse   aim, twist";
		lines[n++] = "Q / E   twist torso";    lines[n++] = "C   centre torso";       lines[n++] = "X   full stop";
		lines[n++] = "Num 0-9   set throttle"; lines[n++] = "T next R nearest Y sight U clear";  lines[n++] = "LMB RMB MMB G   groups";
		lines[n++] = "[ ]   pick weapon";      lines[n++] = "1-4   in/out of group"; lines[n++] = "F   alpha strike";
		lines[n++] = "F1-F4   follow move atk hold";
		if (ordersLocked()) lines[n++] = "F5   lance free fire"; else lines[n++] = "Tab   next mech";
		lines[n++] = "F7   view";   lines[n++] = "Z   swap shoulder";              if (!ordersLocked()) lines[n++] = "F8   release";
		if (jets) lines[n++] = "Space / J   jump jets";
		lines[n++] = "P   hide hints";
		const float maxW = std::max({40.0f * u, Wv * 0.22f - 20.0f * u, 235.0f});
		const float textMul = gui_window_policy::textScaleForOption(mc2::options::current().textScale);
		const bool scaled = textMul > 1.0f;
		const float wrapW = scaled ? maxW : 0.0f;
		float fh = std::max(fs, 15.0f) * textMul, tw = 0.0f, th = 0.0f;   // never below 15 px: the same letter height at 1280x800 as at 1920x1080
		auto measureHints = [&]() {
			tw = 0.0f; th = 0.0f;
			for (int i = 0; i < n; ++i) {
				const ImVec2 sz = ImGui::GetFont()->CalcTextSizeA(fh, 1.0e6f, wrapW, lines[i]);
				tw = std::max(tw, sz.x);
				th += sz.y + 2.0f * u;
			}
		};
		measureHints();
		if (!scaled) {
			for (int pass = 0; pass < 4; ++pass) {
				if (tw <= maxW) break;
				fh *= maxW / tw * 0.98f;
				measureHints();
			}
		}
		const float px = L.roster.x + 8 * u;
		const float py = L.roster.y + std::max(L.roster.h, rosterRows * (fs + 6 * u)) + 14 * u;
		const float maxH = ic.y - 51 * u - py;
		if (th > maxH && maxH > 0) {
			float lo = 0, hi = fh;
			for (int pass = 0; pass < 10; ++pass) {
				fh = (lo + hi) / 2;
				measureHints();
				if (th <= maxH && tw <= maxW) lo = fh;
				else hi = fh;
			}
			fh = lo;
			measureHints();
		}
		dl->AddRectFilled(ImVec2(px - 8.0f * u, py - 6.0f * u), ImVec2(px + tw + 8.0f * u, py + th + 4.0f * u), IM_COL32(0, 0, 0, 120));
		float y = py;
		for (int i = 0; i < n; ++i) {
			const float lineH = ImGui::GetFont()->CalcTextSizeA(fh, 1.0e6f, wrapW, lines[i]).y;
			dl->AddText(ImGui::GetFont(), fh, ImVec2(px + 1, y + 1), shadow, lines[i], nullptr, wrapW);
			dl->AddText(ImGui::GetFont(), fh, ImVec2(px, y), IM_COL32(200, 235, 205, 235), lines[i], nullptr, wrapW);
			y += lineH + 2.0f * u;
		}
	}
}

}  // namespace mc2::pilot

// Pilot mode glue: see pilot_drive.h. Control mapping lives in pilot_drive_core.h.
#include "pilot_drive.h"
#include "pilot_drive_core.h"

#include <cmath>

#include "gamecam.h"
#include "mover.h"
#include "terrain.h"
#include "heat_model.h"
#include "../GameOS/gameos/debug_renderer.h"
#include "mech.h"
#include "mech_internal.h"
#include "objmgr.h"
#include "team.h"
#include "mc2fmt.h"
#include "../mclib/userinput.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include "Gates/gate.h"
#include "../GameOS/gameos/gos_visual_capture.h"

namespace mc2::pilot {
namespace {

constexpr float kChaseEyeMeters = 12.0f;       // chase eye height above the ground at the focus
constexpr float kChaseBackMeters = 30.0f;      // eye distance behind the mech
constexpr float kChaseAheadMeters = 40.0f;     // focus point distance in front of the mech
constexpr float kMouseTwistGain = 60.0f;       // full torso-twist rate for ~1.7% of the window travelled in one tick
constexpr float kMousePitchGain = 2.0f;        // a half-window sweep moves the aim pitch across its whole range
float clamp01(float v) { return v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v; }
constexpr float kYawFollow = 0.12f;            // per-frame fraction of the yaw error the chase camera closes
constexpr float kCockpitEyeHeightMeters = 6.5f; // rough head height; replaced by the "cockpit" node when it resolves

struct Session {
	BattleMech* mech = nullptr;
	View view = View::Tactical;
	State state;
	Input held;              // sampled this frame, consumed by the sim ticks that follow
	bool wantToggle = false, wantView = false;
	bool prevToggleKey = false, prevViewKey = false;
	long tick = 0;
	float camYaw = 0.0f;
	bool camValid = false;
	// Stage 2: pilot-only heat (the MC2 sim has none that is not alpha-gated), the last aim result and the section of the shot in flight.
	std::int32_t heatMilli = 0;
	bool shutdown = false;
	int section = -1;
	bool aimValid = false;
	glm::vec3 aimPoint{0.0f};
	bool aimBears = true;
	long lastFireTick = -1000;
	float mouseAccX = 0.0f, mouseAccY = 0.0f;   // pointer travel (fraction of the window) since the last sim tick
	float pitchNorm = 0.0f;                     // aim pitch, -1..1 of the chassis limit
};
Session g;

float axis(bool plus, bool minus) { return (plus ? 1.0f : 0.0f) - (minus ? 1.0f : 0.0f); }

BattleMech* pickLanceMech() {
	if (!ObjectManager || !Team::home) return nullptr;
	for (int i = 0; i < ObjectManager->numMechs; ++i) {
		BattleMech* m = ObjectManager->getMech(i);
		if (m && m->getTeamId() == Team::home->getId() && !m->isDisabled() && !m->isDestroyed() && m->getPilot())
			return m;
	}
	return nullptr;
}


constexpr float kMuzzleMeters = 6.0f;      // weapons fire from about torso height toward the ray's impact point
constexpr float kMechSphereMeters = 7.0f;  // MC2 has no per-part collision: a mover is hit as a sphere of about its size

struct Aim { bool valid = false; glm::vec3 point{0.0f}; GameObjectPtr target = nullptr; float meters = 0.0f; float heightFrac = 0.5f; };

// World xy heading of the torso (the pilot's aim yaw) as a unit vector.
glm::vec2 torsoHeading(const BattleMech* m) {
	const glm::vec3 fv = const_cast<BattleMech*>(m)->getRotationVector();
	const float yaw = glm::degrees(std::atan2(fv.x, -fv.y)) + m->torsoRotation;
	const float r = glm::radians(yaw);
	return {std::sin(r), -std::cos(r)};
}

// The reticle ray: from the chase eye through the view axis (pitch of the chase rig plus the pilot's aim pitch), marched against the
// terrain height field and the enemy movers (sphere test). The result is the point the reticle shows and the shots are sent to.
Aim traceAim(BattleMech* m, float maxMeters) {
	Aim a;
	const float wupm = worldUnitsPerMeter;
	const glm::vec3 mp = m->getPosition();
	const glm::vec2 h = torsoHeading(m);
	const float ground = mp.z;
	glm::vec3 eye(mp.x - h.x * kChaseBackMeters * wupm, mp.y - h.y * kChaseBackMeters * wupm, ground + kChaseEyeMeters * wupm);
	const float pitch = -glm::atan(kChaseEyeMeters, kChaseBackMeters + kChaseAheadMeters) + glm::radians(g.state.aimPitchDeg);
	const glm::vec3 dir(h.x * std::cos(pitch), h.y * std::cos(pitch), std::sin(pitch));
	float tBest = maxMeters * wupm;
	GameObjectPtr hit = nullptr;
	glm::vec3 hitCenter(0.0f);
	// Terrain: step along the ray until it dips under the height field, then bisect.
	const float step = 3.0f * wupm;
	float t = 0.0f, tPrev = 0.0f;
	bool ground_hit = false;
	for (t = step; t <= tBest; t += step) {
		const glm::vec3 p = eye + dir * t;
		if (p.z <= land->getTerrainElevation(p)) {
			float lo = tPrev, hi = t;
			for (int i = 0; i < 8; ++i) {
				const float mid = 0.5f * (lo + hi);
				const glm::vec3 q = eye + dir * mid;
				(q.z <= land->getTerrainElevation(q) ? hi : lo) = mid;
			}
			tBest = hi; ground_hit = true;
			break;
		}
		tPrev = t;
	}
	// Enemy movers in front of the terrain hit.
	for (long i = 0, n = ObjectManager->getNumMovers(); i < n; ++i) {
		MoverPtr o = ObjectManager->getMover(i);
		if (!o || o == m || o->isDestroyed() || o->isDisabled() || !o->isEnemy(m->getTeam())) continue;
		const float r = kMechSphereMeters * wupm;
		glm::vec3 c = o->getPosition();
		c.z += r * 0.85f;
		const glm::vec3 oc = c - eye;
		const float tc = glm::dot(oc, dir);
		if (tc <= 0.0f) continue;
		const float d2 = glm::dot(oc, oc) - tc * tc;
		if (d2 > r * r) continue;
		const float th = tc - std::sqrt(r * r - d2);
		if (th > 0.0f && th < tBest) { tBest = th; hit = o; hitCenter = o->getPosition(); }
	}
	a.point = eye + dir * tBest;
	a.valid = ground_hit || hit;
	a.target = hit;
	a.meters = glm::length(a.point - mp) / wupm;
	if (hit) a.heightFrac = glm::clamp((a.point.z - hitCenter.z) / (2.0f * kMechSphereMeters * wupm * 0.85f + 1e-3f), 0.0f, 1.0f);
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

// Fire what the held group buttons ask for at the current aim point; heat is charged per shot, shutdown at capacity.
void fireHeld(BattleMech* m, const Aim& aim) {
	const int cap = m->heatState.capacity > 0 ? m->heatState.capacity : mc2::heat::capacityMilli(30, 0);
	g.heatMilli = mc2::heat::dissipate(g.heatMilli, cap, 20);
	if (g.shutdown && g.heatMilli <= cap / 2) { g.shutdown = false; mc2::fmt::print_out("[PILOT v1] tick={} event=restart heat={}\n", g.tick, g.heatMilli); }
	if (!g.shutdown && g.heatMilli >= cap) {
		g.shutdown = true; g.state.throttle = 0.0f;
		mc2::fmt::print_out("[PILOT v1] tick={} event=shutdown heat={}/{}\n", g.tick, g.heatMilli, cap);
	}
	g.aimBears = true;
	if (!g.held.alpha && !g.held.fireGroups) return;
	if (g.shutdown) { g.aimBears = false; return; }
	for (long w = m->numOther; w < m->numOther + m->numWeapons; ++w) {
		const int grp = groupOf(m, w);
		if (!g.held.alpha && !(g.held.fireGroups & (1u << grp))) continue;
		if (!m->weaponInRange(w, aim.meters, MapCellDiagonal)) { g.aimBears = false; continue; }   // reticle shows the group cannot bear
		float dmg = 0.0f;
		glm::vec3 pt = aim.point;
		g.section = aim.target ? (aim.heightFrac > 0.62f ? MECH_HIT_SECTION_TOP : aim.heightFrac < 0.33f ? MECH_HIT_SECTION_BOTTOM : MECH_HIT_SECTION_MIDDLE) : -1;
		const long rc = m->fireWeapon(aim.target, scenarioTime, w, 0, -1, &pt, dmg);
		g.section = -1;
		if (rc == 0) {
			g.heatMilli += mc2::heat::weaponCost(m->getWeaponHeat(w));
			g.lastFireTick = g.tick;
			mc2::fmt::print_out("[PILOT v1] tick={} event=fire grp={} w={} target={} dist={:.0f}m frac={:.2f} sect={} dmg={:.1f} heat={}/{}\n", g.tick, grp + 1, w,
				aim.target ? aim.target->getPartId() : 0, aim.meters, aim.heightFrac, aim.target ? (aim.heightFrac > 0.62f ? 0 : aim.heightFrac < 0.33f ? 2 : 1) : -1, dmg, g.heatMilli, cap);
		}
	}
}

}  // namespace

int forcedSection() { return g.section; }
bool enabled() { return mc2::gate::get<"MC2_PILOT_MODE">(); }
bool isPossessed(const BattleMech* m) { return m && m == g.mech; }
View view() { return g.view; }

void sampleFrameInput() {
	if (!enabled() || !userInput) return;
	const bool toggleKey = userInput->getKeyDown(KEY_F8);
	const bool viewKey = userInput->getKeyDown(KEY_F7);
	if (toggleKey && !g.prevToggleKey) g.wantToggle = true;
	if (viewKey && !g.prevViewKey) g.wantView = true;
	g.prevToggleKey = toggleKey;
	g.prevViewKey = viewKey;

	Input in;
	in.throttleKey = axis(userInput->getKeyDown(KEY_W), userInput->getKeyDown(KEY_S));
	in.fullStop = userInput->getKeyDown(KEY_X);
	in.fullThrottle = userInput->getKeyDown(KEY_W) && userInput->shift();
	in.turn = axis(userInput->getKeyDown(KEY_A), userInput->getKeyDown(KEY_D));
	in.twistKey = axis(userInput->getKeyDown(KEY_Q), userInput->getKeyDown(KEY_E));
	// Mouse: RELATIVE movement since the last frame, accumulated until a sim tick consumes it (a pointer parked at an edge, or one
	// that never moved, must not read as a held twist). Right = twist right, up = aim up.
	static float s_prevX = -1.0f, s_prevY = -1.0f;
	const float nx = userInput->normMouseX(), ny = userInput->normMouseY();
	// A pointer that jumps (window focus, first placement) is not a drag: only small per-frame travel counts.
	if (s_prevX >= 0.0f && std::fabs(nx - s_prevX) < 0.2f && std::fabs(ny - s_prevY) < 0.2f) { g.mouseAccX += nx - s_prevX; g.mouseAccY += ny - s_prevY; }
	s_prevX = nx; s_prevY = ny;
	// Weapon groups: LMB / RMB / MMB, mirrored on Space / V / B for scripted runs; F is the alpha strike.
	if (userInput->getMouseLeftButtonState() == MC2_MOUSE_DOWN || userInput->getKeyDown(KEY_SPACE)) in.fireGroups |= 1;
	if (userInput->getMouseRightButtonState() == MC2_MOUSE_DOWN || userInput->getKeyDown(KEY_V)) in.fireGroups |= 2;
	if (userInput->isMiddleClick() || userInput->getKeyDown(KEY_B)) in.fireGroups |= 4;
	in.alpha = userInput->getKeyDown(KEY_F);
	g.held = in;
}

void simTickBegin() {
	if (!enabled()) return;
	++g.tick;
	if (g.mech && (g.mech->isDestroyed() || g.mech->isDisabled())) {
		mc2::fmt::print_out("[PILOT v1] tick={} event=lost reason=mech_down\n", g.tick);
		g.mech = nullptr;
		g.view = View::Tactical;
	}
	if (g.wantToggle) {
		g.wantToggle = false;
		if (g.mech) {
			// Hand back: the AI takes the mech again with a stop order (it keeps its own targets and the rest of its brain).
			g.mech->getPilot()->orderStop(false, true);
			mc2::fmt::print_out("[PILOT v1] tick={} event=release\n", g.tick);
			g.mech = nullptr;
			g.view = View::Tactical;
		} else if (BattleMech* m = pickLanceMech()) {
			g.mech = m;
			g.state = State{};
			g.camValid = false;
			g.view = View::Chase;
			mc2::fmt::print_out("[PILOT v1] tick={} event=possess part={}\n", g.tick, m->getPartId());
		}
	}
	if (g.wantView) {
		g.wantView = false;
		if (g.mech) g.view = (g.view == View::Chase) ? View::Cockpit : View::Chase;
	}
	if (g.mech && g.view != View::Tactical) {
		const Aim aim = traceAim(g.mech, 1500.0f);
		g.aimValid = aim.valid; g.aimPoint = aim.point;
		if (g.tick % 25 == 0) mc2::fmt::print_out("[PILOT v1] aim valid={} target={} dist={:.0f}m frac={:.2f}\n", aim.valid, aim.target ? aim.target->getPartId() : 0, aim.meters, aim.heightFrac);
		if (aim.valid) fireHeld(g.mech, aim);
	}
	if (g.mech)
		mc2::fmt::print_out("[PILOT v1] tick={} pos={:.1f},{:.1f} rot={:.1f} torso={:.1f} thr={:.2f}\n", g.tick,
			g.mech->getPosition().x, g.mech->getPosition().y, g.mech->getRotation(), g.state.torsoDeg, g.state.throttle);
}

DriveOut driveStep(float turnRate, float torsoLimit, float torsoRate, float torsoDeg, bool canRun, float dt) {
	Chassis c;
	c.turnRateDegPerSec = turnRate;
	c.torsoYawLimitDeg = torsoLimit;
	c.torsoYawRateDegPerSec = torsoRate;
	c.canRun = canRun;
	g.state.torsoDeg = torsoDeg;   // the model's own torso angle is the truth; the core integrates from it
	Input in = g.held;
	in.mouseX = clamp01(-g.mouseAccX * kMouseTwistGain);
	g.pitchNorm = clamp01(g.pitchNorm - g.mouseAccY * kMousePitchGain);
	in.mouseY = g.pitchNorm;
	g.mouseAccX = g.mouseAccY = 0.0f;
	if (g.shutdown) { in.fullStop = true; in.fullThrottle = false; in.throttleKey = 0.0f; }   // a shut-down mech coasts to a halt
	const Output o = step(g.state, in, c, dt);
	return {o.gesture, o.throttlePct, o.rotate, o.rotateTorso};
}

void updateCamera(GameCamera& cam) {
	gos::visual_capture::gameOwnsCamera = g.mech && g.view != View::Tactical;
	if (!g.mech || g.view == View::Tactical) return;
	const float wupm = worldUnitsPerMeter;
	// The engine's perspective camera sits `range` (cameraAltitude) from its focus point along the
	// view axis, `projectionAngle` below horizontal; the focus height is the terrain at the focus xy.
	// So the chase rig is solved for the eye: kChaseBack behind the mech, kChaseEye high, looking at a
	// ground point kChaseAhead in front of the mech (a shallow pitch, the mech low in the frame).
	const glm::vec3 mp = g.mech->getPosition();
	const glm::vec3 fv = g.mech->getRotationVector();   // legs heading in world xy
	const float legsYaw = glm::degrees(std::atan2(fv.x, -fv.y));
	const float target = legsYaw + 180.0f + g.mech->torsoRotation;   // measured: camera azimuth L+180 looks along the legs heading L   // the camera follows the torso heading
	if (!g.camValid) { g.camYaw = target; g.camValid = true; }
	const float d = std::fmod(target - g.camYaw + 540.0f, 360.0f) - 180.0f;
	g.camYaw += d * kYawFollow;
	const float yawRad = glm::radians(g.camYaw);
	const glm::vec2 look(-std::sin(yawRad), std::cos(yawRad));   // world heading the camera looks along
	glm::vec3 rot;   // x projection angle, y azimuth, z range to focus (the setRotation contract)
	glm::vec3 focus = mp;
	if (g.view == View::Chase) {
		const float horiz = (kChaseBackMeters + kChaseAheadMeters) * wupm;
		const float eyeH = kChaseEyeMeters * wupm;
		rot.x = glm::degrees(std::atan2(eyeH, horiz)) - g.state.aimPitchDeg;
		rot.z = std::sqrt(horiz * horiz + eyeH * eyeH);
		focus.x += look.x * kChaseAheadMeters * wupm;
		focus.y += look.y * kChaseAheadMeters * wupm;
	} else {
		rot.x = g.state.aimPitchDeg;
		rot.z = kCockpitEyeHeightMeters * wupm;
	}
	rot.y = g.camYaw;
	if (g.aimValid) {   // the reticle: a ring on the impact point (green bears, red cannot), drawn in the debug overlay
		const glm::vec3 p = g.aimPoint;
		const uint32_t col = g.aimBears ? 0x40FF40FFu : 0xFF4040FFu;
		DebugRenderer::drawRingWorld({p.x, p.z, p.y}, 2.0f * wupm, 24, col);
		DebugRenderer::drawLineWorld({p.x, p.z, p.y}, {p.x, p.z + 6.0f * wupm, p.y}, col);
	}
	static glm::vec3 s_lastFocus{0.0f};
	if (g.tick % 25 == 0) mc2::fmt::print_out("[PILOT v1] focus set={:.0f},{:.0f} engine had={:.0f},{:.0f} mech={:.0f},{:.0f}\n", s_lastFocus.x, s_lastFocus.y, cam.getPosition().x, cam.getPosition().y, mp.x, mp.y);
	s_lastFocus = focus;
	cam.setPosition(focus, false);
	cam.setRotation(rot);
	cam.freezeScriptedCameraForCapture();
	static long s_last = -100;
	if (g.tick - s_last >= 25) {
		s_last = g.tick;
		Stuff::Vector4D sc{};
		glm::vec3 pt = mp;
		const bool ok = cam.projectZ(pt, sc);
		Stuff::Vector4D sa{}, sb{};
		glm::vec3 pa = mp + glm::vec3(fv.x, fv.y, 0.0f) * 200.0f, pb = mp - glm::vec3(fv.x, fv.y, 0.0f) * 200.0f;
		cam.projectZ(pa, sa); cam.projectZ(pb, sb);
		mc2::fmt::print_out("[PILOT v1] ahead200 x={:.0f} y={:.0f} behind200 x={:.0f} y={:.0f} fv={:.2f},{:.2f}\n", sa.x, sa.y, sb.x, sb.y, fv.x, fv.y);
		mc2::fmt::print_out("[PILOT v1] mechscreen ok={} x={:.0f} y={:.0f} z={:.2f} w={:.2f} eyeAlt={:.0f}\n", ok, sc.x, sc.y, sc.z, sc.w, cam.getCameraAltitude());
		mc2::fmt::print_out("[PILOT v1] cam yaw={:.1f} legs={:.1f} torso={:.1f} pitch={:.1f} range={:.0f} wupm={:.2f}\n", g.camYaw, legsYaw, g.mech->torsoRotation, rot.x, rot.z, wupm);
	}
}

}  // namespace mc2::pilot

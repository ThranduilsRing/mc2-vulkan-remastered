// Pilot mode glue: see pilot_drive.h. Control mapping lives in pilot_drive_core.h.
#include "pilot_drive.h"
#include "pilot_drive_core.h"

#include <cmath>

#include "gamecam.h"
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

}  // namespace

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
	// Pointer offset from the window centre, -1..1 (normMouse is 0..1 across the window).
	// A pointer that never moved (headless, or parked at 0,0) must not read as a full-deflection twist: the mouse counts only
	// after it has moved from where it was first seen.
	static float s_firstX = -1.0f, s_firstY = -1.0f;
	static bool s_mouseLive = false;
	if (s_firstX < 0.0f) { s_firstX = userInput->normMouseX(); s_firstY = userInput->normMouseY(); }
	if (userInput->normMouseX() != s_firstX || userInput->normMouseY() != s_firstY) s_mouseLive = true;
	if (s_mouseLive) {
		in.mouseX = -(userInput->normMouseX() - 0.5f) * 2.0f;   // pointer right = twist right
		in.mouseY = -(userInput->normMouseY() - 0.5f) * 2.0f;
	}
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
	const Output o = step(g.state, g.held, c, dt);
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
	const float target = legsYaw + g.mech->torsoRotation;   // the camera follows the torso heading
	if (!g.camValid) { g.camYaw = target; g.camValid = true; }
	const float d = std::fmod(target - g.camYaw + 540.0f, 360.0f) - 180.0f;
	g.camYaw += d * kYawFollow;
	const float yawRad = glm::radians(g.camYaw);
	const glm::vec2 look(std::sin(yawRad), -std::cos(yawRad));   // world heading the camera looks along
	glm::vec3 rot;   // x projection angle, y azimuth, z range to focus (the setRotation contract)
	glm::vec3 focus = mp;
	if (g.view == View::Chase) {
		const float horiz = (kChaseBackMeters + kChaseAheadMeters) * wupm;
		const float eyeH = kChaseEyeMeters * wupm;
		rot.x = glm::degrees(std::atan2(eyeH, horiz));
		rot.z = std::sqrt(horiz * horiz + eyeH * eyeH);
		focus.x += look.x * kChaseAheadMeters * wupm;
		focus.y += look.y * kChaseAheadMeters * wupm;
	} else {
		rot.x = g.state.aimPitchDeg;
		rot.z = kCockpitEyeHeightMeters * wupm;
	}
	rot.y = g.camYaw;
	cam.setPosition(focus, false);
	cam.setRotation(rot);
	cam.freezeScriptedCameraForCapture();
	static long s_last = -100;
	if (g.tick - s_last >= 25) {
		s_last = g.tick;
		mc2::fmt::print_out("[PILOT v1] cam yaw={:.1f} legs={:.1f} torso={:.1f} pitch={:.1f} range={:.0f} wupm={:.2f}
", g.camYaw, legsYaw, g.mech->torsoRotation, rot.x, rot.z, wupm);
	}
}

}  // namespace mc2::pilot

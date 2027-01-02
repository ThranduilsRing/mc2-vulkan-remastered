// Pilot mode control mapping: MW-style held throttle, leg turn and torso twist turned into the per-tick values the mover
// control interface already takes (control.settings.mech: throttle %, gestureGoal, rotate, rotateTorso).
// WHAT: pure float logic, no engine types, so the throttle state machine, twist limits and turn caps are unit-tested offline.
// WHY: the possessed mech must feed the SAME interface the AI path fills (mech_move.cpp setControlSettings), never fork the sim.
// Deterministic by construction: plain float add/mul/clamp on the sim tick length, no clocks, no rand, no trig.
#pragma once

#include <algorithm>
#include <array>
#include <optional>
#include <limits>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace mc2::pilot {

// The lab already counted each working sink once. Apply only the additional
// cooling from a converted double sink, never to the chassis or shutdown limit.
inline int coolingCapacity(int capacity, int chassisPoints, int percent) {
	if (percent <= 100 || chassisPoints <= 0) return capacity;
	const auto sinks = std::max<std::int64_t>(0, capacity - std::int64_t{chassisPoints} * 1000);
	const auto bonus = sinks * (std::min(percent, 200) - 100) / 100;
	return static_cast<int>(std::min<std::int64_t>(capacity + bonus, std::numeric_limits<int>::max()));
}

// MECH_STATE_* values (mclib/mech3d.h); mirrored here so the core links without the engine.
inline constexpr int kGestureStanding = 1, kGestureWalking = 2, kGestureRunning = 3, kGestureReverse = 4;

// Throttle setting runs -kMaxReverse..1. 0 is stop; up to kWalkTop is a walk, above it a run (when the chassis can run).
inline constexpr float kMaxReverse = 0.5f;
inline constexpr float kWalkTop = 0.5f;
inline constexpr float kThrottleRatePerSec = 0.5f;   // throttle setting rises toward its target at this rate (a walk in 1 s, a run in 2 s)
inline constexpr float kThrottleDecelPerSec = 0.5f;  // and falls at this rate: releasing W slows a walk to 0 in 1 s, a run in 2 s
inline constexpr float kMinWalkPct = 35.0f;          // MC2's own walking floor (mech_move.cpp minThrottle)

struct Chassis {
	float turnRateDegPerSec = 40.0f;      // tonnageTurnRate[tonnage]
	float torsoYawLimitDeg = 90.0f;       // dynamics.max.mech.torsoYaw
	float torsoYawRateDegPerSec = 90.0f;  // dynamics.max.mech.torsoYawRate
	bool canRun = true;
};

// One tick of pilot input. Held values are -1..1; mouse is the pointer offset from the window centre, -1..1.
struct Input {
	float throttleKey = 0.0f;   // +1 W held, -1 S held
	bool fullStop = false;      // X
	bool fullThrottle = false;  // Shift+W / script: W runs instead of walking
	bool centerTorso = false;   // C: the torso swings back to the legs' heading at the twist rate
	float setThrottle = -1.0f;  // >= 0: jump the throttle setting to this (numpad steps); negative = none
	float turn = 0.0f;          // +1 turns left (A). Keys steering: turns the legs. Mouse steering: leans the legs' heading off the aim
	bool steerByMouse = false;  // Mouse steering: the legs turn toward the aim under throttle (see mouseSteerTurn)
	float twistKey = 0.0f;      // keyboard twist (+1 left), for scripted runs
	float mouseX = 0.0f;        // torso twist rate
	std::uint8_t fireGroups = 0;  // bit0..2 groups 1..3
	bool alpha = false;
	bool jump = false;
};

struct State {
	float throttle = 0.0f;   // -kMaxReverse..1
	float aimPitchDeg = 0.0f;
	float torsoDeg = 0.0f;   // torso yaw relative to the legs, mirrors BattleMech::torsoRotation
	float cruise = -1.0f;    // numpad-set cruise target (>= 0); negative = none. W or S cancels it
};

struct Output {
	int gesture = kGestureStanding;
	float throttlePct = 0.0f;   // 0..100, the control.settings.mech.throttle scale
	float rotate = 0.0f;        // leg yaw this tick, degrees (+ = the same sign the AI path uses)
	float rotateTorso = 0.0f;   // torso yaw this tick, degrees, relative to the legs
};

// The movement keys as sampled: W forward, S slow down then reverse, A turn legs left, D turn legs right, X full stop, Shift+W full throttle.
// WHAT: the keyboard-to-command mapping in one pure place. WHY: it is unit-tested and the same mapping feeds the live sampler and the journal.
struct MoveKeys { bool w = false, a = false, s = false, d = false, x = false, shift = false; };
inline Input inputFromMoveKeys(const MoveKeys& k) {
	Input in;
	in.throttleKey = (k.w ? 1.0f : 0.0f) - (k.s ? 1.0f : 0.0f);
	in.fullStop = k.x;
	in.fullThrottle = k.w && k.shift;
	in.turn = (k.a ? 1.0f : 0.0f) - (k.d ? 1.0f : 0.0f);   // +1 is left
	return in;
}

// WHAT: who owns the keyboard, mouse and screen. WHY: the in-mission menu (Esc) must work while piloting; while it is open the pilot keys, mouse and weapon fire go quiet and the tactical GUI (which draws the menu) shows.
// Pilot mode is on only outside a network match: keys of a pilot are not sent, so a driven mech would drift the two games apart.
inline bool pilotAvailable(bool gateOrOption, bool netMatch) { return gateOrOption && !netMatch; }
// F8 belongs to the weapon view only when pilot mode is not asked for; in a match with pilot mode asked for it does nothing.
inline bool f8TogglesWeaponView(bool shift, bool pilotRequested) { return shift || !pilotRequested; }   // Shift+F8 is always the weapon range rings
// The player steers the mech (own movement, no brain): held AND a pilot view showing. In the tactical view a held mech is an ordinary unit (orders, return fire). Never true in a match: pilot mode is off there, so nothing is held.
inline bool pilotDrives(bool held, bool pilotViewActive) { return held && pilotViewActive; }
inline bool pilotOwnsScreen(bool hasMech, bool pilotViewActive, bool menuOpen) { return hasMech && pilotViewActive && !menuOpen; }
// The stock mission GUI (orders, selection, drag box, double click, right click) sees the mouse only when the pilot view does not own the screen; the pilot reads the raw button states for weapon groups.
inline bool stockMouseReachesGui(bool pilotOwnsScreenNow) { return !pilotOwnsScreenNow; }
// WHAT: whether this frame's pilot HUD reads live sim objects inside draw_screen (so the early kick must wait for the draw).
// WHY: with pilot mode merely ON (no mech taken, none just handed back) the HUD reads nothing live; deferring the kick on the
// option alone would switch the early kick off for every tactical frame once pilot mode ships ON (ENGINE-ARCH-02.6 vs 01.8).
inline bool hudReadsLiveSim(bool optionOn, bool haveMech, bool haveRelMech) { return optionOn && (haveMech || haveRelMech); }
// WHAT: a handed-back mech stays tracked (and defers the early kick) only while its tracking ticks remain; at 0 the session drops it.
inline bool releaseTracked(bool haveRelMech, int relTicks) { return haveRelMech && relTicks > 0; }
// WHAT: the render-side quiescence assert for the pilot HUD follows the frame's latched decision, never the bare option
// (the early kick runs a tick through an ordinary tactical frame's draw; asserting there aborts under MC2_SIM_OVERLAP_AUDIT=1).
inline bool hudAssertsQuiescent(bool optionOn, bool latchedLive) { return optionOn && latchedLive; }
// WHAT: whether the own-body cull applies to mech `m` during draw: from the per-frame snapshot taken before the early kick (Main, no tick in flight),
// never from the live possession fields a tick in flight may write (possess / release / view cycle). Without a snapshot (no hook call: serial draw) the live answer stands.
inline bool ownBodyHiddenFromSnapshot(bool snapTaken, const void* snapCockpitMech, const void* m, bool liveAnswer) { return snapTaken ? (m != nullptr && m == snapCockpitMech) : liveAnswer; }
// WHAT: the tactical GUI block is drawn (it advances the results timers) unless a pilot view hides it; once the mission has ended the results always show.
inline bool tacticalGuiDrawn(bool toggledGui, bool pilotHides, bool missionEnded) { return toggledGui && (!pilotHides || missionEnded); }
// WHAT: F8 edge routing. Shift+F8 is the weapon range rings (f8TogglesWeaponView); plain F8 takes or hands back a mech when pilot mode is in force.
inline bool f8Possesses(bool shift, bool pilotInForce) { return !shift && pilotInForce; }
inline bool commandKeyPassesInPilotView(bool tacticalView, bool menuOpen, bool isEscape) { return tacticalView || menuOpen || isEscape; }

inline float clampf(float v, float lo, float hi) { return std::clamp(v, lo, hi); }

// WHAT: the cockpit view's lens from its two options (near plane in cm, horizontal FOV in degrees), clamped to the option ranges.
// WHY: the engine's near plane is NEGATIVE (stock Min/MaxNearPlane = -1); a positive value inverts the projection and blanks the world.
struct CockpitLens { float nearPlane = 0.0f; float fovDeg = 0.0f; };
inline CockpitLens cockpitLensFor(float nearCm, float fovDeg, float worldUnitsPerMeter) {
	return {-clampf(nearCm, 1.0f, 100.0f) * 0.01f * worldUnitsPerMeter, clampf(fovDeg, 60.0f, 120.0f)};
}
// WHAT: the FOV that was live on entering the cockpit lens comes back once, exactly, on leaving it. WHY: the lens overwrites the
// camera-wide FOV; the near plane needs no restore (GameCamera::update recomputes it from the altitude every frame).
// `lens` is null outside the cockpit view; `fov` is the camera FOV, rewritten in place. Returns true when `fov` was written.
struct CockpitFovRestore {
	bool active = false;
	float savedFov = 0.0f;
	bool step(const CockpitLens* lens, float& fov) {
		if (lens) { if (!active) { savedFov = fov; active = true; } fov = lens->fovDeg; return true; }
		if (!active) return false;
		fov = savedFov; active = false; return true;
	}
};

// Angles in degrees. The shortest signed way from `from` to `to` (wrap-safe past 180), and the point `t` of the way along it.
// WHAT: the pose blend between two sim ticks. WHY: a mover is drawn between its tick-start and tick-end pose; legs and torso
// twist must blend alike or the drawn torso heading sawtooths by the leg turn on every tick (the pilot pivot jitter).
inline float angleDeltaDeg(float to, float from) {
	float d = std::fmod(to - from, 360.0f);
	if (d > 180.0f) d -= 360.0f;
	else if (d < -180.0f) d += 360.0f;
	return d;
}
inline float lerpAngleDeg(float from, float to, float t) { return from + angleDeltaDeg(to, from) * t; }
// The chase camera's yaw after one frame of following `target`: it closes `gain` of the shortest way (never the long way, however far the yaw has drifted past a wrap).
inline float followYaw(float camYaw, float target, float gain) { return camYaw + gain * angleDeltaDeg(target, camYaw); }
// The animation frame of one clip, `t` of the way from the tick-start to the tick-end frame. Forward clips blend upward, reversed ones
// downward. At the loop's end the two are one step apart in cycle time but a whole cycle of `frames` apart in frame numbers: the blend
// goes over the end (it held the tick's own frame there, and the standing foot slid along with the body for that tick). A step of more
// than a quarter of the cycle is a jump to another place of the clip, not the loop's end: then the tick's own frame.
inline float blendFrame(float from, float to, float frames, bool inReverse, float t) {
	float step = to - from;
	if (inReverse ? step > 0.0f : step < 0.0f) {
		step += inReverse ? -frames : frames;
		if (std::fabs(step) > 0.25f * frames) return to;
	}
	float at = from + step * t;
	if (at < 0.0f) at += frames;   // a hair below 0 rounds to `frames` itself, which the next line takes to 0
	return at >= frames && frames > 0.0f ? at - frames : at;
}

// Gesture + throttle% for a throttle setting (the AI's gait choice: walk below the run threshold, run above).
inline void gaitFor(float setting, bool canRun, int& gesture, float& pct) {
	if (setting > 0.0f) {
		if (setting > kWalkTop && canRun) { gesture = kGestureRunning; pct = 100.0f; return; }
		const float f = clampf(setting / kWalkTop, 0.0f, 1.0f);
		gesture = kGestureWalking; pct = kMinWalkPct + (100.0f - kMinWalkPct) * f; return;
	}
	if (setting < 0.0f) {
		const float f = clampf(-setting / kMaxReverse, 0.0f, 1.0f);
		gesture = kGestureReverse; pct = kMinWalkPct + (100.0f - kMinWalkPct) * f; return;
	}
	gesture = kGestureStanding; pct = 0.0f;
}

// Mouse steering: the leg turn (degrees, + = left) this tick, from where the aim lies relative to the legs.
// aimRelDeg is the aim's left offset from the legs' heading after this tick's twist input, NOT clamped to the torso's twist range.
// Under throttle (forward or reverse) the legs turn toward the aim, plus a lean of kLeanDeg per unit of `lean` (A/D, released = no lean), capped at
// the chassis turn rate, so they arrive exactly and never overshoot. Standing, the legs turn only by the part of the aim beyond the torso's twist
// range, so small mouse moves never spin them and a look past the range turns the legs in place to let the aim keep following the mouse.
inline constexpr float kLeanDeg = 45.0f;
inline float mouseSteerTurn(float aimRelDeg, float torsoLimitDeg, float turnCapDeg, bool underThrottle, float lean) {
	float want;
	if (underThrottle) want = aimRelDeg + clampf(lean, -1.0f, 1.0f) * kLeanDeg;
	else {
		const float lim = std::max(torsoLimitDeg, 0.0f);
		want = aimRelDeg - clampf(aimRelDeg, -lim, lim);
	}
	return clampf(want, -turnCapDeg, turnCapDeg);
}

// The A/D lean in force: A always takes the mech to the left of the screen, D to the right. Reversing, the mech goes where its back points, so the
// legs lean the other way (owner 12-20: "it does the opposite"; S+A backed away to the right).
inline float leanFor(float turn, float throttle) { return throttle < 0.0f ? -turn : turn; }

// WHAT: the chassis torso-twist limit and the mech's torso angle made safe before the pilot reads them. A limit that is not finite or outside 0..180 is
// unusable (a chassis whose dynamics row is empty or misread), so it falls back to kDefaultTorsoLimitDeg; a torso angle that is not finite, or sits
// outside the limit after wrapping to +-180, is wrapped and clamped (non-finite = centred).
// WHY: the owner's Turkina read a torso of -1.1e9 degrees (HUD, 12-20 15:32): the move heading (legs + torso), the chase-camera yaw and the aim all
// took that number, so the mech walked off along a wrapped garbage heading ("drives backwards") and the camera sat nowhere near it.
inline constexpr float kDefaultTorsoLimitDeg = 90.0f;
inline float sanitizeTorsoLimit(float limitDeg) {
	return (std::isfinite(limitDeg) && limitDeg >= 0.0f && limitDeg <= 180.0f) ? limitDeg : kDefaultTorsoLimitDeg;
}
inline float sanitizeTorso(float torsoDeg, float limitDeg) {
	if (!std::isfinite(torsoDeg)) return 0.0f;
	return clampf(angleDeltaDeg(torsoDeg, 0.0f), -limitDeg, limitDeg);
}

// The heading (degrees, + = left, the legs' rotation sign) a possessed mech translates along: the torso's world heading, i.e. the camera's ground
// heading. Mouse steering adds the A/D lean so it equals the heading the legs are already steering to (mouseSteerTurn); keys steering has none.
inline float moveYawDeg(float legsDeg, float torsoDeg, float lean, bool steerByMouse) {
	return legsDeg + torsoDeg + (steerByMouse ? clampf(lean, -1.0f, 1.0f) * kLeanDeg : 0.0f);
}

// Advance one sim tick of dt seconds. The torso rides with the legs (the chase camera follows the torso, so A/D steer the view);
// twist input moves it relative to the legs, clamped to the chassis limits.
inline Output step(State& s, const Input& in, const Chassis& c, float dt) {
	Output o;
	// W walks (target kWalkTop), Shift+W runs (target 1), S reverses; with nothing held the setting falls to the numpad cruise or to 0.
	float targetThr;
	if (in.fullStop) { s.throttle = 0.0f; s.cruise = -1.0f; targetThr = 0.0f; }
	else {
		if (in.setThrottle >= 0.0f) s.cruise = clampf(in.setThrottle, 0.0f, 1.0f);
		if (in.throttleKey > 0.0f) { s.cruise = -1.0f; targetThr = (in.fullThrottle && c.canRun) ? 1.0f : kWalkTop; }
		else if (in.throttleKey < 0.0f) { s.cruise = -1.0f; targetThr = -kMaxReverse; }
		else targetThr = s.cruise >= 0.0f ? s.cruise : 0.0f;
		const float before = s.throttle;
		const float diff = targetThr - before;
		// Growing in magnitude uses the rise rate, shrinking the decel rate; crossing zero stops there (a throttle detent): forward and reverse need a second press.
		const bool grows = std::fabs(targetThr) > std::fabs(before) && (before == 0.0f || (targetThr > 0.0f) == (before > 0.0f));
		const float rate = (grows ? kThrottleRatePerSec : kThrottleDecelPerSec) * dt;
		if (std::fabs(diff) <= rate) s.throttle = targetThr;
		else s.throttle = before + (diff > 0.0f ? rate : -rate);
		if (before != 0.0f && ((before > 0.0f) != (s.throttle > 0.0f)) && s.throttle != 0.0f && in.throttleKey != 0.0f) s.throttle = 0.0f;
		s.throttle = clampf(s.throttle, -kMaxReverse, 1.0f);
	}
	gaitFor(s.throttle, c.canRun, o.gesture, o.throttlePct);

	const float turnCap = c.turnRateDegPerSec * (1.0f - 0.4f * clampf(s.throttle < 0.0f ? -s.throttle : s.throttle, 0.0f, 1.0f)) * dt;
	// Turning while standing still is a pivot: the gait stays STANDING and the legs rotate in place.

	float twist = clampf(in.twistKey + in.mouseX, -1.0f, 1.0f) * c.torsoYawRateDegPerSec * dt;
	if (in.centerTorso) { const float maxStep = c.torsoYawRateDegPerSec * dt; twist = clampf(-s.torsoDeg, -maxStep, maxStep); }   // centring overrides twist input
	if (in.steerByMouse) o.rotate = mouseSteerTurn(s.torsoDeg + twist, c.torsoYawLimitDeg, turnCap, s.throttle != 0.0f, leanFor(in.turn, s.throttle));
	else o.rotate = clampf(in.turn, -1.0f, 1.0f) * turnCap;
	// Mouse steering: the aim heading is the mouse's alone, the legs swing under the torso, so a leg turn is cancelled in the relative torso angle (until the twist limit drags the aim along).
	// Keys steering: the torso rides with the legs, so A/D turn the view and the heading together and W still goes where the camera looks.
	float target = s.torsoDeg + twist - (in.steerByMouse ? o.rotate : 0.0f);
	target = clampf(target, -c.torsoYawLimitDeg, c.torsoYawLimitDeg);
	o.rotateTorso = target - s.torsoDeg;
	s.torsoDeg = target;

	return o;
}

// Numpad throttle steps travel in the per-tick journal word (bits 11..14 of the pilot ops, above the weapon-group ops): step 0..9 is stored as
// step+1 so zero means none. Step 0 is a stop, step 9 full throttle.
inline constexpr std::uint32_t opSetThrottle(int step) { return static_cast<std::uint32_t>(step + 1) << 11; }
inline int throttleStepOf(std::uint32_t ops) { return static_cast<int>((ops >> 11) & 0xFu) - 1; }
inline constexpr std::uint32_t kOpCenterTorso = 1u << 15;   // journal bit: centre-torso held this tick (bits 0-10 groups, 11-14 throttle step)
inline float throttleForStep(int step) { return clampf(static_cast<float>(step) / 9.0f, 0.0f, 1.0f); }

// Speed the throttle setting asks for, signed (negative = reverse), from the chassis' walk and run speeds (m/s). Gait rules as gaitFor:
// a walk scales with the throttle percent, a run is the run speed.
inline float targetSpeedMps(float setting, bool canRun, float walkMps, float runMps) {
	int g; float pct;
	gaitFor(setting, canRun, g, pct);
	if (g == kGestureRunning) return runMps;
	if (g == kGestureWalking) return walkMps * pct / 100.0f;
	if (g == kGestureReverse) return -walkMps * pct / 100.0f;
	return 0.0f;
}
// A mech that wants to move but has not translated is stuck (fence, building, impassable cell, steep slope): after kStallTicks sim ticks
// below kStallMps it counts as blocked, so the animation and the throttle setting stop instead of running on the spot.
inline constexpr int kStallTicks = 75;
inline constexpr float kStallMps = 0.3f;
inline bool stallStep(int& stalled, bool wantsMove, float actualMps) {
	if (!wantsMove || actualMps >= kStallMps) { stalled = 0; return false; }
	return ++stalled >= kStallTicks;
}
// Blocked (a collision stop, or stallStep): the throttle setting drops and the mech stands. Releasing the keys, a numpad step, a turn or X
// clears it; holding W keeps it, with the throttle input suppressed. `hit` is this tick's collision or stall. The numpad cruise target is
// part of the setting: kept, it would drive the mech back into the obstacle on the next tick with no key held.
inline void blockStep(State& s, Input& in, bool& blocked, bool hit) {
	if (hit) { blocked = true; s.throttle = 0.0f; s.cruise = -1.0f; }
	if (!blocked) return;
	if ((in.throttleKey <= 0.0f && !in.fullThrottle) || in.setThrottle >= 0.0f || in.turn != 0.0f || in.fullStop) { blocked = false; s.throttle = 0.0f; }
	else { in.throttleKey = 0.0f; in.fullThrottle = false; in.setThrottle = -1.0f; }
}
// The gait the legs may play: what the throttle asks for unless the mech is blocked, then it stands.
// A pilot session is stale when its mech vanished from the object list or the mission clock went backwards (new mission / load).
inline bool sessionStale(bool haveMech, bool mechInList, float timeNow, float timeBefore) { return (haveMech && !mechInList) || timeNow + 0.5f < timeBefore; }
// MW-style leg turn rate in deg/s: lighter chassis turn faster, the pilot turns slower at speed. The stock tonnageTurnRate table is a flat 720
// deg/s for every tonnage (a cap that never binds), so there is no per-chassis sim rate to reuse. kPilotTurnScale is the one tunable.
inline constexpr float kPilotTurnScale = 1.0f;
inline float chassisTurnRate(float tonnage) { return kPilotTurnScale * clampf(140.0f - 0.9f * tonnage, 45.0f, 120.0f); }
inline int gestureFor(int wanted, bool blocked) { return blocked ? kGestureStanding : wanted; }
inline float mpsToKph(float mps) { return mps * 3.6f; }   // sim velocities are meters per second (mech_update.cpp)

// Jump goal for the pilot's jump key: along the torso heading (hx,hy unit), as far as the reticle ray when it is nearer than the
// jump range, at least minWU away. The distance shrinks by a tenth until the cell is passable. An empty result means no cell was reachable.
template <class Passable>
inline std::optional<std::array<float, 2>> pickJumpGoal(float px, float py, float hx, float hy, float rangeWU, float aimDistWU, float minWU, Passable passable) {
	float d = rangeWU;
	if (aimDistWU >= 0.0f && aimDistWU < d) d = aimDistWU;
	if (d < minWU) d = std::min(minWU, rangeWU);
	for (int i = 0; i < 12 && d >= minWU; ++i, d *= 0.9f) {
		const float gx = px + hx * d, gy = py + hy * d;
		if (passable(gx, gy)) return std::array{gx, gy};
	}
	return std::nullopt;
}

// WHAT: one free-steering step that slides along blocked ground instead of sticking. The straight step is tried first; when its cell is not passable
// the step is turned away from the heading by 30, 60 and 90 degrees to either side (shortened by the cosine, so it never makes more ground than the
// pilot asked for and never goes backwards). Returns true with the new position when any of them is passable; false = fully boxed in.
// WHY: the stock map marks cells around buildings impassable beyond the visible footprint; the AI paths around them, a pilot has no path, and
// stopping dead at the cell edge read as "hung with nothing in the way".
template <class Passable>
inline bool slideStep(float px, float py, float vx, float vy, Passable&& passable, float& nx, float& ny, float cell = 42.6666667f) {
	if (passable(px + vx, py + vy)) { nx = px + vx; ny = py + vy; return true; }
	// 30 and 60 degrees to either side as constants (no trig in the sim); the 90-degree turn makes no ground, so it is a stop.
	static const float kCos[2] = {0.8660254f, 0.5f}, kSin[2] = {0.5f, 0.8660254f};
	for (int i = 0; i < 2; ++i) {
		const float ca = kCos[i], k = kCos[i];
		for (int side = 1; side >= -1; side -= 2) {
			const float s = kSin[i] * static_cast<float>(side);
			const float dx = (vx * ca - vy * s) * k, dy = (vx * s + vy * ca) * k;
			if (passable(px + dx, py + dy)) { nx = px + dx; ny = py + dy; return true; }
		}
	}
	// Head-on at a blocked cell edge no angled step can leave the cell (the step is a tenth of a cell), so a hut corner or a map block wider than its mesh hung the
	// mech. Slide sideways along the edge when, within three cells that way, the ground ahead opens up again; a flat wall with nothing ahead stays a stop.
	const float len = std::sqrt(vx * vx + vy * vy);
	if (len > 1.0e-6f) {
		const float fx = vx / len, fy = vy / len;
		// Openings are searched up to eight cells each way and the left one is taken unless the right one is clearly nearer. Taking whichever side opens inside a fixed
		// reach at this very step flipped the choice every tick when an opening sat on the reach boundary, and the mech shuffled in place beside a hut with its throttle held.
		int openAt[2] = {0, 0};   // [0] left (side +1), [1] right (side -1): the first lateral cell count with open ground ahead, 0 = none
		for (int si = 0; si < 2; ++si) {
			const float sd = si == 0 ? 1.0f : -1.0f;
			const float lx = -fy * sd, ly = fx * sd;
			if (!passable(px + lx * len * 0.6f, py + ly * len * 0.6f)) continue;
			for (int k = 1; k <= 8; ++k) {
				if (passable(px + lx * cell * static_cast<float>(k), py + ly * cell * static_cast<float>(k)) &&
				    passable(px + lx * cell * static_cast<float>(k) + fx * cell * 0.75f, py + ly * cell * static_cast<float>(k) + fy * cell * 0.75f)) { openAt[si] = k; break; }
			}
		}
		if (openAt[0] != 0 || openAt[1] != 0) {
			// Left unless the right opening is at least three cells nearer: the two counts swap by a cell on a few units of travel, a plain "nearest wins" flipped sides
			// every tick (box row, hut at (2368,-917)), a margin keeps the side the mech started.
			const float sd = (openAt[1] != 0 && (openAt[0] == 0 || openAt[0] - openAt[1] >= 3)) ? -1.0f : 1.0f;
			nx = px + (-fy * sd) * len * 0.6f; ny = py + (fx * sd) * len * 0.6f;
			return true;
		}
		// No opening within reach: a wall longer than the search still has free ground alongside it. Follow the wall (tangent step) instead of
		// stopping dead head-on. The side is the one with more free run along the tangent (up to eight cells), left on a tie: a fixed left-first
		// order reversed a rightward escape at a corner and shuffled in place. Stateless, so the same position always picks the same side.
		int run[2] = {0, 0};   // [0] left, [1] right: consecutive passable cells along the tangent
		for (int si = 0; si < 2; ++si) {
			const float sd = si == 0 ? 1.0f : -1.0f;
			const float lx = -fy * sd, ly = fx * sd;
			while (run[si] < 8 && passable(px + lx * cell * static_cast<float>(run[si] + 1), py + ly * cell * static_cast<float>(run[si] + 1))) ++run[si];
		}
		for (int si = 0; si < 2; ++si) {
			const int pick = run[1] > run[0] ? 1 - si : si;
			const float sd = pick == 0 ? 1.0f : -1.0f;
			const float tx = px + (-fy * sd) * len * 0.6f, ty = py + (fx * sd) * len * 0.6f;
			if (passable(tx, ty)) { nx = tx; ny = ty; return true; }
		}
	}
	return false;
}

// The banner over the tactical view while pilot mode waits for a mech. `takeLabel` is the pad's name for the take-mech button, null or empty when
// the action has no usable button. The text is built in the caller's buffer, so no frame shares storage with another.
inline const char* pilotHintText(bool noMech, bool padPresent, const char* takeLabel, char (&buf)[96]) {
	if (noMech) return "No mech to pilot";
	if (!padPresent) return "Pilot mode on: select a mech and press F8";
	if (takeLabel && takeLabel[0]) std::snprintf(buf, sizeof buf, "Pilot mode on: select a mech and press %s (or F8)", takeLabel);
	else std::snprintf(buf, sizeof buf, "Pilot mode on: select a mech, then set Pilot: take / release mech under Options > Controls (or press F8)");
	return buf;
}

}  // namespace mc2::pilot

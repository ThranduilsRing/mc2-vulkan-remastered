// Trigger paths: code/pilot_drive_core.h, code/pilot_journal.h.
#include "pilot_drive_core.h"
#include "pilot_journal.h"
#include "pilot_camera.h"
#include "pilot_shot.h"
#include "pilot_targeting.h"
#include "contact_visibility.h"
#include "fx_fixture_aim.h"
#include "mover_move_type.h"
#include "Gates/pilot_mouse.h"
#include "pilot_hud_layout.h"
#include "vehicle_crush.h"
#include "doctest.h"
#include <iterator>
#include <limits>
#include <string>
#include <cstring>

using namespace mc2::pilot;
static constexpr float kDt = 1.0f / 30.0f;

static int ticksUntilThrottle(State& s, const Chassis& c, const Input& in, float goal, int maxTicks) {
	for (int i = 1; i <= maxTicks; ++i) { step(s, in, c, kDt); if (s.throttle == goal) return i; }
	return -1;
}

TEST_CASE("pilot W walks: the setting ramps to the walk top and stays there, never a run") {
	State s; Chassis c; Input in; in.throttleKey = 1.0f;
	CHECK(ticksUntilThrottle(s, c, in, kWalkTop, 60) <= 31);   // 1 s
	for (int i = 0; i < 300; ++i) step(s, in, c, kDt);
	CHECK(s.throttle == kWalkTop);
	CHECK(step(s, in, c, kDt).gesture == kGestureWalking);
}

TEST_CASE("pilot Shift+W runs; releasing Shift with W held falls back to the walk; releasing W decelerates to 0") {
	State s; Chassis c; Input in; in.throttleKey = 1.0f; in.fullThrottle = true;
	CHECK(ticksUntilThrottle(s, c, in, 1.0f, 120) <= 61);   // 2 s
	CHECK(step(s, in, c, kDt).gesture == kGestureRunning);
	in.fullThrottle = false;
	CHECK(ticksUntilThrottle(s, c, in, kWalkTop, 120) <= 31);
	CHECK(step(s, in, c, kDt).gesture == kGestureWalking);
	// Releasing W: monotone fall, never instant, 0 after 1 s of ticks from a walk.
	in = Input{};
	float prev = s.throttle; int ticks = 0;
	while (s.throttle > 0.0f && ticks < 200) { step(s, in, c, kDt); CHECK(s.throttle < prev); CHECK(s.throttle >= 0.0f); prev = s.throttle; ++ticks; }
	CHECK(ticks <= 31);
	CHECK(s.throttle == 0.0f);
	CHECK(step(s, in, c, kDt).gesture == kGestureStanding);
}

TEST_CASE("pilot release from a run decelerates over 2 s") {
	State s; Chassis c; s.throttle = 1.0f; Input in;
	CHECK(ticksUntilThrottle(s, c, in, 0.0f, 200) <= 61);
}

TEST_CASE("pilot Shift+W on a chassis that cannot run tops out at the walk") {
	State s; Chassis c; c.canRun = false; Input in; in.throttleKey = 1.0f; in.fullThrottle = true;
	for (int i = 0; i < 200; ++i) step(s, in, c, kDt);
	CHECK(s.throttle == kWalkTop);
}

TEST_CASE("pilot numpad cruise holds after the ramp; W and S cancel it; X is an instant stop") {
	State s; Chassis c; Input in; in.setThrottle = 0.3f; step(s, in, c, kDt);
	in = Input{};
	for (int i = 0; i < 120; ++i) step(s, in, c, kDt);
	CHECK(s.throttle == doctest::Approx(0.3f));
	in.throttleKey = 1.0f; step(s, in, c, kDt); CHECK(s.cruise < 0.0f);
	in = Input{};
	for (int i = 0; i < 200; ++i) step(s, in, c, kDt);
	CHECK(s.throttle == 0.0f);   // released W after the cruise was cancelled: decelerates to 0
	in.setThrottle = 0.4f; step(s, in, c, kDt); in = Input{}; in.fullStop = true; step(s, in, c, kDt);
	CHECK(s.throttle == 0.0f); CHECK(s.cruise < 0.0f);
}

TEST_CASE("pilot throttle state machine is deterministic") {
	auto run = [] { State s; Chassis c; Input in; float acc = 0.0f;
		for (int i = 0; i < 600; ++i) { in.throttleKey = (i / 90) % 3 == 0 ? 1.0f : ((i / 90) % 3 == 1 ? 0.0f : -1.0f); in.fullThrottle = (i % 200) < 100; acc += step(s, in, c, kDt).throttlePct + s.throttle; }
		return acc; };
	CHECK(run() == run());
}

TEST_CASE("pilot throttle gaits: stand, walk floor, run, reverse") {
	int g; float p;
	gaitFor(0.0f, true, g, p);  CHECK(g == kGestureStanding);
	gaitFor(0.01f, true, g, p); CHECK(g == kGestureWalking); CHECK(p >= kMinWalkPct);
	gaitFor(0.5f, true, g, p);  CHECK(g == kGestureWalking); CHECK(p == doctest::Approx(100.0f));
	gaitFor(0.75f, true, g, p); CHECK(g == kGestureRunning);
	gaitFor(0.75f, false, g, p); CHECK(g == kGestureWalking);   // a chassis that cannot run caps at a walk
	gaitFor(-0.5f, true, g, p); CHECK(g == kGestureReverse); CHECK(p == doctest::Approx(100.0f));
}

TEST_CASE("pilot throttle: full stop, clamp, reverse limit") {
	State s; Chassis c; Input in;
	s.throttle = 1.0f;
	in = Input{}; in.fullStop = true; step(s, in, c, kDt); CHECK(s.throttle == 0.0f);
	in = Input{}; in.throttleKey = -1.0f;
	for (int i = 0; i < 300; ++i) step(s, in, c, kDt);
	CHECK(s.throttle == -kMaxReverse);
}

TEST_CASE("pilot throttle stops at the zero detent between forward and reverse") {
	State s; Chassis c; Input in; in.throttleKey = -1.0f;
	s.throttle = 0.01f;
	step(s, in, c, kDt);   // 0.01 - 0.0167 would cross zero
	CHECK(s.throttle == 0.0f);
}

TEST_CASE("pilot leg turn is capped at the chassis rate") {
	State s; Chassis c; c.turnRateDegPerSec = 36.0f; Input in; in.turn = 5.0f;   // over-range input clamps
	CHECK(step(s, in, c, kDt).rotate == doctest::Approx(36.0f * kDt));
	in.turn = -1.0f; CHECK(step(s, in, c, kDt).rotate == doctest::Approx(-36.0f * kDt));
}

TEST_CASE("pilot pivot: the presented torso heading stays on the aim while the legs sweep") {
	// A pivot of 4 deg per tick with the aim held: legs 10 -> 14, torso twist 0 -> -4. Legs and twist blend alike between the ticks.
	const float alphas[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
	for (float a : alphas) {
		const float legs = lerpAngleDeg(10.0f, 14.0f, a);
		CHECK((legs + lerpAngleDeg(0.0f, -4.0f, a)) == doctest::Approx(10.0f));
		if (a < 1.0f) CHECK((legs - 4.0f) != doctest::Approx(10.0f));   // the tick's own twist on the blended legs: off by (1 - a) * 4
	}
	CHECK(angleDeltaDeg(170.0f, -170.0f) == doctest::Approx(-20.0f));
	CHECK(lerpAngleDeg(350.0f, 10.0f, 0.5f) == doctest::Approx(360.0f));   // 20 deg the short way round; not normalized, callers sum it
}

TEST_CASE("presentation blends a clip over its loop's end, the short way round") {
	struct { float from, to; bool reverse; float t, want; } rows[] = {
		{5.0f, 6.5f, false, 0.5f, 5.75f}, {30.0f, 29.0f, true, 0.5f, 29.5f}, {12.0f, 12.0f, true, 0.5f, 12.0f},
		{191.0f, 3.0f, false, 0.5f, 195.0f}, {195.0f, 7.0f, false, 0.5f, 3.0f}, {3.0f, 191.0f, true, 0.5f, 195.0f},
		{100.0f, 0.0f, false, 0.5f, 0.0f}};   // a restart from the middle: the tick's own frame
	for (const auto& r : rows) CHECK(blendFrame(r.from, r.to, 196.0f, r.reverse, r.t) == doctest::Approx(r.want));
	CHECK(blendFrame(195.0f, 1.0f, 196.0f, false, 0.5f) == 0.0f);      // exactly the end is frame 0
	CHECK(blendFrame(0.0f, 195.0f, 196.0f, true, 1e-7f) == 0.0f);      // and so is a hair before it, by rounding
	CHECK(blendFrame(195.5f, 195.0f, 196.0f, false, 0.5f) == 195.0f);  // a clip held at its last frame stays there
	CHECK(blendFrame(30.0f, 0.2f, 0.0f, false, 0.5f) == doctest::Approx(0.2f));   // no cycle known: the tick's own frame
}

TEST_CASE("pilot torso twist stays inside the limits") {
	State s; Chassis c; c.torsoYawLimitDeg = 60.0f; Input in; in.twistKey = 1.0f;
	for (int i = 0; i < 600; ++i) step(s, in, c, kDt);
	CHECK(s.torsoDeg == doctest::Approx(60.0f));
	in.twistKey = -1.0f;
	for (int i = 0; i < 600; ++i) step(s, in, c, kDt);
	CHECK(s.torsoDeg == doctest::Approx(-60.0f));
}

TEST_CASE("pilot Keys steering: the torso rides with the legs, so A/D turn the view and the heading together") {
	State s; Chassis c; Input in; in.turn = 1.0f;
	float legs = 0.0f;
	for (int i = 0; i < 20; ++i) legs += step(s, in, c, kDt).rotate;
	CHECK(legs > 10.0f);
	CHECK(s.torsoDeg == 0.0f);
	CHECK(moveYawDeg(legs, s.torsoDeg, in.turn, false) == doctest::Approx(legs));
}

TEST_CASE("pilot translation heading is the torso heading: a twisted torso still moves along the view, in both steering modes") {
	CHECK(moveYawDeg(10.0f, 60.0f, 0.0f, false) == doctest::Approx(70.0f));   // twisted +60: forward goes along legs+60
	CHECK(moveYawDeg(10.0f, 60.0f, 0.0f, true) == doctest::Approx(70.0f));
	CHECK(moveYawDeg(0.0f, 0.0f, 1.0f, true) == doctest::Approx(45.0f));      // Mouse mode lean +1 = +45
	CHECK(moveYawDeg(0.0f, 0.0f, -1.0f, true) == doctest::Approx(-45.0f));
	CHECK(moveYawDeg(0.0f, 0.0f, 1.0f, false) == doctest::Approx(0.0f));      // Keys mode has no lean
}

TEST_CASE("pilot Mouse steering: aim heading stays put while the legs turn, until the twist limit drags it") {
	State t; Chassis c; c.torsoYawLimitDeg = 30.0f; c.turnRateDegPerSec = 60.0f; Input in; in.turn = 1.0f; in.steerByMouse = true; in.throttleKey = 1.0f;
	float legs = 0.0f;   // world leg heading, +left
	for (int i = 0; i < 10; ++i) {   // 10 ticks = 20 deg of leg turn: inside the limit
		const Output o = step(t, in, c, kDt);
		legs += o.rotate;
		CHECK(legs + t.torsoDeg == doctest::Approx(0.0f).epsilon(1e-4));   // world aim heading unchanged
	}
	CHECK(legs > 15.0f);
	for (int i = 0; i < 30; ++i) { const Output o = step(t, in, c, kDt); legs += o.rotate; }
	CHECK(t.torsoDeg == doctest::Approx(-30.0f));   // at the limit
	CHECK(legs + t.torsoDeg > 0.0f);                // the aim heading now moves with the legs
}

TEST_CASE("pilot pitch has fine control near level and reaches near-vertical aircraft and low targets") {
	using namespace camera;
	CHECK(aimPitch(0.1f, false) < 6.f);
	CHECK(aimPitch(9, false) == doctest::Approx(89.9f));
	CHECK(aimPitch(-9, false) == -65.f);
	TickInput jump;
	jump.held.jump = true;
	jump.mouseAccY = -0.5f;
	const float p = -decodeTick(encodeTick(jump))->mouseAccY * mouse::pitchGain(1, false);
	CHECK(chaseRig({}, 0, aimPitch(p, true), 25, 7).pitchDeg == doctest::Approx(-89.9f));
	CHECK(chaseRig({}, 0, aimPitch(-p, true), 25, 7).pitchDeg == doctest::Approx(50.f));
}

TEST_CASE("pilot step is deterministic") {
	auto run = [] { State s; Chassis c; Input in; in.throttleKey = 1; in.turn = 0.3f; in.mouseX = 0.2f; float acc = 0;
		for (int i = 0; i < 500; ++i) { acc += step(s, in, c, kDt).rotateTorso + s.throttle; } return acc; };
	CHECK(run() == run());
}

TEST_CASE("pilot tick journal encodes and decodes every field bit-exact") {
	TickInput t;
	t.held.throttleKey = 1.0f; t.held.turn = -1.0f; t.held.twistKey = 0.3333333f; t.held.fullStop = true; t.held.alpha = true;
	t.held.fireGroups = 5; t.mouseAccX = -0.0123457f; t.mouseAccY = 0.0456789f; t.toggle = true; t.view = true; t.sw = -1;
	CHECK_FALSE(isIdle(t));
	const auto d = decodeTick(encodeTick(t));
	REQUIRE(d);
	CHECK(d->held.throttleKey == t.held.throttleKey); CHECK(d->held.turn == t.held.turn); CHECK(d->held.twistKey == t.held.twistKey);
	CHECK(d->held.fullStop); CHECK(d->held.alpha); CHECK_FALSE(d->held.fullThrottle); CHECK_FALSE(d->held.jump);
	CHECK(d->held.fireGroups == 5);
	CHECK(d->mouseAccX == t.mouseAccX); CHECK(d->mouseAccY == t.mouseAccY);
	CHECK(d->toggle); CHECK(d->view); CHECK(d->sw == -1);
	CHECK(isIdle(TickInput{}));
	CHECK_FALSE(decodeTick("zz"));
	CHECK(encodeTick(*decodeTick(encodeTick(t))) == encodeTick(t));
}

TEST_CASE("pilot jump goal follows the heading, stops at the aim, and backs off water") {
	auto all = [](float, float) { return true; };
	const auto full = pickJumpGoal(0, 0, 0, 1, 100, -1, 20, all);
	REQUIRE(full); CHECK((*full)[0] == 0.0f); CHECK((*full)[1] == doctest::Approx(100));   // no aim: full range
	const auto aimed = pickJumpGoal(0, 0, 1, 0, 100, 60, 20, all);
	REQUIRE(aimed); CHECK((*aimed)[0] == doctest::Approx(60));                        // aim nearer than range
	const auto minimum = pickJumpGoal(0, 0, 1, 0, 100, 5, 20, all);
	REQUIRE(minimum); CHECK((*minimum)[0] == doctest::Approx(20));                         // never under the minimum hop
	auto dry = [](float x, float) { return x < 70.0f; };
	const auto shorter = pickJumpGoal(0, 0, 1, 0, 100, -1, 20, dry);
	REQUIRE(shorter); CHECK((*shorter)[0] < 70.0f); CHECK((*shorter)[0] > 50.0f);                   // water ahead: shorter hop
	auto none = [](float, float) { return false; };
	CHECK_FALSE(pickJumpGoal(0, 0, 1, 0, 100, -1, 20, none).has_value());
}

TEST_CASE("pilot numpad throttle steps set the setting and ride in the journal word") {
	for (int n = 0; n < 10; ++n) CHECK(throttleStepOf(opSetThrottle(n)) == n);
	CHECK(throttleStepOf(0) == -1);                      // no op = no step
	CHECK(throttleStepOf(0x7FFu) == -1);                 // weapon-group ops (bits 0-10) never read as a step
	CHECK(throttleForStep(0) == 0.0f);
	CHECK(throttleForStep(9) == doctest::Approx(1.0f));
	State s; Chassis c; Input in;
	in.setThrottle = throttleForStep(3);
	step(s, in, c, kDt);
	CHECK(s.cruise == doctest::Approx(1.0f / 3.0f));   // the step is a cruise target the setting ramps to
	in.setThrottle = -1.0f;
	for (int i = 0; i < 60; ++i) step(s, in, c, kDt);
	CHECK(s.throttle == doctest::Approx(1.0f / 3.0f));
	in.setThrottle = -1.0f; in.fullStop = true;          // full stop still wins when a step is not pressed
	step(s, in, c, kDt);
	CHECK(s.throttle == 0.0f);
}

TEST_CASE("pilot target speed follows the gait the throttle selects") {
	CHECK(targetSpeedMps(0.0f, true, 5.0f, 10.0f) == 0.0f);
	CHECK(targetSpeedMps(0.5f, true, 5.0f, 10.0f) == doctest::Approx(5.0f));   // top of the walk
	CHECK(targetSpeedMps(0.25f, true, 5.0f, 10.0f) == doctest::Approx(5.0f * (kMinWalkPct + (100.0f - kMinWalkPct) * 0.5f) / 100.0f));
	CHECK(targetSpeedMps(0.9f, true, 5.0f, 10.0f) == doctest::Approx(10.0f));  // a run
	CHECK(targetSpeedMps(0.9f, false, 5.0f, 5.0f) == doctest::Approx(5.0f));
	CHECK(targetSpeedMps(-0.5f, true, 5.0f, 10.0f) == doctest::Approx(-5.0f));
	CHECK(mpsToKph(10.0f) == doctest::Approx(36.0f));
}

TEST_CASE("pilot centre torso swings back at the twist rate and overrides twist input") {
	State s; Chassis c; Input in;
	s.torsoDeg = 60.0f;
	in.centerTorso = true; in.twistKey = 1.0f;   // twist input is ignored while centring
	step(s, in, c, kDt);
	CHECK(s.torsoDeg == doctest::Approx(60.0f - c.torsoYawRateDegPerSec * kDt));
	for (int i = 0; i < 60; ++i) step(s, in, c, kDt);
	CHECK(s.torsoDeg == doctest::Approx(0.0f));   // lands on the legs' heading, no overshoot
	s.torsoDeg = -10.0f;
	step(s, in, c, kDt);
	CHECK(s.torsoDeg == doctest::Approx(-7.0f));
	CHECK(kOpCenterTorso == (1u << 15));
}

TEST_CASE("pilot WASD keys map to throttle, turn and stop") {
	MoveKeys k; k.w = true;
	CHECK(inputFromMoveKeys(k).throttleKey == 1.0f);
	k = MoveKeys{}; k.s = true; CHECK(inputFromMoveKeys(k).throttleKey == -1.0f);
	k = MoveKeys{}; k.w = true; k.s = true; CHECK(inputFromMoveKeys(k).throttleKey == 0.0f);
	k = MoveKeys{}; k.a = true; CHECK(inputFromMoveKeys(k).turn == 1.0f);
	k = MoveKeys{}; k.d = true; CHECK(inputFromMoveKeys(k).turn == -1.0f);
	k = MoveKeys{}; k.a = true; k.d = true; CHECK(inputFromMoveKeys(k).turn == 0.0f);
	k = MoveKeys{}; k.x = true; CHECK(inputFromMoveKeys(k).fullStop);
	k = MoveKeys{}; k.w = true; k.shift = true; CHECK(inputFromMoveKeys(k).fullThrottle);
	k = MoveKeys{}; k.shift = true; CHECK_FALSE(inputFromMoveKeys(k).fullThrottle);
}

TEST_CASE("pilot A/D pivot in place (standing gait) and turn while moving") {
	State s; Chassis c; MoveKeys k; k.a = true;
	Output o = step(s, inputFromMoveKeys(k), c, 1.0f / 60.0f);
	CHECK(o.gesture == kGestureStanding); CHECK(o.rotate > 0.0f);
	k = MoveKeys{}; k.w = true;
	for (int i = 0; i < 90; ++i) step(s, inputFromMoveKeys(k), c, 1.0f / 60.0f);
	k = MoveKeys{}; k.d = true; o = step(s, inputFromMoveKeys(k), c, 1.0f / 60.0f);
	CHECK(o.gesture != kGestureStanding); CHECK(o.rotate < 0.0f);
}

TEST_CASE("pilot S slows to zero before reverse") {
	State s; Chassis c; MoveKeys k; k.w = true;
	for (int i = 0; i < 60; ++i) step(s, inputFromMoveKeys(k), c, 1.0f / 60.0f);
	CHECK(s.throttle > 0.0f);
	k = MoveKeys{}; k.s = true; bool sawZero = false, reversed = false;
	for (int i = 0; i < 600; ++i) { step(s, inputFromMoveKeys(k), c, 1.0f / 60.0f); if (s.throttle == 0.0f) sawZero = true; if (s.throttle < 0.0f) reversed = true; }
	CHECK(sawZero); CHECK(reversed);
}

TEST_CASE("pilot gait follows the actual ground speed: a mech that wants to move but does not translate is blocked and stands") {
	int stalled = 0;
	for (int i = 0; i < kStallTicks - 1; ++i) CHECK_FALSE(stallStep(stalled, true, 0.0f));   // starting up is not a stall
	CHECK(stallStep(stalled, true, 0.0f));
	stalled = 10;
	CHECK_FALSE(stallStep(stalled, true, 2.0f));      // moving: the counter resets
	CHECK(stalled == 0);
	for (int i = 0; i < 3 * kStallTicks; ++i) CHECK_FALSE(stallStep(stalled, false, 0.0f));   // not asking to move (turning in place, standing)
	CHECK(gestureFor(kGestureRunning, true) == kGestureStanding);
	CHECK(gestureFor(kGestureWalking, true) == kGestureStanding);
	CHECK(gestureFor(kGestureReverse, true) == kGestureStanding);
	CHECK(gestureFor(kGestureRunning, false) == kGestureRunning);
}

TEST_CASE("pilot session goes stale when its mech is gone or a new mission starts") {
	CHECK_FALSE(sessionStale(true, true, 10.0f, 9.0f));
	CHECK(sessionStale(true, false, 10.0f, 9.0f));      // the mech was removed
	CHECK(sessionStale(false, false, 1.0f, 300.0f));    // mission clock restarted: a new mission or a load
	CHECK_FALSE(sessionStale(false, false, 10.0f, 9.0f));
}

TEST_CASE("slideStep slides along a wall and only stops when boxed in") {
	auto wallEast = [](float x, float) { return x < 10.0f; };           // impassable for x >= 10
	float nx = 0, ny = 0;
	CHECK(slideStep(9.0f, 0.0f, 0.5f, 0.0f, wallEast, nx, ny));        // straight step still fits
	CHECK(nx == doctest::Approx(9.5f));
	CHECK(slideStep(9.9f, 0.0f, 0.5f, 0.5f, wallEast, nx, ny));        // diagonal into the wall: slides north-ish, keeps x below 10
	CHECK(nx < 10.0f);
	CHECK(ny > 0.0f);
	CHECK(slideStep(9.9f, 0.0f, 0.5f, 0.0f, wallEast, nx, ny));         // head-on into a long wall: follows it along the tangent instead of stopping
	CHECK(nx == doctest::Approx(9.9f));
	CHECK(ny != doctest::Approx(0.0f));
	CHECK(slideStep(9.9f, 0.0f, 0.5f, 0.2f, wallEast, nx, ny));         // a shallow angle still slides
	auto box = [](float, float) { return false; };
	CHECK_FALSE(slideStep(0.0f, 0.0f, 1.0f, 0.0f, box, nx, ny));        // boxed in
	auto onlyBack = [](float x, float) { return x < 0.0f; };
	CHECK_FALSE(slideStep(0.0f, 0.0f, 1.0f, 0.0f, onlyBack, nx, ny));   // never backwards
	// A block wider than the mesh: forward cells x in [10,20) are blocked above y=0.5, ground beside it is free. Head-on at the edge, only the sideways escape leaves the cell.
	auto corner = [](float x, float y) { return !(x >= 10.0f && x < 20.0f && y >= 0.5f); };
	CHECK(slideStep(15.0f, 0.45f, 0.0f, 0.5f, corner, nx, ny, 10.0f));   // standing at the edge, moving +y into the block: no angled step leaves it, the sideways slide does
	CHECK(ny == doctest::Approx(0.45f));                    // no ground made forward, only sideways
	CHECK(nx != doctest::Approx(15.0f));
	auto longWall = [](float, float y) { return y < 0.5f; };              // blocked ahead for every x: no opening, but the ground alongside is free
	CHECK(slideStep(15.0f, 0.45f, 0.0f, 0.5f, longWall, nx, ny, 10.0f));   // slideStep follows the wall tangent (Astra HIGH 12-19 #6)
	CHECK(ny == doctest::Approx(0.45f));
	CHECK(nx != doctest::Approx(15.0f));
}

TEST_CASE("slideStep wall follow keeps its escape direction at a corner (no oscillation)") {
	// Passable only x<10 && y<10; at (9.9,9.8) heading +x the straight and angled steps are blocked, the wall to the east has no opening.
	auto corner = [](float x, float y) { return x < 10.0f && y < 10.0f; };
	float x = 9.9f, y = 9.8f;
	float prevY = y;
	for (int i = 0; i < 40; ++i) {
		float nx = 0.0f, ny = 0.0f;
		REQUIRE(slideStep(x, y, 0.5f, 0.0f, corner, nx, ny));
		if (i > 0) CHECK(ny <= prevY);   // once it escapes towards -y it never turns back
		prevY = y; x = nx; y = ny;
	}
	CHECK(y < 0.0f);
}

TEST_CASE("slideStep keeps one side along a block: no shuffle when the near opening is on the reach boundary") {
	// Hut 2 cells (20 units) wide at x in [0,20) blocked above y=0; beyond it west the ground opens only at x < -29.5 (just past three cells from x=0.5, cell 10), east at x >= 20.
	// Walking +y head-on at the hut's west corner used to flip sides every tick; the mech has to leave the block and make ground north.
	auto world = [](float x, float y) { return !((x >= 0.0f && x < 20.0f && y >= 0.0f) || (x < 0.0f && x > -29.5f && y >= 0.0f)); };
	float x = 0.5f, y = -0.1f, steps = 0.0f; bool through = false;
	for (int i = 0; i < 200 && !through; ++i) {
		float nx = 0.0f, ny = 0.0f;
		if (!slideStep(x, y, 0.0f, 0.5f, world, nx, ny, 10.0f)) break;   // a stop is a failure here: both sides open within eight cells
		x = nx; y = ny; steps += 1.0f;
		through = y > 3.0f;
	}
	CHECK(through);
	CHECK(steps < 150.0f);
}

TEST_CASE("pilot view keeps mouse events from the stock order code") {
	CHECK_FALSE(stockMouseReachesGui(pilotOwnsScreen(true, true, false)));   // possessed in a pilot view: no click, drag box or order
	CHECK(stockMouseReachesGui(pilotOwnsScreen(true, true, true)));          // menu open: the menu gets the mouse
	CHECK(stockMouseReachesGui(pilotOwnsScreen(true, false, false)));        // tactical view: orders as stock
	CHECK(stockMouseReachesGui(pilotOwnsScreen(false, true, false)));        // nothing possessed
}

TEST_CASE("pilot yields screen and keys to the in-mission menu") {
	CHECK(pilotOwnsScreen(true, true, false));
	CHECK_FALSE(pilotOwnsScreen(true, true, true));     // menu open: the tactical GUI draws it
	CHECK_FALSE(pilotOwnsScreen(false, true, false));
	CHECK(commandKeyPassesInPilotView(true, false, false));    // tactical view: every key
	CHECK_FALSE(commandKeyPassesInPilotView(false, false, false));   // pilot view: letters stay pilot's
	CHECK(commandKeyPassesInPilotView(false, false, true));    // Esc opens the menu
	CHECK(commandKeyPassesInPilotView(false, true, false));    // menu open: all keys reach the menu
}

// ---- Mouse steering: the legs head where the aim points ----
namespace {
// Runs the core with the legs integrated (+ = left, degrees) so the aim in the world is legs + torso, as the mech's sim does.
struct SteerRig {
	State s; Chassis c; float legs = 0.0f;
	Output tick(Input in) { in.steerByMouse = true; const Output o = step(s, in, c, kDt); legs += o.rotate; return o; }
	float aim() const { return legs + s.torsoDeg; }
};
Input steerIn(float throttleKey, float mouse) { Input in; in.throttleKey = throttleKey; in.mouseX = mouse; return in; }
}  // namespace

TEST_CASE("mouse steer decision: under throttle the legs turn toward the aim at the turn cap") {
	CHECK(mouseSteerTurn(2.0f, 90.0f, 4.0f, true, 0.0f) == doctest::Approx(2.0f));    // inside the cap: arrive exactly, no overshoot
	CHECK(mouseSteerTurn(40.0f, 90.0f, 4.0f, true, 0.0f) == doctest::Approx(4.0f));   // beyond the cap: the cap
	CHECK(mouseSteerTurn(-40.0f, 90.0f, 4.0f, true, 0.0f) == doctest::Approx(-4.0f));
	CHECK(mouseSteerTurn(0.0f, 90.0f, 4.0f, true, 0.0f) == 0.0f);                     // aligned: nothing
	CHECK(mouseSteerTurn(170.0f, 90.0f, 4.0f, true, 0.0f) == doctest::Approx(4.0f));  // aim behind: still turns, past the twist range
}

TEST_CASE("mouse steer decision: standing, only the aim beyond the twist range turns the legs") {
	CHECK(mouseSteerTurn(10.0f, 90.0f, 4.0f, false, 0.0f) == 0.0f);    // small mouse move: no spin
	CHECK(mouseSteerTurn(-89.0f, 90.0f, 4.0f, false, 0.0f) == 0.0f);   // inside the range
	CHECK(mouseSteerTurn(93.0f, 90.0f, 4.0f, false, 0.0f) == doctest::Approx(3.0f));    // 3 deg beyond: turn in place by it
	CHECK(mouseSteerTurn(-170.0f, 90.0f, 4.0f, false, 0.0f) == doctest::Approx(-4.0f)); // far beyond: the cap
	CHECK(mouseSteerTurn(50.0f, 90.0f, 4.0f, false, 1.0f) == 0.0f);    // A/D do nothing standing
}

TEST_CASE("mouse steer decision: A/D lean the legs 45 degrees off the aim, released returns") {
	CHECK(mouseSteerTurn(0.0f, 90.0f, 100.0f, true, 1.0f) == doctest::Approx(kLeanDeg));      // A: legs go left of the aim
	CHECK(mouseSteerTurn(0.0f, 90.0f, 100.0f, true, -1.0f) == doctest::Approx(-kLeanDeg));    // D: right
	CHECK(mouseSteerTurn(kLeanDeg, 90.0f, 100.0f, true, 1.0f) == doctest::Approx(2.0f * kLeanDeg));   // aim already left of the legs by the lean: legs go to aim + lean
	CHECK(mouseSteerTurn(-kLeanDeg, 90.0f, 100.0f, true, 0.0f) == doctest::Approx(-kLeanDeg));      // released: back under the aim
}

TEST_CASE("mouse steer: throttle held, the aim sweeps 90 right then 180 left, the legs converge at the cap without overshoot") {
	SteerRig r; r.c.turnRateDegPerSec = 60.0f;   // 2 deg per tick at a stand, less under throttle
	Input in = steerIn(1.0f, 0.0f);
	for (int i = 0; i < 30; ++i) r.tick(in);   // throttle up (0.5 s of key = setting 0.25)
	const float cap = r.c.turnRateDegPerSec * (1.0f - 0.4f * r.s.throttle) * kDt;
	REQUIRE(r.s.throttle > 0.0f);
	in.mouseX = -1.0f;   // W stays held (walk); the aim sweeps right at the full twist rate, 90 deg/s, for 1 s: 90 deg
	float maxAimStep = 0.0f, prevLegs = r.legs;
	for (int i = 0; i < 30; ++i) {
		const float a0 = r.aim(); r.tick(in);
		maxAimStep = std::max(maxAimStep, std::fabs(r.aim() - a0));
		CHECK(r.legs - prevLegs >= -cap - 1e-3f); CHECK(r.legs - prevLegs <= 1e-4f);   // legs only turn right, never faster than the cap
		prevLegs = r.legs;
		CHECK(std::fabs(r.s.torsoDeg) <= r.c.torsoYawLimitDeg + 1e-3f);
	}
	CHECK(r.aim() == doctest::Approx(-90.0f).epsilon(0.02));
	// Then 180 deg left (2 s), then hold: legs end on the aim, never past it.
	in.mouseX = 1.0f;
	for (int i = 0; i < 60; ++i) r.tick(in);
	CHECK(r.aim() == doctest::Approx(90.0f).epsilon(0.02));
	in.mouseX = 0.0f;
	float lastErr = 1.0e9f; bool overshoot = false;
	for (int i = 0; i < 120; ++i) {
		r.tick(in);
		const float err = r.aim() - r.legs;   // left offset of the aim from the legs
		if (r.s.torsoDeg < -1e-3f) overshoot = true;   // the legs went past the aim: the torso would swing the other way
		CHECK(std::fabs(err) <= lastErr + 1e-3f);   // monotone approach: no oscillation
		lastErr = std::fabs(err);
	}
	CHECK_FALSE(overshoot);
	CHECK(r.s.torsoDeg == doctest::Approx(0.0f).epsilon(0.01));
	CHECK(r.legs == doctest::Approx(r.aim()));
}

TEST_CASE("mouse steer: standing, small mouse moves do not turn the legs; a 170 degree look turns them in place") {
	SteerRig r;
	Input in = steerIn(0.0f, 0.4f);
	for (int i = 0; i < 20; ++i) r.tick(in);   // ~24 deg aim to the left
	CHECK(r.legs == 0.0f);
	CHECK(r.s.torsoDeg > 20.0f);
	in.mouseX = 1.0f;   // keep looking left until the aim is 170 deg round
	int ticks = 0;
	while (r.aim() < 170.0f && ticks < 400) { r.tick(in); ++ticks; }
	CHECK(ticks < 400);        // the aim followed the mouse all the way round (beyond the twist range at the legs' turn rate)
	const float legsAtStop = r.legs;
	in.mouseX = 0.0f;
	for (int i = 0; i < 30; ++i) r.tick(in);
	CHECK(r.legs == legsAtStop);   // the mouse stopped: the legs stop with it
	CHECK(r.legs > 60.0f);     // the legs turned in place to carry the aim
	CHECK(r.s.throttle == 0.0f);
	CHECK(std::fabs(r.s.torsoDeg) <= r.c.torsoYawLimitDeg + 1e-3f);
}

TEST_CASE("mouse steer: each key pair moves the mech the way the screen says (A = left, D = right, forward and in reverse)") {
	for (float throttleKey : {1.0f, -1.0f})
		for (float turn : {1.0f, 0.0f, -1.0f}) {
			SteerRig r;
			Input in = steerIn(throttleKey, 0.0f);
			in.turn = turn;
			for (int i = 0; i < 90; ++i) r.tick(in);
			REQUIRE(r.s.throttle * throttleKey > 0.0f);
			// The way it goes, as an angle left of the screen's forward: the move heading, or its opposite in reverse.
			const float heading = moveYawDeg(r.legs, r.s.torsoDeg, leanFor(in.turn, r.s.throttle), true) + (throttleKey < 0.0f ? 180.0f : 0.0f);
			const float screenLeft = std::sin((heading - r.aim()) * 3.14159265f / 180.0f);
			const float screenForward = std::cos((heading - r.aim()) * 3.14159265f / 180.0f);
			CAPTURE(throttleKey); CAPTURE(turn);
			CHECK(screenLeft == doctest::Approx(turn * 0.70711f).epsilon(0.01));
			CHECK(screenForward * throttleKey > 0.7f);
			CHECK(r.legs - r.aim() == doctest::Approx(leanFor(in.turn, r.s.throttle) * kLeanDeg).epsilon(0.01));   // the legs point along the way it goes
		}
}

TEST_CASE("mouse steer: reverse backs away with the legs facing the aim") {
	SteerRig r;
	Input in = steerIn(-1.0f, 0.0f);
	for (int i = 0; i < 20; ++i) r.tick(in);
	REQUIRE(r.s.throttle < 0.0f);
	in.mouseX = 1.0f;   // S stays held
	for (int i = 0; i < 15; ++i) r.tick(in);   // aim 45 deg left
	in.mouseX = 0.0f;
	for (int i = 0; i < 40; ++i) r.tick(in);
	CHECK(r.legs == doctest::Approx(r.aim()));   // legs face the aim, the mech goes the other way (gait is reverse)
	CHECK(r.tick(in).gesture == kGestureReverse);
}

TEST_CASE("keys steering is unchanged: A/D turn the legs, the mouse never does") {
	State s; Chassis c; c.turnRateDegPerSec = 36.0f; Input in; in.throttleKey = 1.0f; in.mouseX = 1.0f;   // steerByMouse false
	float legs = 0.0f;
	for (int i = 0; i < 30; ++i) legs += step(s, in, c, kDt).rotate;
	CHECK(legs == 0.0f);
	in.turn = 1.0f; in.mouseX = 0.0f;
	CHECK(step(s, in, c, kDt).rotate > 0.0f);
}

TEST_CASE("journal carries the steering mode") {
	TickInput t; t.steer = 2;
	CHECK_FALSE(isIdle(t));
	const auto back = decodeTick(encodeTick(t));
	REQUIRE(back.has_value());
	CHECK(back->steer == 2);
	TickInput u; u.assist = 2; u.sw = -1;
	const auto b2 = decodeTick(encodeTick(u));
	REQUIRE(b2.has_value());
	CHECK(b2->steer == 0); CHECK(b2->assist == 2); CHECK(b2->sw == -1);
}

TEST_CASE("journal carries the pilot mouse settings; rows without them decode as unset (Astra HIGH 12-19 #140)") {
	TickInput t; t.mouseSet = true; t.mouseSens = 2.5f; t.invertY = true;
	CHECK_FALSE(isIdle(t));
	const auto back = decodeTick(encodeTick(t));
	REQUIRE(back.has_value());
	CHECK(back->mouseSet); CHECK(back->mouseSens == 2.5f); CHECK(back->invertY);
	TickInput u; u.held.throttleKey = 1.0f; u.mouseSens = 3.0f; u.invertY = true;   // not journaled this tick: the settings stay out of the row
	const auto b2 = decodeTick(encodeTick(u));
	REQUIRE(b2.has_value());
	CHECK_FALSE(b2->mouseSet); CHECK(b2->mouseSens == 1.0f); CHECK_FALSE(b2->invertY);
	const auto legacy = decodeTick("0 0 3f800000 0 0 0 0");   // a row recorded before weapon ops and mouse settings
	REQUIRE(legacy.has_value());
	CHECK_FALSE(legacy->mouseSet);
	CHECK_FALSE(decodeTick("1000 0 0 0 0 0 0 0").has_value());   // the mouse-settings flag without its tokens is malformed
}

TEST_CASE("blocked mech: a collision drops the numpad cruise too, so it stays stopped with no key held (Astra HIGH 12-19 #141)") {
	State s; Chassis c; bool blocked = false;
	Input set; set.setThrottle = 0.5f;
	for (int i = 0; i < 60; ++i) step(s, i == 0 ? set : Input{}, c, kDt);
	REQUIRE(s.cruise == 0.5f); REQUIRE(s.throttle > 0.0f);
	Input none;
	blockStep(s, none, blocked, true);   // the collision tick
	CHECK(s.throttle == 0.0f);
	CHECK_FALSE(blocked);                // no throttle key held: the block clears at once
	for (int i = 0; i < 30; ++i) { Input idle; blockStep(s, idle, blocked, false); step(s, idle, c, kDt); }
	CHECK(s.throttle == 0.0f);           // it does not drive back into the obstacle
	CHECK(s.cruise < 0.0f);
	Input again; again.setThrottle = 0.5f;   // a new numpad step restarts it
	blockStep(s, again, blocked, false); step(s, again, c, kDt);
	CHECK(s.cruise == 0.5f); CHECK(s.throttle > 0.0f);
}

TEST_CASE("cockpit lens: options clamp to their ranges and the near plane keeps the engine's negative sign") {
	const float wupm = 5.01f;
	const CockpitLens l = cockpitLensFor(10.0f, 90.0f, wupm);
	CHECK(l.nearPlane == doctest::Approx(-0.501f));
	CHECK(l.fovDeg == doctest::Approx(90.0f));
	CHECK(cockpitLensFor(0.0f, 10.0f, wupm).nearPlane == doctest::Approx(-0.0501f));   // 1 cm floor
	CHECK(cockpitLensFor(0.0f, 10.0f, wupm).fovDeg == doctest::Approx(60.0f));
	CHECK(cockpitLensFor(900.0f, 400.0f, wupm).nearPlane == doctest::Approx(-5.01f));  // 1 m ceiling
	CHECK(cockpitLensFor(900.0f, 400.0f, wupm).fovDeg == doctest::Approx(120.0f));
}

TEST_CASE("cockpit FOV restore: the FOV live on entry comes back exactly on leaving, nothing touched outside the cockpit") {
	CockpitFovRestore r;
	float fov = 47.5f;
	CHECK_FALSE(r.step(nullptr, fov));             // tactical: untouched
	CHECK(fov == 47.5f);
	const CockpitLens lens = cockpitLensFor(10.0f, 90.0f, 5.01f);
	CHECK(r.step(&lens, fov));
	CHECK(fov == 90.0f);
	fov = 91.0f;                                    // something else moved it while in the cockpit: the lens wins again
	CHECK(r.step(&lens, fov));
	CHECK(fov == 90.0f);
	CHECK(r.step(nullptr, fov));                    // left the cockpit: the entry FOV is back bit-exact (restore error 0 <= 0.01 deg)
	CHECK(fov == 47.5f);
	CHECK_FALSE(r.step(nullptr, fov));             // and only once
	CHECK(fov == 47.5f);
	fov = 60.0f;                                    // a second visit saves the FOV live at that entry, not the first one
	CHECK(r.step(&lens, fov));
	CHECK(r.step(nullptr, fov));
	CHECK(fov == 60.0f);
}

TEST_CASE("vehicle contact: at most half the mech's tonnage is crushed, heavier blocks") {
	using mc2::collision::VehicleContact; using mc2::collision::vehicleContact;
	CHECK(vehicleContact(80.0f, 20.0f) == VehicleContact::Crush);   // light LRM carrier under an Atlas
	CHECK(vehicleContact(80.0f, 40.0f) == VehicleContact::Crush);   // exactly half
	CHECK(vehicleContact(80.0f, 40.5f) == VehicleContact::Block);
	CHECK(vehicleContact(35.0f, 60.0f) == VehicleContact::Block);   // a light mech never crushes a heavy tank
	CHECK(vehicleContact(35.0f, 17.5f) == VehicleContact::Crush);
}

TEST_CASE("vehicle contact: an airborne vehicle never blocks a mech, a hovercraft does") {
	using mc2::collision::vehicleBlocksMech;
	CHECK(vehicleBlocksMech(35.0f, 60.0f, 0, 0));          // heavy tank on the ground blocks
	CHECK_FALSE(vehicleBlocksMech(35.0f, 60.0f, 0, 2));    // same tank airborne: passes over
	CHECK(vehicleBlocksMech(35.0f, 60.0f, 0, 1));          // heavy hovercraft (level 1) against a ground mech (level 0): blocks, as collsn.cpp touches them
	CHECK_FALSE(vehicleBlocksMech(80.0f, 20.0f, 0, 0));    // light one is crushed, not a block
}

namespace {
using namespace mc2::collision;
// A piloted 95 t mech (extent 12) at (x0,0) stepping 2 wu toward +x against a vehicle at (vx,vy).
StepResult stepAt(float tons, float vehTons, float x0, float vx, float vy, bool piloted = true, bool toCell = true, long vlevel = 0) {
	MechStep m; m.tons = tons; m.extent = 12.0f; m.piloted = piloted; m.fromX = x0; m.toX = x0 + 2.0f; m.toVehicleCell = toCell;
	VehicleFacts v; v.tons = vehTons; v.extent = 20.0f; v.level = vlevel; v.x = vx; v.y = vy;
	return mechStepVsVehicle(m, v);
}
}

TEST_CASE("mech step vs vehicle: the piloted mech touches a vehicle by radius and closing, across a cell border too") {
	CHECK(stepAt(95.0f, 20.0f, 0.0f, 10.0f, 0.0f) == StepResult::Crush);                        // light truck 10 wu ahead (a different cell is no excuse)
	CHECK(stepAt(95.0f, 20.0f, 0.0f, 10.0f, 0.0f, true, false) == StepResult::Crush);
	CHECK(stepAt(95.0f, 50.0f, 0.0f, 10.0f, 0.0f, true, false) == StepResult::Block);           // heavier than half: stops, wherever its cell is
	CHECK(stepAt(95.0f, 47.5f, 0.0f, 10.0f, 0.0f) == StepResult::Crush);                        // exactly half
	CHECK(stepAt(95.0f, 20.0f, 0.0f, 45.0f, 0.0f) == StepResult::Pass);                         // 45 wu away: outside the 32 wu radius sum, standing or not
	CHECK(stepAt(95.0f, 20.0f, 0.0f, -10.0f, 0.0f) == StepResult::Pass);                        // behind the mech: moving apart
	CHECK(stepAt(95.0f, 50.0f, 0.0f, 10.0f, 0.0f, true, true, 2) == StepResult::Pass);          // airborne
	CHECK(stepAt(95.0f, 50.0f, 0.0f, 10.0f, 0.0f, true, true, 1) == StepResult::Block);         // hovercraft
}

TEST_CASE("mech step vs vehicle: an AI mech touches only a vehicle whose own cell its step enters (no freezing beside parked vehicles, no crushing passers-by)") {
	CHECK(stepAt(95.0f, 50.0f, 0.0f, 30.0f, 0.0f, false, false) == StepResult::Pass);           // diagonal pass: 12 + 20 = 32 > 30.17, but the cell is not the vehicle's
	CHECK(stepAt(95.0f, 20.0f, 0.0f, 30.0f, 0.0f, false, false) == StepResult::Pass);           // a friendly truck passed at 30 wu is not crushed
	CHECK(stepAt(95.0f, 50.0f, 0.0f, 10.0f, 0.0f, false, true) == StepResult::Block);
	CHECK(stepAt(95.0f, 20.0f, 0.0f, 10.0f, 0.0f, false, true) == StepResult::Crush);
	CHECK(stepAt(95.0f, 20.0f, 0.0f, 45.0f, 0.0f, false, true) == StepResult::Pass);            // same cell but 45 wu away: not touched
}

TEST_CASE("mech step vs vehicle: wrecks, withdrawn and (for AI) disabled vehicles are not in the way") {
	MechStep m; m.tons = 95.0f; m.extent = 12.0f; m.piloted = false; m.fromX = 0.0f; m.toX = 2.0f; m.toVehicleCell = true;
	VehicleFacts v; v.tons = 60.0f; v.extent = 20.0f; v.x = 10.0f;
	CHECK(mechStepVsVehicle(m, v) == StepResult::Block);
	v.disabled = true; CHECK(mechStepVsVehicle(m, v) == StepResult::Pass);                      // the planner path runs through a disabled hulk
	m.piloted = true; CHECK(mechStepVsVehicle(m, v) == StepResult::Block);                      // the player does not walk through one
	v.disabled = false; v.tangible = false; CHECK(mechStepVsVehicle(m, v) == StepResult::Pass);  // withdrawn from the map
	v.tangible = true; v.destroyed = true; CHECK(mechStepVsVehicle(m, v) == StepResult::Pass);
	v.destroyed = false; v.exists = false; CHECK(mechStepVsVehicle(m, v) == StepResult::Pass);
}

TEST_CASE("pilot camera follow: three full turns each way in steps never move the yaw the long way (the production follow line)") {
	for (float gain : {0.12f, 1.0f})
		for (float dir : {1.0f, -1.0f}) {
			float yaw = 100.0f;
			for (float target = 100.0f; std::fabs(target - 100.0f) <= 3 * 360.0f + 1.0f; target += dir * 20.0f) {
				const float before = std::fabs(angleDeltaDeg(target, yaw));
				const float next = followYaw(yaw, target, gain);
				CHECK(std::fabs(angleDeltaDeg(target, next)) <= before + 1e-3f);      // never farther from the target after a step
				CHECK(std::fabs(next - yaw) <= 180.0f * gain + 1e-3f);                // and never a step beyond half a turn
				yaw = next;
			}
		}
	CHECK(followYaw(641.0f, 100.0f, 1.0f) == doctest::Approx(820.0f));   // 641 against 100: the shortest way is +179, the old fmod line gave -181
	CHECK(followYaw(-641.0f, -100.0f, 1.0f) == doctest::Approx(-820.0f));
}

TEST_CASE("pilot camera follow: the shortest-way delta is within +-180 for every pair of headings, including drifted ones") {
	for (float a = -1080.0f; a <= 1080.0f; a += 15.0f)
		for (float b = -1080.0f; b <= 1080.0f; b += 15.0f) {
			const float d = angleDeltaDeg(a, b);
			CHECK(d >= -180.0f); CHECK(d <= 180.0f);
			float wrapped = std::fmod(b + d - a, 360.0f);
			CHECK(std::fabs(wrapped) < 1e-3f);   // b + d lands on a modulo 360
		}
}

TEST_CASE("pilot camera follow: a yaw chasing a target across the +-180 seam never turns the long way") {
	for (float start = -540.0f; start <= 540.0f; start += 10.0f) {
		float yaw = start; const float target = 179.0f;
		const float expect = angleDeltaDeg(target, start);
		yaw += angleDeltaDeg(target, yaw) * 0.5f;
		CHECK(std::fabs(angleDeltaDeg(target, yaw)) <= std::fabs(expect) + 1e-3f);
	}
}

TEST_CASE("pilot torso sanitising: garbage angles and limits never reach the move heading or the camera (Turkina read -1121747200)") {
	const float bad[] = {-1121747200.0f, 1.0e9f, -3.0e38f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
	                     -std::numeric_limits<float>::infinity(), 540.0f, -271.0f, 0.0f, 179.9f, -180.0f, 180.0f};
	for (float limit : {0.0f, 45.0f, 90.0f, 120.0f, 180.0f, -5.0f, 400.0f, std::numeric_limits<float>::quiet_NaN(), -1.1e9f}) {
		const float lim = sanitizeTorsoLimit(limit);
		CHECK(lim >= 0.0f); CHECK(lim <= 180.0f);
		for (float t : bad) {
			const float v = sanitizeTorso(t, lim);
			CHECK(std::isfinite(v)); CHECK(v >= -lim); CHECK(v <= lim);
			const float yaw = moveYawDeg(37.0f, v, 1.0f, true);   // move heading stays within legs +- (limit + lean)
			CHECK(std::fabs(angleDeltaDeg(yaw, 37.0f)) <= lim + kLeanDeg + 1e-3f);
		}
	}
	CHECK(sanitizeTorso(30.0f, 90.0f) == 30.0f);     // a sane torso is untouched
	CHECK(sanitizeTorso(-90.0f, 90.0f) == -90.0f);
	CHECK(sanitizeTorsoLimit(90.0f) == 90.0f);
	CHECK(sanitizeTorso(-1121747200.0f, 90.0f) == sanitizeTorso(-1121747200.0f, 90.0f));
}

TEST_CASE("pilot steering sweep: at every legs heading and torso angle in range, W moves along the screen forward and A turns the view left") {
	// screen forward = the torso's world heading (the camera follows it); the mover translates along moveYawDeg. They must agree at every angle incl. the wrap.
	for (float legs = -540.0f; legs <= 540.0f; legs += 15.0f)
		for (float torso = -120.0f; torso <= 120.0f; torso += 15.0f) {
			const float camHeading = legs + torso;
			CHECK(std::fabs(angleDeltaDeg(moveYawDeg(legs, torso, 0.0f, false), camHeading)) < 1e-3f);
			CHECK(std::fabs(angleDeltaDeg(moveYawDeg(legs, torso, 0.0f, true), camHeading)) < 1e-3f);
		}
	for (float torso0 : {-170.0f, -90.0f, 0.0f, 90.0f, 170.0f}) {   // A (turn left, keys steering) turns the heading left, never right, wherever the torso is
		State s; s.torsoDeg = torso0; Chassis c; Input in; in.turn = 1.0f;
		CHECK(step(s, in, c, kDt).rotate > 0.0f);
		in.turn = -1.0f;
		CHECK(step(s, in, c, kDt).rotate < 0.0f);
	}
}

TEST_CASE("pilot mode is not available in a network match, option or gate on or not") {
	CHECK(pilotAvailable(true, false));
	CHECK_FALSE(pilotAvailable(true, true));
	CHECK_FALSE(pilotAvailable(false, false));
	CHECK_FALSE(pilotAvailable(false, true));
}

TEST_CASE("F8 is the weapon-view key only while pilot mode is not asked for, in a match or not") {
	CHECK(f8TogglesWeaponView(false, false));
	CHECK_FALSE(f8TogglesWeaponView(false, true));
	CHECK(f8TogglesWeaponView(true, true));       // Shift+F8: the rings, even with pilot mode asked for
}

TEST_CASE("pilot HUD reads live sim only with a mech taken or just handed back, never for the option alone") {
	CHECK_FALSE(hudReadsLiveSim(false, false, false));
	CHECK_FALSE(hudReadsLiveSim(false, true, true));    // option off: nothing of the pilot exists
	CHECK_FALSE(hudReadsLiveSim(true, false, false));   // pilot mode on in tactical play: the early kick stays on
	CHECK(hudReadsLiveSim(true, true, false));
	CHECK(hudReadsLiveSim(true, false, true));          // the released mech's first AI ticks are still validated against the live list
}

TEST_CASE("released mech defers the early kick only while its tracking ticks last, then the kick returns") {
	CHECK(releaseTracked(true, 200));
	CHECK(releaseTracked(true, 1));
	CHECK_FALSE(releaseTracked(true, 0));               // expired (the session also nulls relMech there)
	CHECK_FALSE(releaseTracked(false, 200));
	CHECK(hudReadsLiveSim(true, false, releaseTracked(true, 5)));
	CHECK_FALSE(hudReadsLiveSim(true, false, releaseTracked(true, 0)));
}

TEST_CASE("HUD quiescence assert follows the latched live decision: tactical frames with a tick in flight do not assert") {
	CHECK_FALSE(hudAssertsQuiescent(true, hudReadsLiveSim(true, false, false)));   // early kick on, tick may run through the draw
	CHECK(hudAssertsQuiescent(true, hudReadsLiveSim(true, true, false)));          // mech taken: the kick was deferred, so the assert holds
	CHECK_FALSE(hudAssertsQuiescent(false, true));
}

TEST_CASE("own-body cull reads the pre-kick snapshot: a possess or view change in a tick in flight cannot reach renderView") {
	int a = 0, b = 0;
	CHECK_FALSE(ownBodyHiddenFromSnapshot(true, nullptr, &a, true));   // snapshot says no cockpit mech: a live possess mid-draw changes nothing
	CHECK(ownBodyHiddenFromSnapshot(true, &a, &a, false));             // snapshot says cockpit: a live release mid-draw changes nothing
	CHECK_FALSE(ownBodyHiddenFromSnapshot(true, &a, &b, true));        // only the snapshotted mech is culled
	CHECK_FALSE(ownBodyHiddenFromSnapshot(true, nullptr, nullptr, true));
	CHECK(ownBodyHiddenFromSnapshot(false, nullptr, &a, true));        // no hook call (serial draw): the live answer
	CHECK_FALSE(ownBodyHiddenFromSnapshot(false, &a, &a, false));
}

TEST_CASE("replay P rows: a settings-only tick is not journaled, a gameplay action is") {
	TickInput s;
	s.assist = 2; s.steer = 1; s.mouseSet = true; s.mouseSens = 1.5f;
	CHECK_FALSE(isIdle(s));                       // the settings alone still encode
	CHECK(journalWorthy(s, true));                // possessed: a steering/assist/mouse change alters the sim, so it is a row (r6)
	TickInput st; st.steer = 1;
	CHECK(journalWorthy(st, true));
	CHECK_FALSE(journalWorthy(s, false));
	TickInput k = s;
	k.held.throttleKey = 1.0f;
	CHECK(journalWorthy(k, true));                // keys with a possessed mech: the row carries the settings too
	CHECK_FALSE(journalWorthy(k, false));         // keys with no mech: nothing accepted
	TickInput f; f.toggle = true;
	CHECK(journalWorthy(f, false));               // F8 is the action that takes a mech
	CHECK_FALSE(journalWorthy(TickInput{}, true));
}

TEST_CASE("jump edge: possess clears only the pending press; a key held through F8/Tab makes no new hop (900 r8)") {
	JumpEdge j;
	j.tick(true); j.tick(true);
	j.possess();
	CHECK_FALSE(j.pending);
	j.tick(true);
	CHECK_FALSE(j.pending);                       // still held: no press, so the next mech does not hop
	j.tick(false); j.tick(true);
	CHECK(j.pending);                             // let go and press again: one hop
	// record sees the key live before possession, playback only from the possess row: both end the possess tick with pending false, prev = held
	JumpEdge rec, play;
	for (int i = 0; i < 6; ++i) {
		rec.tick(true); play.tick(i < 3 ? false : true);
		if (i == 3) { rec.possess(); play.possess(); }
		if (i >= 3) CHECK(rec.pending == play.pending);
	}
}

TEST_CASE("pilot cooling: only working converted sinks get extra dissipation") {
	CHECK(coolingCapacity(53000, 49, 100) == 53000);
	CHECK(coolingCapacity(53000, 49, 150) == 55000);
	CHECK(coolingCapacity(56000, 40, 200) == 72000);
	CHECK(coolingCapacity(44000, 40, 200) == 48000);
	CHECK(coolingCapacity(40000, 40, 200) == 40000);
	CHECK(coolingCapacity(30000, 0, 200) == 30000);
	CHECK(coolingCapacity(std::numeric_limits<int>::max(), 1, 200) == std::numeric_limits<int>::max());
}

TEST_CASE("heat per mech: a switch hands the next mech no heat, and Tab, Tab does not clear a shutdown (900 r8)") {
	const HeatSlot hot{10000, true, 100};
	const HeatSlot fresh{};                                                    // mech B was never possessed: possess() starts it cool and running
	CHECK(fresh.heatMilli == 0);
	CHECK_FALSE(fresh.shutdown);
	const HeatSlot back = heatAfterAway(hot, 110, 5, 10000);                   // back to A after 10 ticks: still hot, still shut down
	CHECK(back.heatMilli == 9950);
	CHECK(back.shutdown);
	CHECK(heatAfterAway(hot, 100000, 5, 10000).heatMilli == 7000);             // the cooling is capped at 600 ticks
	CHECK_FALSE(heatAfterAway(HeatSlot{6000, true, 0}, 600, 5, 10000).shutdown);   // cooled to half capacity: restarts
}

TEST_CASE("tactical GUI block: a pilot view hides it until the mission has ended, then the results show (900 r8)") {
	CHECK_FALSE(tacticalGuiDrawn(true, true, false));
	CHECK(tacticalGuiDrawn(true, true, true));       // won while in chase or cockpit view: results and the end run now
	CHECK(tacticalGuiDrawn(true, false, false));
	CHECK_FALSE(tacticalGuiDrawn(false, true, true));
}

TEST_CASE("F8 routing: plain F8 possesses only with pilot mode in force (900 r8)") {
	CHECK_FALSE(f8Possesses(true, true));
	CHECK(f8Possesses(false, true));
	CHECK_FALSE(f8Possesses(false, false));
}

TEST_CASE("MW4 display: a far contact takes no radar slot, a long objective name stays inside the strip (1171)") {
	CHECK(radarRange(false, 900, false) == 600);
	CHECK(radarRange(true, 900, false) == 900);
	CHECK(radarRange(true, 900, true) == 600);
	CHECK(radarRange(true, 0, false) == 600);
	CHECK(mw4BlipInRange(100.0f, 0.0f, 600.0f));
	CHECK(mw4BlipInRange(-300.0f, 500.0f, 600.0f));
	CHECK_FALSE(mw4BlipInRange(500.0f, 500.0f, 600.0f));
	CHECK(mw4KeepInside(948.0f, 93.0f, 480.0f, 960.0f) == 867.0f);
	CHECK(mw4KeepInside(500.0f, 93.0f, 480.0f, 960.0f) == 573.0f);
	CHECK(mw4KeepInside(700.0f, 93.0f, 480.0f, 960.0f) == 700.0f);
}

TEST_CASE("MW4 display: a name longer than the frame buffer is cut with dots, never silently") {
	char out[40];
	mw4DisplayName(out, sizeof out, " 2. Destroy All Bandits at Base Gemini South");
	const std::string s(out);
	CHECK(s.size() <= sizeof out - 1);
	CHECK(s.size() >= 3);
	CHECK(s.substr(s.size() - 3) == "...");
	mw4DisplayName(out, sizeof out, "Flea (MW4)");
	CHECK(std::string(out) == "Flea");
}

TEST_CASE("MW4 display layout: no two panels overlap and all stay inside the window at 16:9, 21:9, 4:3 and 4K (1171)") {
	struct Shape { float w, h; };
	static const Shape shapes[] = {{1920, 1080}, {2560, 1080}, {1440, 1080}, {3840, 2160}, {1280, 1024}};
	for (const Shape& s : shapes) {
		for (int rows : {1, 6, 16}) {
			const Mw4Layout L = makeMw4Layout(s.w, s.h, rows);
			const HudRect* r[] = {&L.heading, &L.lance, &L.weapons, &L.radar, &L.heatBox, &L.heatBar, &L.jumpBar, &L.throttleBar, &L.speedBox, &L.target, &L.own};
			const int n = static_cast<int>(std::size(r));
			for (int i = 0; i < n; ++i) {
				CHECK(r[i]->x >= 0.025f * s.w - 0.5f);
				CHECK(r[i]->y >= 0.0f);
				CHECK(r[i]->x + r[i]->w <= s.w - 0.025f * s.w + 0.5f);
				CHECK(r[i]->y + r[i]->h <= s.h);
				for (int j = i + 1; j < n; ++j)
					CHECK_MESSAGE((r[i]->x + r[i]->w <= r[j]->x || r[j]->x + r[j]->w <= r[i]->x || r[i]->y + r[i]->h <= r[j]->y || r[j]->y + r[j]->h <= r[i]->y), "panels ", i, " and ", j, " overlap at ", s.w, "x", s.h, " rows ", rows);
			}
		}
	}
}

TEST_CASE("pilot zoom and initial camera replay alongside mouse settings and legacy rows") {
	for (int wheel : {-15, -1, 0, 1, 15}) {
		TickInput row;
		row.wheel = wheel;
		CHECK(journalWorthy(row, true) == (wheel != 0));
		row.toggle = true; row.camera = 3; row.mouseSet = true; row.mouseSens = 2.0f; row.invertY = true;
		const auto replay = decodeTick(encodeTick(row));
		REQUIRE(replay);
		CHECK(replay->wheel == wheel);
		CHECK(replay->camera == 3);
		CHECK(replay->invertY);
		CHECK(replay->mouseSens == 2.0f);
	}
	const auto old = decodeTick("10 0 0 0 0 0 0");
	REQUIRE(old);
	CHECK(old->camera == 0);
	CHECK(old->wheel == 0);
}

TEST_CASE("pilot targets aircraft at the paired sim nodes, vehicle hitnode or skeleton, without double lift") {
	using namespace camera;
	CHECK(moveLevelForType(MOVETYPE_AIR) == 2);
	CHECK(moveLevelForType(MOVETYPE_DRONE) == 2);
	CHECK(moveLevelForType(MOVETYPE_GROUND) != 2);
	FlightCentre aircraft{{20, 3, 8}};
	aircraft.include({18,3,70}); aircraft.include({22,3,72});
	const Vec3 c = aircraft.centre(false, 6);
	CHECK(c.x == 20); CHECK(c.z == 71);
	FlightCentre vehicle{{20, 3, 8}};
	vehicle.include({20,3,8}); vehicle.include({0,0,0});
	vehicle.include({20,3,std::numeric_limits<float>::quiet_NaN()});
	CHECK(vehicle.centre(false, 6).z == 14);
	CHECK(vehicle.centre(true, 6).z == 8);
	vehicle.include({20,3,83});
	CHECK(vehicle.centre(false, 6).z == 83);
}

TEST_CASE("pilot can point at, select and dwell-lock a close high contact in both views at either zoom") {
	using namespace camera;
	const Vec3 base{0,-6,0}, airborne{0,-6,90};
	const float range = len(airborne);
	CHECK_FALSE(mc2_fx_aim::weaponRangeAccepts(30,100,len(base),0));
	CHECK(mc2_fx_aim::weaponRangeAccepts(30,100,range,0));
	CHECK_FALSE(mc2_fx_aim::weaponRangeAccepts(30,80,range,0));
	for (float zoom : {kZoomMin, kZoomMax})
	for (bool cockpit : {false, true})
	for (float lift : {0.f, 20.f}) {
		const float h = (cockpit ? 6.5f : kAnchorHeightM) + lift;
		const float elevation = deg(std::atan2(airborne.z - h, -airborne.y));
		const Rig r = cockpit ? cockpitRig({0,0,h}, 0, elevation) :
			placeChase(chaseRig({}, 0, elevation + kNeutralPitchDeg, lift, 7, 1, zoom),
				1, -1, {}, [](Vec3 p) { return p.y * 0.7f; }).rig;
		CHECK(r.forward.z > 0.99f);
		CHECK(r.eye.z >= 0);
		CHECK(sightHit(r, airborne, 7, 7).has_value());
		CHECK_FALSE(sightHit(r, base, 7, 7).has_value());
		TargetCand cand[] = {{31, range}, {8, 45}};
		CHECK(pickTarget(kOpTargetReticle, cand, 0, 31) == 31);
		for (auto contact : {CONTACT_NONE, CONTACT_SENSOR_QUALITY_1, CONTACT_VISUAL}) {
			MissileLock lock;
			const bool seen = mc2::contactVisibility(contact).blip;
			const bool hit = seen && sightHit(r, airborne, 7, 7).has_value();
			for (int i = 0; i < kLockDwellTicks; ++i) lock = lockStep(lock, {hit ? 31u : 0u, true});
			CHECK(lock.locked == (contact != CONTACT_NONE));
			if (lock.locked) {
				CHECK(missileAimSource(false, false, lock.locked) == MissileAim::ReticleLock);
				CHECK_FALSE(lockStep(lock, {}).locked);
			}
		}
	}
}

TEST_CASE("pilot vertical bolt travels to contact instead of arriving at zero horizontal distance") {
	CHECK(impactSurface(90, 0, 4, .02f) == Surface::Air);
	CHECK(impactSurface(4, 0, 4, .02f) == Surface::Water);
	CHECK(impactSurface(6.001f, 6, 4, .02f) == Surface::Land);
	CHECK(remainingSquared(kSightPoint, 0,0,80) == 6400);
	CHECK(remainingSquared(kSightPoint, 0,0,0) == 0);
	CHECK_FALSE(reachedSightPoint(remainingSquared(kSightPoint, 0,0,20), 10, false));
	CHECK_FALSE(reachedSightPoint(remainingSquared(kSightPoint, 0,0,10), 10, true));
	CHECK(reachedSightPoint(remainingSquared(kSightPoint, 0,0,10), 10, false));
	CHECK(reachedSightPoint(remainingSquared(kSightPoint, 3,4,0), 10, false));
	for (int stock : {-1,0,1}) CHECK(remainingSquared(stock, 3,4,80) == 25);
}

TEST_CASE("pilot mouse tracker: one baseline that dies when it means nothing") {
	mc2::pilot::mouse::Tracker t;
	t.step(true, 0.4f, 0.5f);
	t.step(false, 0.4f, 0.5f);   // focus lost at 0.4
	CHECK(t.step(true, 0.5f, 0.5f).dx == 0.0f);   // back at 0.5: only a new baseline
	t.step(false, 0.5f, 0.5f);   // menu and back
	CHECK(t.step(true, 0.6f, 0.5f).dx == 0.0f);
	t.step(true, 0.8f, 0.5f); t.recentred(false);   // recentring suppressed: the pointer stays
	CHECK(t.step(true, 0.81f, 0.5f).dx == doctest::Approx(0.01f));
	CHECK(t.step(false, 0.9f, 0.5f).dx == 0.0f);   // tactical view: not active, no travel
	t.step(true, 0.3f, 0.3f);
	CHECK(t.step(true, 0.35f, 0.3f).dx == doctest::Approx(0.05f));   // plain move = its delta
	t.step(true, 0.76f, 0.3f); t.recentred(true);   // the warp landed: measured from the centre
	CHECK(t.step(true, 0.57f, 0.3f).dx == doctest::Approx(0.07f));
}

TEST_CASE("a held mech is steered only while a pilot view shows; the tactical step leaves it to orders") {
	for (bool held : {false, true})
		for (bool pilotView : {false, true})
			CHECK(pilotDrives(held, pilotView) == (held && pilotView));
	CHECK_FALSE(pilotDrives(true, false));   // F7 tactical step: orders and return fire
}

TEST_CASE("pilot hint: keyboard and no-mech text stay, a pad names its button or the Controls page") {
	char b[96];
	CHECK(std::string(pilotHintText(false, false, "Back", b)) == "Pilot mode on: select a mech and press F8");
	CHECK(std::string(pilotHintText(true, true, "Back", b)) == "No mech to pilot");
	CHECK(std::string(pilotHintText(false, true, "Back", b)) == "Pilot mode on: select a mech and press Back (or F8)");
	for (const char* unbound : {static_cast<const char*>(nullptr), ""}) {
		const std::string t = pilotHintText(false, true, unbound, b);
		CHECK(t.find("Pilot: take / release mech in Options > Controls") != std::string::npos);
		CHECK(t.size() < sizeof b - 1);   // not cut by the buffer: the closing "(or press F8)" is there
		CHECK(t.ends_with("(or press F8)"));
	}
	const std::string longName(24, 'W');
	const char* r = pilotHintText(false, true, longName.c_str(), b);
	CHECK(std::strlen(r) < sizeof b);
	CHECK(std::string(r).find(longName) != std::string::npos);
}

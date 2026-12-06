// Trigger paths: code/pilot_drive_core.h.
#include "pilot_drive_core.h"
#include "doctest.h"

using namespace mc2::pilot;
static constexpr float kDt = 1.0f / 30.0f;

TEST_CASE("pilot throttle holds and sweeps at a fixed rate") {
	State s; Chassis c; Input in;
	in.throttleKey = 1.0f;
	for (int i = 0; i < 30; ++i) step(s, in, c, kDt);   // 1 s held
	CHECK(s.throttle == doctest::Approx(kThrottleRatePerSec).epsilon(0.001));
	in.throttleKey = 0.0f;
	for (int i = 0; i < 90; ++i) step(s, in, c, kDt);   // released: the setting HOLDS
	CHECK(s.throttle == doctest::Approx(kThrottleRatePerSec).epsilon(0.001));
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
	in.fullThrottle = true; step(s, in, c, kDt); CHECK(s.throttle == 1.0f);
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

TEST_CASE("pilot torso twist stays inside the limits") {
	State s; Chassis c; c.torsoYawLimitDeg = 60.0f; Input in; in.twistKey = 1.0f;
	for (int i = 0; i < 600; ++i) step(s, in, c, kDt);
	CHECK(s.torsoDeg == doctest::Approx(60.0f));
	in.twistKey = -1.0f;
	for (int i = 0; i < 600; ++i) step(s, in, c, kDt);
	CHECK(s.torsoDeg == doctest::Approx(-60.0f));
}

TEST_CASE("pilot torso rides with the legs while turning") {
	State t; Chassis c; Input in; in.turn = 1.0f;
	const Output o = step(t, in, c, kDt);
	CHECK(o.rotate > 0.0f);
	CHECK(t.torsoDeg == doctest::Approx(0.0f));
	CHECK(o.rotateTorso == doctest::Approx(0.0f));
}

TEST_CASE("pilot aim pitch follows the pointer within its limit") {
	State s; Chassis c; Input in; in.mouseY = 0.5f; step(s, in, c, kDt);
	CHECK(s.aimPitchDeg == doctest::Approx(12.5f));
	in.mouseY = 9.0f; step(s, in, c, kDt); CHECK(s.aimPitchDeg == doctest::Approx(c.aimPitchLimitDeg));
}

TEST_CASE("pilot step is deterministic") {
	auto run = [] { State s; Chassis c; Input in; in.throttleKey = 1; in.turn = 0.3f; in.mouseX = 0.2f; float acc = 0;
		for (int i = 0; i < 500; ++i) { acc += step(s, in, c, kDt).rotateTorso + s.throttle; } return acc; };
	CHECK(run() == run());
}

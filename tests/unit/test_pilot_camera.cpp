// Trigger paths: code/pilot_camera.h.
#include "pilot_camera.h"
#include "doctest.h"

using namespace mc2::pilot;
using camera::Vec3;
static constexpr float kEps = 1.0e-3f;

TEST_CASE("pilot chase rig at neutral aim is the walking rig: 30 m behind the mech, pitch atan(12/70)") {
	const camera::Rig r = camera::chaseRig({0.0f, 0.0f, 0.0f}, 0.0f, 0.0f, 0.0f, 0.0f);   // yaw 0 looks along -y
	CHECK(r.eye.x == doctest::Approx(0.0f).epsilon(kEps));
	CHECK(r.eye.y == doctest::Approx(30.0f).epsilon(kEps));
	CHECK(r.eye.z == doctest::Approx(camera::kAnchorHeightM + 5.1429f).epsilon(kEps));   // 30 * tan(9.7276 deg) over the framing point
	CHECK(r.pitchDeg == doctest::Approx(9.7276f).epsilon(kEps));
	CHECK(r.forward.z < 0.0f);   // looking down
}

TEST_CASE("pilot chase rig pitch stays in the pilot range at both aim limits") {
	CHECK(camera::chaseRig({0, 0, 0}, 0.0f, -45.0f, 0.0f, 0.0f).pitchDeg == doctest::Approx(camera::kPitchMaxDeg));
	CHECK(camera::chaseRig({0, 0, 0}, 0.0f, 100.0f, 0.0f, 0.0f).pitchDeg == doctest::Approx(camera::kPitchMinDeg));
	CHECK(camera::chaseRig({0, 0, 0}, 0.0f, -20.0f, 0.0f, 0.0f).pitchDeg == doctest::Approx(29.7276f).epsilon(kEps));
	for (float aim = -45.0f; aim <= 45.0f; aim += 5.0f) {
		const float p = camera::chaseRig({0, 0, 0}, 37.0f, aim, 0.0f, 0.0f).pitchDeg;
		CHECK(p >= camera::kPitchMinDeg);
		CHECK(p <= camera::kPitchMaxDeg);
		CHECK(p < 60.0f);   // never a top-down view
	}
}

TEST_CASE("pilot chase rig keeps the mech in its frame slot at every aim, at every arm length and through a jump") {
	for (float lift : {0.0f, 25.0f})
		for (float aim = -45.0f; aim <= 45.0f; aim += 15.0f) {
			const camera::Rig r = camera::chaseRig({100.0f, -50.0f, 7.0f}, 123.0f, aim, lift, 7.0f);
			const Vec3 toMech = camera::sub(r.slot, r.eye);
			CHECK(camera::len(toMech) == doctest::Approx(31.235f).epsilon(kEps));                            // the mech never leaves its slot relative to the eye ...
			const float off = camera::deg(std::acos(camera::dot(toMech, r.forward) / camera::len(toMech)));
			CHECK(off == doctest::Approx(12.96f).epsilon(1.0e-3f));                                      // ... 13 deg beside the axis (the shoulder offset), the same at every pitch
			CHECK(camera::dot(camera::sub(r.anchor, r.eye), r.forward) == doctest::Approx(camera::kArmLengthM).epsilon(1.0e-3f));   // the anchor itself sits on the view axis
			CHECK(camera::len(camera::sub(r.focus, r.eye)) == doctest::Approx(camera::kFocusAheadM).epsilon(kEps));   // the walking rig's camera range: it never moves with the arm
			CHECK(r.slot.z == doctest::Approx(7.0f + camera::kAnchorHeightM + lift).epsilon(kEps));                      // the jump lifts the whole rig
			for (float d : {8.0f, 17.5f}) {   // the arm pulled in: the eye slides toward the mech, the view does not turn
				const camera::Rig e = camera::withArm(r, d);
				const Vec3 pulled = camera::sub(e.slot, e.eye);
				CHECK(camera::len(pulled) == doctest::Approx(d).epsilon(kEps));
				CHECK(camera::deg(std::acos(camera::dot(pulled, e.forward) / camera::len(pulled))) == doctest::Approx(off).epsilon(1.0e-3f));
				CHECK(e.pitchDeg == r.pitchDeg);
				CHECK(camera::len(camera::sub(e.focus, e.eye)) == doctest::Approx(camera::kFocusAheadM).epsilon(kEps));
			}
		}
}

TEST_CASE("pilot spring arm: a blocked line pulls the eye in short of the blocker") {
	const Vec3 a{0, 0, 0}, u{0, 1, 0, };
	const camera::Blocker sphere{{0.0f, 20.0f, 0.0f}, 5.0f, 0.0f};
	const camera::Blocker none{{50.0f, 0.0f, 0.0f}, 3.0f, 0.0f};
	const camera::Blocker behind{{0.0f, -3.0f, 0.0f}, 2.0f, 0.0f};
	const camera::Arm clear = camera::springArm(a, u, 30.0f, 8.0f, 1.5f, {none});
	CHECK(clear.distance == doctest::Approx(30.0f));
	CHECK_FALSE(clear.pulled);
	CHECK_FALSE(clear.blocked);
	const camera::Arm arm = camera::springArm(a, u, 30.0f, 8.0f, 1.5f, {sphere, none, behind});
	CHECK(arm.distance == doctest::Approx(13.5f));   // enters the sphere at 15 m, stops 1.5 m short
	CHECK(arm.pulled);
	CHECK_FALSE(arm.blocked);
	CHECK(camera::entryDistance(a, u, behind) < 0.0f);   // behind the anchor: not between the mech and the eye
}

TEST_CASE("pilot spring arm: never nearer than the minimum distance; the eye is still blocked when the mech stands in it") {
	const Vec3 a{0, 0, 0}, u{0, 1, 0};
	const camera::Blocker onMech{{0.0f, 5.0f, 0.0f}, 4.0f, 0.0f};          // entry 1 m from the anchor
	const camera::Arm arm = camera::springArm(a, u, 30.0f, 8.0f, 1.5f, {onMech});
	CHECK(arm.distance == doctest::Approx(8.0f));
	CHECK(arm.pulled);
	CHECK(arm.blocked);
	const camera::Blocker around{{0.0f, 0.0f, 0.0f}, 10.0f, 0.0f};         // the anchor is inside it: pulling in cannot help, so it is not the arm's
	const camera::Arm ign = camera::springArm(a, u, 30.0f, 8.0f, 1.5f, {around});
	CHECK(ign.distance == doctest::Approx(30.0f));
	CHECK(camera::entryDistance(a, u, around) == doctest::Approx(-1.0f));
}

// Project a traced point in the basis reconstructed by the engine from yaw, pitch and focus.
static void checkSight(const camera::Rig& view, Vec3 hit) {
	const float y = camera::rad(view.yawDeg), p = camera::rad(view.pitchDeg);
	const Vec3 axis{std::sin(y)*std::cos(p), -std::cos(y)*std::cos(p), -std::sin(p)};
	const Vec3 up{std::sin(y)*std::sin(p), -std::cos(y)*std::sin(p), std::cos(p)};
	const Vec3 right{std::cos(y), std::sin(y), 0};
	const Vec3 eye = camera::sub(view.focus, camera::mul(axis, camera::kFocusAheadM));
	const Vec3 point = camera::sub(hit, eye);
	const float height = 2 * camera::dot(point, axis) * std::tan(camera::rad(20)); // 40 degree vertical field
	REQUIRE(height > 0);
	CHECK(std::fabs(camera::dot(point, up)) < 0.01f * height);
	CHECK(std::fabs(camera::dot(point, right)) < 0.01f * height);
}

TEST_CASE("pilot sight stays within one percent of screen height on grades at either zoom stop, jumping and obstructed") {
	for (int slope : {-35, -25, -15, -10, 0, 10, 15, 25, 35})
	for (float size : {1.0f, 2.2f})
	for (float zoom : {0.6f, 1.0f, 1.8f})
	for (float lift : {0.0f, 25.0f})
	for (float shoulder : {-7.f, 0.f, 7.f})
	for (float aim : {-45.f, 0.f, 30.f, 60.f, 99.6f}) {
		const auto floor = [=](Vec3 v) { return 8.f + (v.y - 40.f) * std::tan(camera::rad(float(slope))); };
		const auto r = camera::chaseRig({-50,40,8}, 0, aim, lift, shoulder, size, zoom);
		const Vec3 arm = camera::sub(r.eye, r.slot);
		const Vec3 obstacle = camera::add(r.slot, camera::mul(arm, 0.7f));
		for (bool blocked : {false, true}) {
			std::vector<camera::Blocker> bs;
			if (blocked) bs.push_back({obstacle, 2, 0});
			const auto placed = camera::placeChase(r, size, -1, bs, floor);
			const auto& v = placed.rig;
			if (blocked) CHECK(placed.arm.distance < 0.7f * camera::len(arm));
			CHECK(v.eye.z >= floor(v.eye) + camera::kClearanceM - kEps);
			CHECK(v.pitchDeg == r.pitchDeg);
			CHECK(v.pitchDeg <= 50);
			CHECK(v.slot.z == doctest::Approx(8 + 7.77f * size + lift));
			const Vec3 slot = camera::sub(v.slot, v.eye);
			CHECK(camera::dot(slot, v.forward) / camera::len(slot) ==
				doctest::Approx(-camera::dot(arm, r.forward) / camera::len(arm)).epsilon(kEps));
			for (float t : {4.f, 26.f, 1500.f})
				checkSight(v, camera::add(v.eye, camera::mul(v.forward, t)));
		}
	}
}

TEST_CASE("pilot aims above a crest without turning down and the cockpit follows the same optical axis") {
	const auto crest = [](Vec3 p) { return p.y > 11 && p.y < 15 ? 12.f : 0.f; };
	const auto r = camera::chaseRig({}, 0, camera::kNeutralPitchDeg, 0, 7);
	const auto placed = camera::placeChase(r, 1, 30, {}, crest);
	CHECK(placed.rig.eye.y <= 11);
	CHECK(placed.rig.forward.z == 0);
	for (float pitch : {89.9f, 75.f, -65.f}) {
		const auto c = camera::cockpitRig({1,2,6}, 134, pitch);
		CHECK(c.pitchDeg == doctest::Approx(-pitch));
		checkSight(c, camera::add(c.eye, camera::mul(c.forward, 8)));
	}
}

TEST_CASE("pilot blockers: upright cylinders (trunks, canopies) are entered exactly") {
	const Vec3 a{0, 0, 0};
	const camera::Blocker canopy{{0.0f, 20.0f, 15.0f}, 6.0f, 5.0f};
	CHECK(camera::entryDistance(a, {0.0f, 1.0f, 0.0f}, canopy) == doctest::Approx(-1.0f));             // the line stays under the canopy
	CHECK(camera::entryDistance(a, {0.0f, 0.6f, 0.8f}, canopy) == doctest::Approx(23.3333f).epsilon(1.0e-3f));   // slab at 18.75 m, column at 23.33 m
	CHECK(camera::entryDistance(a, {0.0f, 0.0f, 1.0f}, canopy) == doctest::Approx(-1.0f));             // straight up beside the trunk: the column is never met
	CHECK(camera::entryDistance({0.0f, 20.0f, 17.0f}, {1.0f, 0.0f, 0.0f}, canopy) == doctest::Approx(-1.0f));   // starts inside
	CHECK(camera::entryDistance({0.0f, 20.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, canopy) == doctest::Approx(15.0f));    // under the crown, rising into it
	const camera::Blocker trunk{{0.0f, 20.0f, 0.0f}, 1.0f, 12.0f};
	CHECK(camera::entryDistance(a, {0.0f, 1.0f, 0.0f}, trunk) == doctest::Approx(19.0f));
}

TEST_CASE("pilot foliage fade: a crown on the eye-to-mech line is hit, one beside it or behind the eye is not") {
	const camera::Crown crown{{0.0f, 10.0f, 0.0f}, 4.0f, 6.0f, 14.0f};   // a tree 10 m north of the origin, crown 6..14 m high
	CHECK(camera::segmentTouchesCrown({0.0f, 30.0f, 10.0f}, {0.0f, 0.0f, 6.0f}, crown, 0.5f));      // eye behind the tree, mech in front of it: line goes through the crown
	CHECK(camera::segmentTouchesCrown({0.0f, 10.0f, 9.0f}, {0.0f, 10.0f, 9.0f}, crown, 0.5f));      // the eye itself inside the crown
	CHECK(camera::segmentTouchesCrown({20.0f, 10.0f, 9.0f}, {2.0f, 10.0f, 9.0f}, crown, 0.5f));     // mech standing inside the crown, eye outside
	CHECK_FALSE(camera::segmentTouchesCrown({0.0f, 30.0f, 10.0f}, {0.0f, 20.0f, 6.0f}, crown, 0.5f));  // the line ends before the tree
	CHECK_FALSE(camera::segmentTouchesCrown({20.0f, 30.0f, 10.0f}, {20.0f, 0.0f, 6.0f}, crown, 0.5f)); // passes 20 m to the side
	CHECK_FALSE(camera::segmentTouchesCrown({0.0f, 30.0f, 3.0f}, {0.0f, 0.0f, 3.0f}, crown, 0.5f));   // runs under the crown, through the trunk height only
}

TEST_CASE("pilot size scaling: a stock medium keeps the rig, an assault is framed like one, a light is not pulled in") {
	CHECK(camera::sizeScale(camera::kRefRadiusM) == doctest::Approx(1.0f));
	CHECK(camera::sizeScale(5.0f) == doctest::Approx(1.0f));        // a light keeps the stock rig
	CHECK(camera::sizeScale(0.0f) == doctest::Approx(1.0f));        // no model radius: stock
	CHECK(camera::sizeScale(100.0f) == doctest::Approx(camera::kSizeMax));
	const float size = camera::sizeScale(16.0f);                    // an MW5 assault
	CHECK(size > 1.5f);
	const camera::Rig medium = camera::chaseRig({0, 0, 0}, 0.0f, 0.0f, 0.0f, 0.0f);
	const camera::Rig big = camera::chaseRig({0, 0, 0}, 0.0f, 0.0f, 0.0f, 0.0f, size);
	// same frame slot: eye and framing height scale together, so the pitch and the mech's place on screen do not change, only its size
	CHECK(big.pitchDeg == doctest::Approx(medium.pitchDeg).epsilon(kEps));
	CHECK(big.eye.y == doctest::Approx(medium.eye.y * size).epsilon(kEps));
	CHECK(big.slot.z == doctest::Approx(medium.slot.z * size).epsilon(kEps));
	CHECK(camera::len(camera::sub(big.focus, big.eye)) == doctest::Approx(camera::kFocusAheadM).epsilon(kEps));
	CHECK(big.pitchDeg < 60.0f);                                    // pulled back, never top-down
}

TEST_CASE("pilot arm closes immediately and opens gradually per tick") {
	CHECK(camera::easeArm(40, 10) == 10);
	CHECK(camera::easeArm(-1, 25) == 25);
	float b = 10.0f;
	for (int i = 0; i < 4; ++i) { const float n = camera::easeArm(b, 40.0f); CHECK(n > b); CHECK(n <= 40.0f); b = n; }
	CHECK(b < 25.0f);                                               // still opening: no snap back out
}

TEST_CASE("pilot surface trace stops at narrow crests, water and the final partial step") {
	using namespace camera;
	const auto ridge = [](Vec3 p) { return 5.f - std::abs(p.x + p.y); };
	CHECK(surfaceHit({-4,0,4.9f}, {1,0,0}, 9, 25.6f, 0, ridge).value() == doctest::Approx(3.9f).epsilon(.001));
	CHECK(surfaceHit({9,-5,4.9f}, {-1,0,0}, 9, 25.6f, 0, ridge).value() == doctest::Approx(3.9f).epsilon(.001));
	CHECK_FALSE(surfaceHit({9,-5,5.1f}, {-1,0,0}, 9, 25.6f, 0, ridge));
	CHECK(surfaceHit({0,0,10}, {0,0,-1}, 4.5f, 25.6f, 6, ridge).value() == doctest::Approx(4).epsilon(.001));
	CHECK_FALSE(surfaceHit({0,0,10}, {0,0,1}, 4.5f, 25.6f, 6, ridge));
	CHECK(surfaceHit({0,0,5}, {0,0,1}, 4.5f, 25.6f, 6, ridge).value() == 0);
	const auto trace = [&](Vec3 eye, Vec3 dir, float t) { return surfaceHit(eye, dir, t, 25.6f, 0, ridge); };
	CHECK_FALSE(surfaceBlocks({-4,0,8}, {4,0,4}, trace));
	CHECK(surfaceBlocks({-4,0,4}, {4,0,4}, trace));
	CHECK_FALSE(surfaceBlocks({-4,0,4}, {-1,0,4}, trace));
	CHECK_FALSE(surfaceBlocks({0,0,5}, {0,0,25}, trace));
}

TEST_CASE("pilot wheel cannot carry the sight outside a close target at level pitch") {
	using namespace camera;
	CHECK(wheelZoom(1, accumulateWheel(0, 100)) == doctest::Approx(1.1f));
	CHECK(accumulateWheel(1, -300) == -2);
	CHECK(accumulateWheel(14, 300) == 15);
	CHECK(accumulateWheel(-14, -300) == -15);
	for (float side : {-7.f, 7.f}) for (float zoom : {kZoomMin, kZoomMax}) {
		const auto r = placeChase(chaseRig({}, 0, kNeutralPitchDeg, 0, side, 2.2f, zoom),
			2.2f, -1, {}, [](Vec3) { return 0.f; }).rig;
		CHECK(moverHit(r.eye, r.forward, {-side, -5, r.slot.z}, 3.f).has_value());
		CHECK_FALSE(sightHit(r, {-side, 4, r.slot.z}, 7, 7).has_value());
		const auto point = add(r.eye, mul(r.forward, sightHit(r, {-side,-4,r.slot.z}, 7, 7).value()));
		CHECK(point.y == doctest::Approx(-4));
		CHECK(len(add(r.eye, mul(r.forward, skyDistance(r, {}, 150)))) == doctest::Approx(150));
	}
	const auto up = cockpitRig({0,0,10}, 90, 89.9f);
	CHECK(skyDistance(up, {}, 150) == doctest::Approx(140));
}

TEST_CASE("pilot fade covers a lance mate, a low vehicle and the near sight but leaves front enemies visible") {
	const Vec3 eye{7,30,10}, slot{0,0,8}, dir{0,-1,0};
	CHECK(camera::obscuresPilot(eye, slot, dir, {{4,15,0}, 5, 12}, true));
	CHECK(camera::obscuresPilot({0,20,2}, {0,0,6}, dir, {{0,15,0}, 3, 4}, true));
	CHECK(camera::obscuresPilot(eye, slot, dir, {{7,30,0}, 6, 12}, true));
	CHECK(camera::obscuresPilot(eye, slot, dir, {{7,8,0}, 3, 12}, true));
	CHECK_FALSE(camera::obscuresPilot(eye, slot, dir, {{20,15,0}, 4, 12}, true));
	CHECK_FALSE(camera::obscuresPilot(eye, slot, dir, {{7,40,0}, 4, 12}, true));
	CHECK_FALSE(camera::obscuresPilot(eye, slot, dir, {{7,-1,0}, 8, 12}, false));
	CHECK_FALSE(camera::obscuresPilot(eye, slot, dir, {{7,-50,0}, 8, 12}, true));
	CHECK(camera::obscuresPilot(eye, eye, dir, {{7,17,0}, 5, 14}, true));
}

TEST_CASE("pilot can point down at a low mover 11 m away even on the outside shoulder at full zoom") {
	for (float size : {1.f, 2.2f})
	for (float zoom : {0.6f, 1.8f})
	for (float shoulder : {-7.f, 7.f}) {
		const auto r = camera::chaseRig({}, 0, -45, 0, shoulder, size, zoom);
		const auto v = camera::placeChase(r, size, -1, {}, [](Vec3) { return 0.f; }).rig;
		const auto t = camera::moverHit(v.eye, v.forward, {0,-11,2.5f}, 7);
		REQUIRE(t.has_value());
		checkSight(v, camera::add(v.eye, camera::mul(v.forward, *t)));
		CHECK(v.pitchDeg == r.pitchDeg);
	}
}

TEST_CASE("pilot visual floor stays clear and centres the published hit while later ticks turn") {
	for (float pitch : {-89.9f, -26.f, 0.f, 50.f, 65.f}) {
		auto tick = camera::cockpitRig({43, 91, 12}, -83, -pitch);
		const auto hit = camera::add(tick.eye, camera::mul(tick.forward, 26.f));
		const auto draw = camera::displayRig(tick, hit, pitch > 50 ? 65.f : 50.f, [](Vec3) { return 13.f; });
		CHECK(tick.eye.z == 12);
		CHECK(draw.eye.z >= 13);
		CHECK(draw.pitchDeg <= pitch + 2.25f);
		tick = camera::cockpitRig({44, 96, 11}, 12, 0);
		CHECK(camera::dot(tick.forward, draw.forward) < 0.1f);
		checkSight(draw, hit);
	}
}

TEST_CASE("pilot jump uses the chassis standing height and never adds a root rise twice") {
	for (float standing : {6.5f, 14.f}) {
		camera::JumpHeight h;
		CHECK(h.sample(standing, false, 6.5f) == 0);
		CHECK(h.sample(1, false, 6.5f, true) == 0);
		CHECK(h.sample(standing, true, 6.5f) == 0);
		for (float root : {0.f, 12.f, 25.f}) {
			const float lift = h.sample(standing + 25.f - root, true, 6.5f);
			const auto r = camera::chaseRig({0,0,root}, 45, 0, lift, 7);
			CHECK(r.slot.z == doctest::Approx(camera::kAnchorHeightM + 25.f));
		}
		CHECK(h.sample(standing - 1.f, true, 6.5f) == 0);
		CHECK(h.sample(0, true, 6.5f) == 0);
	}
}

TEST_CASE("a jumping contact leaves the ground and a prone contact leaves the standing sight line") {
	using namespace camera;
	const auto level = cockpitRig({0,0,7}, 0, 0);
	CHECK_FALSE(sightHit(level, {0,-30,2.5f}, 7, 2.5f).has_value());
	CHECK(sightHit(cockpitRig({0,0,2},0,0), {0,-30,2.5f}, 7, 2.5f).has_value());
	FlightCentre jump{{0,-30,0}};
	jump.include({0,-30,37});
	const auto c = jump.centre(false, 6);
	CHECK_FALSE(sightHit(level, c, 7, 7).has_value());
	CHECK(sightHit(cockpitRig({0,0,7},0,45), c, 7, 7).has_value());
}

TEST_CASE("ground-path helicopter carries its hull above the map anchor") {
	std::vector<Vec3> nodes{{0,0,91}, {0,0,111}, {2,0,112}};
	CHECK(camera::raisedHull(nodes, 91, 14));
	CHECK(camera::wreckDrop(20, -1) == 0);
	CHECK(camera::wreckDrop(20, 1) == doctest::Approx(4.905f));
	CHECK(camera::wreckDrop(20, 3) == 20);
	nodes[1].z = 92;
	CHECK_FALSE(camera::raisedHull(nodes, 91, 14));
	nodes[1].z = 91;
	CHECK_FALSE(camera::raisedHull(nodes, 91, 14));
}

TEST_CASE("pilot brackets stay at the target depth even inside one radius") {
	using namespace camera;
	for (float elevation : {-65.f, 0.f, 89.9f}) {
		const auto view = cockpitRig({}, 127, elevation);
		const Vec3 up = screenUp(view.pitchDeg, view.yawDeg);
		CHECK(len(up) == doctest::Approx(1));
		for (float end : {-6.f, 6.f})
			CHECK(dot(add(view.forward, mul(up, end)), view.forward) == doctest::Approx(1));
	}
}

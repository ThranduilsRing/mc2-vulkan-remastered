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

TEST_CASE("pilot rig under the engine's floor lift: the view turns in pitch by the angle the mech dropped, so the mech keeps its place") {
	for (float lift : {0.0f, 1.2f, 11.0f})
		for (float aim : {30.0f, 0.0f, -40.0f}) {
			const camera::Rig r = camera::chaseRig({100.0f, -50.0f, 7.0f}, 123.0f, aim, 0.0f, 7.0f);
			for (float d : {camera::len(camera::sub(r.eye, r.slot)), 8.0f}) {
				const camera::Rig e = camera::liftedRig(r, d, lift);
				const Vec3 toSlot = camera::sub(r.slot, e.eye), was = camera::sub(r.slot, camera::withArm(r, d).eye);
				const float horiz = std::sqrt(toSlot.x * toSlot.x + toSlot.y * toSlot.y);
				const float under = camera::deg(std::atan2(e.eye.z - r.slot.z, horiz)), before = camera::deg(std::atan2(e.eye.z - lift - r.slot.z, horiz));
				CHECK(e.eye.z == doctest::Approx(r.slot.z - was.z + lift).epsilon(kEps));                              // the eye sits where the engine put it
				CHECK(e.pitchDeg == doctest::Approx(r.pitchDeg + under - before).epsilon(1.0e-2f));                     // the slot's angle under the horizon is what the view turns by
				CHECK(std::fabs(e.forward.x * r.forward.y - e.forward.y * r.forward.x) < 1.0e-4f);                      // only the pitch turns: the heading is the rig's
				CHECK(camera::len(camera::sub(e.focus, e.eye)) == doctest::Approx(camera::kFocusAheadM).epsilon(kEps));
			}
		}
	const camera::Rig r = camera::chaseRig({0.0f, 0.0f, 0.0f}, 0.0f, 0.0f, 0.0f, 0.0f);
	const camera::Rig e = camera::liftedRig(r, camera::len(camera::sub(r.eye, r.slot)), 0.0f);
	CHECK(e.forward.z == doctest::Approx(r.forward.z).epsilon(kEps));   // no lift: the rig's own view
	CHECK(e.eye.z == doctest::Approx(r.eye.z).epsilon(kEps));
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

TEST_CASE("pilot arm easing: closes fast, opens slowly, never overshoots the target") {
	float a = 40.0f;
	for (int i = 0; i < 4; ++i) { const float n = camera::easeArm(a, 10.0f); CHECK(n < a); CHECK(n >= 10.0f); a = n; }
	CHECK(a < 14.0f);                                               // nearly there after four frames
	float b = 10.0f;
	for (int i = 0; i < 4; ++i) { const float n = camera::easeArm(b, 40.0f); CHECK(n > b); CHECK(n <= 40.0f); b = n; }
	CHECK(b < 20.0f);                                               // still opening: no snap back out
}

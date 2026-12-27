#include "pilot_targeting.h"
#include "pilot_hud_layout.h"
#include "field_markers.h"
#include "pilot_journal.h"
#include "pilot_weapon_groups.h"
#include <string>
#include "doctest.h"

using namespace mc2::pilot;

TEST_CASE("pilot volley distinguishes manual sight range from a key or missile lock") {
	Volley v;
	CHECK_FALSE(v.warning(true));
	v.check(false, false);
	CHECK(std::string(v.warning(true)) == "LOCK OFF SIGHT");
	CHECK(std::string(v.warning(false)) == "SIGHT OUT OF RANGE");
	v.check(true, false);
	v.check(false, true);
	CHECK_FALSE(v.warning(true));
	Volley guided;
	guided.check(false, true);
	CHECK(std::string(guided.warning(true)) == "LOCK OUT OF RANGE");
	guided.masked = true;
	CHECK(std::string(guided.warning(true)) == "MUZZLE BLOCKED");
	guided.check(true, false);
	CHECK_FALSE(guided.warning(true));
}

TEST_CASE("field guidance follows only a live detected target and falls back to the selected slot") {
	mc2::FieldGuide guide;
	guide.setPoint(33, 0, 0, 1, true, "Invalid");
	CHECK(guide.points.empty());
	guide.setPoint(1, 10, 20, 3, false, "Later");
	guide.setPoint(2, 30, 40, 1, true, "Pass");
	guide.focus(2, 705);
	mc2::render_view::HudSnapshot hud;
	auto& goal = hud.objectives.emplace_back();
	goal.visible = true;
	goal.position = {10, 20, 0};
	goal.points = 42;
	mc2::render_view::HudMover unit;
	unit.name = "Scout";
	unit.active = unit.detected = true;
	mc2::trackFieldTarget(hud, guide, unit, 705, true);
	mc2::trackFieldTarget(hud, guide, unit, 706, false);
	unit.detected = false;
	mc2::trackFieldTarget(hud, guide, unit, 705, false);
	mc2::addFieldPoints(hud, guide);
	REQUIRE(hud.fieldMarkers.size() == 1);
	REQUIRE(hud.fieldFocus());
	CHECK(hud.fieldFocus()->description == "Pass");
	CHECK(hud.fieldFocus()->markerText == ">1");
	CHECK_FALSE(goal.visible);
	CHECK(goal.points == 42);
	hud.clear();
	unit.detected = true;
	unit.position = {60, 12, 0};
	mc2::trackFieldTarget(hud, guide, unit, 705, false);
	mc2::addFieldPoints(hud, guide);
	REQUIRE(hud.fieldFocus());
	CHECK(hud.fieldFocus()->description == "Scout");
	CHECK(hud.fieldFocus()->position.x == 60);
	hud.clear();
	unit.active = false;
	mc2::trackFieldTarget(hud, guide, unit, 705, false);
	guide.setPoint(1, 10, 20, 3, true, "Later");
	guide.focus(1, 0);
	mc2::addFieldPoints(hud, guide);
	REQUIRE(hud.fieldFocus());
	CHECK(hud.fieldFocus()->markerText == ">3");
	CHECK(hud.objectives.empty());
}

TEST_CASE("pilot targeting nearest next previous clear") {
	TargetCand c[3] = {{7, 300.0f}, {3, 100.0f}, {9, 200.0f}};   // order by range: 3, 9, 7
	CHECK(pickTarget(kOpTargetNearest, c, 0, 0) == 3);
	CHECK(pickTarget(kOpTargetNext, c, 0, 0) == 3);        // no lock: next = the nearest
	CHECK(pickTarget(kOpTargetNext, c, 3, 0) == 9);
	CHECK(pickTarget(kOpTargetNext, c, 7, 0) == 3);        // wraps
	CHECK(pickTarget(kOpTargetPrev, c, 3, 0) == 7);        // wraps back
	CHECK(pickTarget(kOpTargetPrev, c, 9, 0) == 3);
	CHECK(pickTarget(kOpTargetClear, c, 9, 0) == 0);
	CHECK(pickTarget(0, c, 9, 0) == 9);                    // no op: the lock holds
	CHECK(pickTarget(0, c, 42, 0) == 0);                   // a lock that is no longer a candidate drops
}

TEST_CASE("pilot targeting under the reticle and ties") {
	TargetCand c[3] = {{7, 100.0f}, {3, 100.0f}, {9, 200.0f}};
	CHECK(pickTarget(kOpTargetNearest, c, 0, 0) == 3);     // equal range: lower id first
	CHECK(pickTarget(kOpTargetReticle, c, 3, 9) == 9);
	CHECK(pickTarget(kOpTargetReticle, c, 3, 0) == 3);     // nothing under the reticle keeps the lock
	CHECK(pickTarget(kOpTargetReticle, c, 3, 55) == 3);    // not a candidate (friendly, dead)
	CHECK(pickTarget(kOpTargetNearest, {}, 5, 0) == 0);     // no enemies
}

TEST_CASE("pilot target ops survive the journal row") {
	TickInput t; t.wops = kOpTargetNext | opToggleMember(1);
	const auto d = decodeTick(encodeTick(t));
	REQUIRE(d.has_value());
	CHECK((d->wops & kTargetOpsMask) == kOpTargetNext);
	CHECK(d->wops == t.wops);
}

TEST_CASE("pilot lance orders from journaled ops") {
	CHECK(lanceOrderOf(0) == LanceOrder::None);
	CHECK(lanceOrderOf(kOpLanceFollow) == LanceOrder::Follow);
	CHECK(lanceOrderOf(kOpLanceMove) == LanceOrder::Move);
	CHECK(lanceOrderOf(kOpLanceAttack) == LanceOrder::Attack);
	CHECK(lanceOrderOf(kOpLanceFree) == LanceOrder::Free);
	CHECK(lanceOrderOf(kOpLanceFollow | kOpLanceHold) == LanceOrder::Hold);   // the later key wins
	CHECK(lanceOrderOf(opToggleMember(1) | kOpTargetNext | kOpShoulderSwap) == LanceOrder::None);   // other ops never read as an order
	CHECK((kLanceOpsMask & (kTargetOpsMask | kOpShoulderSwap)) == 0);
	TickInput t; t.wops = kOpLanceMove | opToggleMember(2);
	const auto d = decodeTick(encodeTick(t));
	REQUIRE(d.has_value());
	CHECK(lanceOrderOf(d->wops) == LanceOrder::Move);
	CHECK(followDue(60, 15.0f));
	CHECK_FALSE(followDue(59, 40.0f));    // too soon
	CHECK_FALSE(followDue(300, 14.0f));   // the pilot has not moved
}

TEST_CASE("pilot doll level from armour and structure") {
	CHECK(dollLevel(100, 100, 50, 50) == DollLevel::Full);
	CHECK(dollLevel(60, 100, 50, 50) == DollLevel::Scratched);
	CHECK(dollLevel(10, 100, 50, 50) == DollLevel::Damaged);
	CHECK(dollLevel(0, 100, 50, 50) == DollLevel::Critical);
	CHECK(dollLevel(0, 100, 0, 50) == DollLevel::Destroyed);
	CHECK(dollLevel(0, 0, 30, 50) == DollLevel::Scratched);
}

TEST_CASE("pilot relative bearing and compass strip") {
	CHECK(relBearingDeg(0, 10, 0, 1) == doctest::Approx(0.0f));
	CHECK(std::fabs(relBearingDeg(10, 0, 0, 1)) == doctest::Approx(90.0f));
	CHECK(relBearingDeg(10, 0, 0, 1) == -relBearingDeg(-10, 0, 0, 1));
	float f = 0.0f;
	CHECK(compassX(0.0f, 90.0f, f)); CHECK(f == doctest::Approx(0.5f));
	CHECK(compassX(90.0f, 90.0f, f)); CHECK(f == doctest::Approx(1.0f));
	CHECK_FALSE(compassX(91.0f, 90.0f, f));
}

TEST_CASE("pilot HUD layout scales with the window height") {
	const HudLayout a = makeHudLayout(1920, 1080), b = makeHudLayout(3840, 2160);
	CHECK(b.u == doctest::Approx(2.0f * a.u));
	CHECK(b.targetInfo.w == doctest::Approx(2.0f * a.targetInfo.w));
	CHECK(a.targetInfo.x + a.targetInfo.w <= 1920.0f);
	CHECK(a.ownDoll.y + a.ownDoll.h <= 1080.0f);
	CHECK(a.radar.x + a.radar.w * 0.5f == doctest::Approx(960.0f));
}

TEST_CASE("pilot aim assist: Off never falls back to the lock, Lock assist does only when the ray strikes nothing") {
	CHECK_FALSE(aimFallsBackToLock(kAimAssistOff, false, true));
	CHECK_FALSE(aimFallsBackToLock(kAimAssistOff, true, true));
	CHECK(aimFallsBackToLock(kAimAssistLock, false, true));
	CHECK_FALSE(aimFallsBackToLock(kAimAssistLock, true, true));    // the ray struck a unit: that shot is already aimed
	CHECK_FALSE(aimFallsBackToLock(kAimAssistLock, false, false));  // nothing locked
	CHECK_FALSE(aimFallsBackToLock(7, false, true));                // unknown (future) values act as Off
	CHECK(clampAimAssist(-1) == kAimAssistOff);
	CHECK(std::string(aimAssistTag(0)) != std::string(aimAssistTag(1)));
}

TEST_CASE("pilot journal carries the aim assist mode, and an assist-only row is not idle") {
	TickInput t;
	CHECK(isIdle(t));
	t.assist = 2;   // Lock assist
	CHECK_FALSE(isIdle(t));
	const auto d = decodeTick(encodeTick(t));
	REQUIRE(d.has_value());
	CHECK(d->assist == 2);
	CHECK(encodeTick(*d) == encodeTick(t));
	TickInput old;   // a row recorded before the option: bits 6-7 clear, no assist change
	CHECK(decodeTick(encodeTick(old))->assist == 0);
}

TEST_CASE("pilot mech chooser: F8 takes the selected own mech, never an ally") {
	MechCand c[4] = {{1, false, false}, {2, true, false}, {3, true, true}, {4, true, false}};   // 1 = allied AI on the home team
	CHECK(pickInitialMech(c) == 3);                       // the selected own mech wins
	c[2].selected = false;
	CHECK(pickInitialMech(c) == 2);                       // else the first own one: the ally at index 0 is skipped
	c[1].disabled = true; c[2].alive = false;
	CHECK(pickInitialMech(c) == 4);
	c[3].alive = false;
	CHECK(!pickInitialMech(c).has_value());                      // "No mech to pilot"
	c[0].selected = true;                                    // a selected ally does not qualify
	CHECK(!pickInitialMech(c).has_value());
}

TEST_CASE("pilot only seat: a link-up mech at index 0 is skipped, the kept mech is found again, a down mech keeps the seat") {
	MechCand c[3] = {{9, true}, {2, true}, {3, true}};   // 9 = own mission part that starts destroyed (not on the force bar)
	c[0].onGui = false;
	CHECK(pickOnlySeat(c, std::nullopt) == 2);           // the dropped force: first own mech on the force bar
	c[0].onGui = true;                                   // it linked up: now first in order, still not the seat the player drove
	CHECK(pickOnlySeat(c, 2) == 2);
	c[1].alive = false;
	CHECK(pickOnlySeat(c, 2) == 2);                      // a lost mech never passes the seat on
	CHECK(pickOnlySeat(c, 77) == 9);                     // a kept id that is gone falls back to the force
}

TEST_CASE("pilot mech chooser: Tab and Shift+Tab walk the own mechs") {
	MechCand c[5] = {{1, true}, {2, false}, {3, true}, {4, true, false, false}, {5, true}};   // 2 = ally, 4 = dead
	CHECK(pickSwitchMech(c, 1, 1) == 3);
	CHECK(pickSwitchMech(c, 3, 1) == 5);                  // the dead mech is skipped
	CHECK(pickSwitchMech(c, 5, 1) == 1);                  // wraps
	CHECK(pickSwitchMech(c, 1, -1) == 5);
	CHECK(pickSwitchMech(c, 5, -1) == 3);
	c[0].alive = false; c[4].disabled = true;                // cur (3) is the only one left
	CHECK(!pickSwitchMech(c, 3, 1).has_value());
	CHECK(pickSwitchMech(c, 99, 1) == 3);                 // not piloting an eligible mech: first
}

TEST_CASE("pilot aim ray hits the nearest sphere, so a building in front of an enemy blocks it") {
	const float eye[3] = {0, 0, 0}, dir[3] = {0, 1, 0};
	const float hangar[3] = {0, 50, 0}, mech[3] = {0, 120, 0}, side[3] = {40, 50, 0}, behind[3] = {0, -30, 0};
	const float th = raySphereHit(eye, dir, hangar, 20.0f), tm = raySphereHit(eye, dir, mech, 10.0f);
	CHECK(th == doctest::Approx(30.0f));
	CHECK(tm == doctest::Approx(110.0f));
	CHECK(th < tm);                                          // the hangar is struck first
	CHECK(raySphereHit(eye, dir, side, 20.0f) < 0.0f);       // beside the ray: a miss
	CHECK(raySphereHit(eye, dir, behind, 20.0f) < 0.0f);     // behind the eye
}

TEST_CASE("pilot aim: a non-friendly structure is the target, a friendly one only blocks, the nearest of structure vs terrain wins") {
	const float eye[3] = {0, 0, 0}, dir[3] = {0, 1, 0}, hangar[3] = {0, 50, 0};
	const float th = raySphereHit(eye, dir, hangar, 20.0f);          // 30
	const float terrainNear = 20.0f, terrainFar = 200.0f;
	CHECK(structureStrike(th, terrainFar, false) == StructureStrike::Target);   // enemy hangar in front of far ground: targeted
	CHECK(structureStrike(th, terrainFar, true) == StructureStrike::Block);     // own hangar: blocks, never targeted
	CHECK(structureStrike(th, terrainNear, false) == StructureStrike::None);    // ground (a hill) in front of the hangar wins
	CHECK(structureStrike(-1.0f, terrainFar, false) == StructureStrike::None);  // a miss
	CHECK(structureStrike(th, th, false) == StructureStrike::None);             // exact tie keeps the earlier hit
}

TEST_CASE("missile lock: dwell on the reticle target, hold in the wide cone, survive a grace period, drop when destroyed") {
	MissileLock s; LockSample on; on.reticleId = 7; on.targetExists = true; on.heldValid = true;
	for (int i = 0; i < kLockDwellTicks - 1; ++i) { s = lockStep(s, on); CHECK_FALSE(s.locked); }
	s = lockStep(s, on);
	CHECK(s.locked); CHECK(s.id == 7u);
	on.reticleId = 0; on.heldAngleDeg = kLockHoldDeg - 0.1f;               // reticle wandered: still inside the hold cone, which is wider than the acquire cone
	CHECK(lockStep(s, on).locked);
	CHECK(kLockHoldDeg > kLockAcquireDeg);
	on.heldAngleDeg = kLockHoldDeg + 1.0f;                                  // outside the cone: kept through the grace period, then dropped
	for (int i = 0; i < kLockGraceTicks; ++i) { s = lockStep(s, on); CHECK(s.locked); }
	CHECK_FALSE(lockStep(s, on).locked);
	s = MissileLock{}; s.locked = true; s.id = 7u;           // back on target inside the grace period: the lock holds and the grace starts over
	on.heldAngleDeg = 30.0f;
	for (int i = 0; i < kLockGraceTicks - 2; ++i) s = lockStep(s, on);
	on.heldAngleDeg = 0.0f; s = lockStep(s, on);
	CHECK(s.locked); CHECK(s.grace == 0);
	s = MissileLock{}; s.locked = true; s.id = 7u; on.heldValid = false;   // undetected / out of range: the same grace, then dropped
	for (int i = 0; i < kLockGraceTicks; ++i) s = lockStep(s, on);
	CHECK_FALSE(lockStep(s, on).locked);
	s = MissileLock{}; s.locked = true; s.id = 7u; on.heldValid = true; on.targetExists = false;
	CHECK(lockStep(s, on).id == 0u);                         // destroyed: dropped at once
}

TEST_CASE("missile lock: leaving the target fades the dwell, a new target restarts it") {
	MissileLock s; LockSample a; a.reticleId = 3;
	for (int i = 0; i < 10; ++i) s = lockStep(s, a);
	a.reticleId = 0; s = lockStep(s, a);
	CHECK(s.dwell == 10 - kLockDwellDecay);                 // a slip costs its ticks of progress, not the whole dwell
	a.reticleId = 3;
	for (int i = 0; i < kLockDwellTicks - 9; ++i) s = lockStep(s, a);
	CHECK(s.locked);
	s = MissileLock{}; a.reticleId = 4; s = lockStep(s, a);
	CHECK(s.id == 4u); CHECK(s.dwell == 1);
}

TEST_CASE("pilot structure pick: the cylinder hits at the hull edge where the 7 m sphere missed") {
	// A hangar-like building: base at the origin, 7 m extent sphere, 18 m hull radius, 12 m high. The eye is 100 m south at 5 m height.
	const float eye[3] = {0.0f, -100.0f, 5.0f};
	const float base[3] = {0.0f, 0.0f, 0.0f};
	const float sphereC[3] = {0.0f, 0.0f, 3.5f};
	// Aim at the hull's east edge (x = 15), level.
	float dir[3] = {15.0f, 100.0f, 0.0f};
	const float n = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1]);
	dir[0] /= n; dir[1] /= n;
	CHECK(raySphereHit(eye, dir, sphereC, 7.0f) < 0.0f);                 // the old pick volume misses the edge
	const float t = rayCylinderHit(eye, dir, base, 18.0f, 12.0f);
	CHECK(t > 0.0f);
	CHECK(t < n);                                                        // it strikes the near side, before the building's centre line
	// Past the hull radius it still misses; over the top it misses; from inside or behind it misses.
	float out[3] = {23.0f / 100.0f, 1.0f, 0.0f};
	const float on = std::sqrt(out[0] * out[0] + out[1] * out[1]); out[0] /= on; out[1] /= on;
	CHECK(rayCylinderHit(eye, out, base, 18.0f, 12.0f) < 0.0f);
	const float eyeHi[3] = {0.0f, -100.0f, 30.0f};
	const float lvl[3] = {0.0f, 1.0f, 0.0f};
	CHECK(rayCylinderHit(eyeHi, lvl, base, 18.0f, 12.0f) < 0.0f);
	const float away[3] = {0.0f, -1.0f, 0.0f};
	CHECK(rayCylinderHit(eye, away, base, 18.0f, 12.0f) < 0.0f);
	const float inside[3] = {0.0f, 0.0f, 5.0f};
	CHECK(rayCylinderHit(inside, lvl, base, 18.0f, 12.0f) < 0.0f);
	// A steeply descending ray strikes the top cap.
	const float eyeUp[3] = {0.0f, -10.0f, 40.0f};
	float down[3] = {0.0f, 10.0f, -28.0f}; const float dn = std::sqrt(down[1] * down[1] + down[2] * down[2]); down[1] /= dn; down[2] /= dn;
	CHECK(rayCylinderHit(eyeUp, down, base, 18.0f, 12.0f) > 0.0f);
}

TEST_CASE("pilot structure lock: the volume angle is 0 inside and under the acquire cone at the edge; a grazing rim holds the dwell") {
	const float eye[3] = {0.0f, -100.0f, 5.0f};
	const float centre[3] = {0.0f, 0.0f, 6.0f};
	const float lvl[3] = {0.0f, 1.0f, 0.0f};
	CHECK(angleToVolumeDeg(eye, lvl, centre, 18.0f) == doctest::Approx(0.0f));
	// Reticle 20 m off the centre line (2 m past the 18 m hull edge): about 1.1 deg from the volume, inside the 6 deg cone.
	float dir[3] = {20.0f, 100.0f, 1.0f}; const float n = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
	dir[0] /= n; dir[1] /= n; dir[2] /= n;
	CHECK(angleToVolumeDeg(eye, dir, centre, 18.0f) < kLockAcquireDeg);
	CHECK(angleToVolumeDeg(eye, dir, centre, 18.0f) > 0.0f);
	// Acquisition on the edge completes in kLockDwellTicks; a flicker on and off the rim never resets, it only decays.
	MissileLock s; LockSample a; a.reticleId = 116641; a.targetExists = true;
	for (int i = 0; i < kLockDwellTicks - 1; ++i) s = lockStep(s, a);
	CHECK_FALSE(s.locked);
	s = lockStep(s, a);
	CHECK(s.locked);
	// Far outside the cone (60 m off) the angle exceeds it.
	float wide[3] = {80.0f, 100.0f, 0.0f}; const float wn = std::sqrt(wide[0] * wide[0] + wide[1] * wide[1]); wide[0] /= wn; wide[1] /= wn;
	CHECK(angleToVolumeDeg(eye, wide, centre, 18.0f) > kLockAcquireDeg);
}

TEST_CASE("pilot structure lock: an eye inside the volume is 0 degrees from it in every direction (Astra HIGH 12-19 #142)") {
	const float eye[3] = {1.0f, 0.0f, 0.0f};
	const float centre[3] = {0.0f, 0.0f, 0.0f};
	const float away[3] = {1.0f, 0.0f, 0.0f}, toward[3] = {-1.0f, 0.0f, 0.0f}, up[3] = {0.0f, 0.0f, 1.0f};
	CHECK(angleToVolumeDeg(eye, away, centre, 2.0f) == doctest::Approx(0.0f));
	CHECK(angleToVolumeDeg(eye, toward, centre, 2.0f) == doctest::Approx(0.0f));
	CHECK(angleToVolumeDeg(eye, up, centre, 2.0f) == doctest::Approx(0.0f));
	const float onSurface[3] = {2.0f, 0.0f, 0.0f};
	CHECK(angleToVolumeDeg(onSurface, away, centre, 2.0f) == doctest::Approx(0.0f));
	const float outside[3] = {4.0f, 0.0f, 0.0f};
	CHECK(angleToVolumeDeg(outside, away, centre, 2.0f) == doctest::Approx(150.0f));   // 180 off the centre, the 30 degree half-angle nearer
}

TEST_CASE("distToVolume measures to the cylinder surface: a tall narrow building beyond reach is not accepted") {
	const float base[3] = {0.0f, 100.0f, 0.0f}, centre[3] = {0.0f, 100.0f, 50.0f};
	const float own[3] = {0.0f, 0.0f, 0.0f};
	// 100 m tall, 10 m radius, base 100 m away: the near surface is 90 m away, not 100 - 50 = 50 m.
	CHECK(distToVolume(own, true, base, centre, 10.0f, 100.0f) == doctest::Approx(90.0f));
	const float above[3] = {0.0f, 100.0f, 130.0f};
	CHECK(distToVolume(above, true, base, centre, 10.0f, 100.0f) == doctest::Approx(30.0f));
	const float inside[3] = {2.0f, 100.0f, 40.0f};
	CHECK(distToVolume(inside, true, base, centre, 10.0f, 100.0f) == doctest::Approx(0.0f));
	CHECK(distToVolume(own, false, base, centre, 10.0f, 0.0f) == doctest::Approx(std::sqrt(100.0f * 100.0f + 50.0f * 50.0f) - 10.0f));
}

TEST_CASE("pilot missile aim: the HUD lock wins over the reticle lock; no lock, no shot") {
	CHECK(missileAimSource(true, true, true) == MissileAim::TargetLock);     // lock + manual aim on rocks (reticle lock may sit on a rock)
	CHECK(missileAimSource(true, true, false) == MissileAim::TargetLock);
	CHECK(missileAimSource(true, false, false) == MissileAim::None);         // lock just past range: no shot at the rocks
	CHECK(missileAimSource(true, false, true) == MissileAim::ReticleLock);
	CHECK(missileAimSource(false, false, true) == MissileAim::ReticleLock);
	CHECK(missileAimSource(false, false, false) == MissileAim::None);        // no lock at all
}

TEST_CASE("pilot missile redirected to the HUD lock keeps no reticle hit section") {
	CHECK(missileSectionApplies(true, true));     // reticle target is the one fired at
	CHECK_FALSE(missileSectionApplies(true, false));   // HUD lock A, reticle on B: no forced hit on A
	CHECK(missileSectionApplies(false, false));   // direct-fire weapons unchanged
}

TEST_CASE("pilot dead and disabled units drop off lock and map; a close lock respects manual aim") {
	CHECK(liveContact(false, false));
	CHECK_FALSE(liveContact(true, false));
	CHECK_FALSE(liveContact(false, true));
	TargetCand live[1] = {{7, 57.0f}};
	CHECK(pickTarget(0, live, 7, 0) == 7);
	CHECK(pickTarget(0, std::span<TargetCand>{}, 7, 0) == 0);                // the wreck left the candidate set: lock clears
	const bool closeLock = pickTarget(0, live, 7, 0) == 7;
	CHECK_FALSE(aimFallsBackToLock(kAimAssistOff, false, closeLock));
	CHECK(aimFallsBackToLock(kAimAssistLock, false, closeLock));
	CHECK_FALSE(aimFallsBackToLock(kAimAssistLock, false, closeLock, true)); // blocked by friendly structure
}

// MISSILE-1221 item 2: a mover removed by script (objectRemove -> freeMover -> release()) is no lock and has no pilot to notify.
#include <fstream>
#include <sstream>
TEST_CASE("pilot targeting/removed mover drops the missile lock and is no live contact") {
	CHECK_FALSE(liveContact(false, false, /*exists*/ false));
	CHECK(liveContact(false, false, true));
	MissileLock s; s.locked = true; s.id = 7;
	LockSample in; in.targetExists = liveContact(false, false, false);   // what the pilot-mode sampler now reports for a freed mover
	in.heldValid = false;
	CHECK_FALSE(lockStep(s, in).locked);
}
TEST_CASE("pilot targeting/firing at a removed target makes no pilot call") {
	struct FakePilot { int attacked = 0, alarms = 0; void updateAttackerStatus(int, int) { ++attacked; } void triggerAlarm(int, int) { ++alarms; } };
	FakePilot* removed = nullptr;   // getPilot() of a freed mover
	CHECK_FALSE(withTargetPilot(removed, [&](auto& p) { p.updateAttackerStatus(1, 2); p.triggerAlarm(3, 4); }));
	FakePilot live;
	CHECK(withTargetPilot(&live, [&](auto& p) { p.updateAttackerStatus(1, 2); p.triggerAlarm(3, 4); }));
	CHECK(live.attacked == 1);
	CHECK(live.alarms == 1);
}
TEST_CASE("pilot targeting/every fire path and the pilot-mode lock go through the guards") {
	const auto read = [](const char* rel) { std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + rel, std::ios::binary); std::ostringstream t; t << in.rdbuf(); return t.str(); };
	for (const char* file : {"code/mech_weapons.cpp", "code/gvehicl_weapons.cpp", "code/turret.cpp"}) {
		const std::string text = read(file);
		REQUIRE_FALSE(text.empty());
		for (size_t at = text.find("targetPilot->"); at != std::string::npos; at = text.find("targetPilot->", at + 1)) {
			const size_t lineStart = text.rfind(static_cast<char>(10), at);
			const size_t prevStart = text.rfind(static_cast<char>(10), lineStart - 1);
			CHECK(text.substr(prevStart, lineStart - prevStart).find("if (targetPilot)") != std::string::npos);   // only behind its own null test
		}
		CHECK(text.find("withTargetPilot(targetPilot") != std::string::npos);
	}
	CHECK(read("code/pilot_drive.cpp").find("static_cast<MoverPtr>(o)->isDisabled(), o->getExists())") != std::string::npos);
}

TEST_CASE("pilot promotion page draws on the same canvas transform as clicks and the other pages") {
	const auto read = [](const char* rel) { std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + rel, std::ios::binary); std::ostringstream t; t << in.rdbuf(); return t.str(); };
	const std::string text = read("code/pilotreviewarea.cpp");
	REQUIRE_FALSE(text.empty());
	const size_t render = text.find("void PilotPromotionArea::render()");
	const size_t end = text.find("\nvoid PilotPromotionArea::update()", render);
	REQUIRE(render != std::string::npos);
	REQUIRE(end != std::string::npos);
	const std::string body = text.substr(render, end - render);
	CHECK(body.find("aObject::getCanvasTransform") != std::string::npos);
	CHECK(body.find("std::min( cw / 800.0f") == std::string::npos);
}

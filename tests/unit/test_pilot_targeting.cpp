#include "pilot_targeting.h"
#include "pilot_hud_layout.h"
#include "pilot_journal.h"
#include "pilot_weapon_groups.h"
#include <string>
#include "doctest.h"

using namespace mc2::pilot;

TEST_CASE("pilot targeting nearest next previous clear") {
	TargetCand c[3] = {{7, 300.0f}, {3, 100.0f}, {9, 200.0f}};   // order by range: 3, 9, 7
	CHECK(pickTarget(kOpTargetNearest, c, 3, 0, 0) == 3);
	CHECK(pickTarget(kOpTargetNext, c, 3, 0, 0) == 3);        // no lock: next = the nearest
	CHECK(pickTarget(kOpTargetNext, c, 3, 3, 0) == 9);
	CHECK(pickTarget(kOpTargetNext, c, 3, 7, 0) == 3);        // wraps
	CHECK(pickTarget(kOpTargetPrev, c, 3, 3, 0) == 7);        // wraps back
	CHECK(pickTarget(kOpTargetPrev, c, 3, 9, 0) == 3);
	CHECK(pickTarget(kOpTargetClear, c, 3, 9, 0) == 0);
	CHECK(pickTarget(0, c, 3, 9, 0) == 9);                    // no op: the lock holds
	CHECK(pickTarget(0, c, 3, 42, 0) == 0);                   // a lock that is no longer a candidate drops
}

TEST_CASE("pilot targeting under the reticle and ties") {
	TargetCand c[3] = {{7, 100.0f}, {3, 100.0f}, {9, 200.0f}};
	CHECK(pickTarget(kOpTargetNearest, c, 3, 0, 0) == 3);     // equal range: lower id first
	CHECK(pickTarget(kOpTargetReticle, c, 3, 3, 9) == 9);
	CHECK(pickTarget(kOpTargetReticle, c, 3, 3, 0) == 3);     // nothing under the reticle keeps the lock
	CHECK(pickTarget(kOpTargetReticle, c, 3, 3, 55) == 3);    // not a candidate (friendly, dead)
	CHECK(pickTarget(kOpTargetNearest, c, 0, 5, 0) == 0);     // no enemies
}

TEST_CASE("pilot target ops survive the journal row") {
	TickInput t; t.wops = kOpTargetNext | opToggleMember(1);
	const auto d = decodeTick(encodeTick(t));
	REQUIRE(d.has_value());
	CHECK((d->wops & kTargetOpsMask) == kOpTargetNext);
	CHECK(d->wops == t.wops);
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

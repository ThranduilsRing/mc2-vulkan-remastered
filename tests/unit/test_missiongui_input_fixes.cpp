// Astra HIGH 12-19 mission GUI input fixes (#104-#111): the pure helpers behind each call site (code/missiongui_input_fix.h).
#include <span>
#include "doctest.h"
#include "../../code/missiongui_input_fix.h"
#include "../../code/waypoint_latch.h"

using namespace mc2::guiinput;

TEST_CASE("#104 rotate speed multiplier scales the continuous keyboard rate") {
    CHECK(scaledRotateRate(45.0f, 4.0f) == doctest::Approx(180.0f));
    CHECK(scaledRotateRate(45.0f, 1.0f) == doctest::Approx(45.0f));
}

TEST_CASE("#106 drag starts when either axis moved") {
    CHECK(dragMoved(10.f, 20.f, 30.f, 20.f));   // X only
    CHECK(dragMoved(10.f, 20.f, 10.f, 50.f));   // Y only
    CHECK(dragMoved(10.f, 20.f, 11.f, 21.f));
    CHECK_FALSE(dragMoved(10.f, 20.f, 10.f, 20.f));
}

TEST_CASE("#107 vertical move direction picks rotation 8 or 24") {
    CHECK(moveArrowRotation(0.0f, -5.0f) == 8);    // goal above on screen
    CHECK(moveArrowRotation(0.0f, 5.0f) == 24);    // goal below
    CHECK(moveArrowRotation(5.0f, 0.0f) == 16);    // horizontal right (existing behaviour)
    CHECK(moveArrowRotation(-5.0f, 0.0f) == 0);    // horizontal left
}

TEST_CASE("#108 move marker art is rebuilt when walk/run changes") {
    CHECK(markerNeedsRebuild(false, false, true));
    CHECK_FALSE(markerNeedsRebuild(true, true, true));
    CHECK(markerNeedsRebuild(true, false, true));   // built walk, now run
    CHECK(markerNeedsRebuild(true, true, false));   // built run, now walk
}

namespace {
struct FakePilot { bool exec = false; bool getExecutingTacOrderQueue() const { return exec; } };
}
TEST_CASE("#109 null pilot is tolerated before the queue is read") {
    FakePilot p;
    CHECK(pilotQueueIdle<FakePilot>(&p));
    p.exec = true;
    CHECK_FALSE(pilotQueueIdle<FakePilot>(&p));
    CHECK_FALSE(pilotQueueIdle<FakePilot>(nullptr));
}

TEST_CASE("#110 command verb fixture state clears on reset") {
    VerbsState s;
    s.pinned.push_back(7);
    s.walk.active = true;
    s.walk.partId = 42;
    s.reset();
    CHECK(s.pinned.empty());
    CHECK_FALSE(s.walk.active);
    CHECK(s.walk.partId == -1);
}

TEST_CASE("#105 a waypoint release survives frames until it is consumed") {
    mc2::input::WaypointLatch l;
    l.update(true, false, true);  l.update(false, false, true);   // tap on
    l.update(true, false, true);  l.update(false, false, true);   // tap off: released
    CHECK(l.released());
    l.update(false, false, true);  // GUI suspended: the consumer did not run, next frame arrives
    l.update(false, false, true);
    CHECK(l.pendingRelease());
    l.consumeRelease();
    CHECK_FALSE(l.pendingRelease());
}

TEST_CASE("#111 damaged health bar detects armor below max") {
    const float cur[3] = {10.f, 20.f, 5.f};
    const unsigned char mx[3] = {10, 20, 10};
    CHECK(belowFullArmor(cur, mx));
    const float full[2] = {10.f, 20.f};
    CHECK_FALSE(belowFullArmor(full, mx));
    CHECK_FALSE(belowFullArmor(std::span<const float>(cur, 0), mx));
}

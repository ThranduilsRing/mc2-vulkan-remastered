// ACCESS-04 slice 1: the waypoint tap-latch (code/waypoint_latch.h). Offline, header-only; the mission interface feeds it
// once per frame and reads it through MissionInterfaceManager::waypointDown()/waypointReleased().
#include "doctest.h"
#include "../../code/waypoint_latch.h"

using mc2::input::WaypointLatch;

namespace {
// One frame: key state, other input this frame, option.
void frame(WaypointLatch& l, bool down, bool other = false, bool toggle = true) { l.update(down, other, toggle); }
}

TEST_CASE("waypoint latch: option off never latches or releases (the stock key test decides)") {
    WaypointLatch l;
    for (int i = 0; i < 3; ++i) {
        frame(l, true, false, false);
        CHECK(l.held(true));
        CHECK_FALSE(l.latched());
        CHECK_FALSE(l.released());
        frame(l, false, false, false);
        CHECK_FALSE(l.held(false));
        CHECK_FALSE(l.latched());
        CHECK_FALSE(l.released());
        CHECK_FALSE(l.toggleMode());
    }
}

TEST_CASE("waypoint latch: a clean tap turns waypoint mode on, the next clean tap turns it off and sends once") {
    WaypointLatch l;
    frame(l, true);
    frame(l, false);
    CHECK(l.latched());
    CHECK_FALSE(l.released());   // the first tap sends nothing
    frame(l, false);
    CHECK(l.held(false));        // stays on without the key
    frame(l, true);
    frame(l, false);
    CHECK_FALSE(l.latched());
    CHECK(l.released());         // the second tap sends the waypoints
    frame(l, false);
    CHECK_FALSE(l.released());   // once
}

TEST_CASE("waypoint latch: holding the key while clicking still works the stock way") {
    WaypointLatch l;
    frame(l, true);
    frame(l, true, true);        // a click while held: not a tap
    frame(l, true);
    frame(l, false);
    CHECK_FALSE(l.latched());
    CHECK(l.released());         // release sends, as stock
}

TEST_CASE("waypoint latch: hold-and-click while latched keeps waypoint mode on") {
    WaypointLatch l;
    frame(l, true);
    frame(l, false);
    REQUIRE(l.latched());
    frame(l, true);
    frame(l, true, true);
    frame(l, false);
    CHECK(l.latched());
    CHECK_FALSE(l.released());
}

TEST_CASE("waypoint latch: turning the option off while latched ends waypoint mode and sends once") {
    WaypointLatch l;
    frame(l, true);
    frame(l, false);
    REQUIRE(l.latched());
    frame(l, false, false, false);
    CHECK_FALSE(l.latched());
    CHECK(l.released());
    frame(l, false, false, false);
    CHECK_FALSE(l.released());
}

TEST_CASE("waypoint latch: modifiers never spoil a tap, command keys and clicks do") {
    using mc2::input::isModifierKey;
    for (int k : {0x10, 0x11, 0x12, 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5}) CHECK(isModifierKey(k));
    for (int k : {1, 2, 3, 0x20, 0x31, 0x41, 0x70}) CHECK_FALSE(isModifierKey(k));   // mouse buttons, space, 1, A, F1
}

TEST_CASE("waypoint latch: reset clears a latched mode without a release (mission-scoped state)") {
    WaypointLatch l;
    frame(l, true);
    frame(l, false);
    REQUIRE(l.latched());
    l.reset();
    CHECK_FALSE(l.latched());
    CHECK_FALSE(l.released());
    CHECK_FALSE(l.toggleMode());
    frame(l, false);
    CHECK_FALSE(l.released());   // no stale release after the reset
}

TEST_CASE("waypoint latch: a release that lands while updates were suspended completes once") {
    WaypointLatch l;
    frame(l, true);
    frame(l, true, true);        // held and clicked: spoiled
    // updates suspended here: the key was released meanwhile
    frame(l, false);
    CHECK(l.released());         // exactly one completion
    frame(l, false);
    CHECK_FALSE(l.released());
}

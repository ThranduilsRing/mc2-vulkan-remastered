#include "doctest.h"
#include "window_mode.h"
#include "Platform/WindowCounters.hpp"

// Trigger paths: window_mode.h, gameos_graphics_capi.cpp, gos_render.cpp.
TEST_CASE("window_mode: briefing canvas and focus cycle retain fullscreen") {
    bool fullscreen = graphics::requested_fullscreen(false, true, false);
    REQUIRE(fullscreen);
    for (int transition = 0; transition < 4; ++transition) {
        // prefs/briefing/results use false,false when already fullscreen.
        fullscreen = graphics::requested_fullscreen(fullscreen, false, false);
        CHECK(fullscreen);
    }
    fullscreen = graphics::requested_fullscreen(fullscreen, false, true);
    CHECK_FALSE(fullscreen);
    CHECK_FALSE(graphics::requested_fullscreen(fullscreen, false, false));
    CHECK(graphics::requested_fullscreen(fullscreen, true, false));
}

TEST_CASE("window_mode: only an unattended run defers full screen") {
    using graphics::should_defer_fullscreen;
    for (bool fg : {false, true}) {
        // A player launch applies full screen at once, focused or not.
        CHECK_FALSE(should_defer_fullscreen(true, fg, false));
        CHECK_FALSE(should_defer_fullscreen(false, fg, false));
        // No request: nothing to defer.
        CHECK_FALSE(should_defer_fullscreen(false, fg, true));
    }
    CHECK(should_defer_fullscreen(true, false, true));
    CHECK_FALSE(should_defer_fullscreen(true, true, true));
}

TEST_CASE("window_mode: a fullscreen request never re-asks for the current state") {
    using graphics::needs_fullscreen_change;
    CHECK_FALSE(needs_fullscreen_change(true, true));
    CHECK_FALSE(needs_fullscreen_change(false, false));
    CHECK(needs_fullscreen_change(false, true));
    CHECK(needs_fullscreen_change(true, false));
}

TEST_CASE("window_mode: request counters increment per kind") {
    using mc2::platform::WindowRequest;
    mc2::platform::WindowRequestCounts c;
    mc2::platform::CountRequest(c, WindowRequest::Fullscreen);
    mc2::platform::CountRequest(c, WindowRequest::Grab);
    mc2::platform::CountRequest(c, WindowRequest::Grab);
    mc2::platform::CountRequest(c, WindowRequest::Position);
    CHECK(c.fullscreen == 1u);
    CHECK(c.size == 0u);
    CHECK(c.position == 1u);
    CHECK(c.grab == 2u);
}

TEST_CASE("window_mode: grab is re-requested only when it changes; a release always goes through (PLATFORMS-06 slice 2)") {
    using mc2::platform::NeedsGrabRequest;
    CHECK(NeedsGrabRequest(false, true));         // not grabbed yet: grab
    CHECK_FALSE(NeedsGrabRequest(true, true));    // focus/move re-request of a held grab: skipped
    CHECK(NeedsGrabRequest(true, false));         // release
    CHECK(NeedsGrabRequest(false, false));        // release while SDL reports free: still issued (undoes a stale clip)
    using mc2::platform::WindowRequest;
    mc2::platform::WindowRequestCounts c;
    mc2::platform::CountRequest(c, WindowRequest::GrabSkipped);
    mc2::platform::CountRequest(c, WindowRequest::FocusGained);
    mc2::platform::CountRequest(c, WindowRequest::FocusLost);
    mc2::platform::CountRequest(c, WindowRequest::FocusLost);
    CHECK(c.grab == 0u);
    CHECK(c.grabSkipped == 1u);
    CHECK(c.focusGained == 1u);
    CHECK(c.focusLost == 2u);
}

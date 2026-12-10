// tests/unit/test_mission_warmup.cpp
// The mission-start warm-up state machine (mission_warmup.h): which frames count, when it ends, and that a reload starts clean. No GPU, no engine.
#include "doctest.h"
#include "../../GameOS/gameos/mission_warmup.h"

namespace w = mc2::warmup;

namespace {
void armFresh() { w::reset(); w::arm(nullptr, 0); }
// Feeds steady frames until the warm-up ends; returns how many warm frames it took (the load frame is fed first, as the loop does).
int runSteady(double frameMs, double secondsPerFrame) {
    REQUIRE_FALSE(w::frameDone(500.0, 0.0));   // the load frame: never counted, whatever it cost
    double elapsed = 0.0;
    for (int n = 1; n < 1000; ++n) {
        elapsed += secondsPerFrame;
        if (w::frameDone(frameMs, elapsed)) return w::g_frames;
    }
    return -1;
}
}  // namespace

TEST_CASE("mission_warmup/load_frame_is_not_a_warm_frame") {
    armFresh();
    CHECK(w::warming());
    CHECK_FALSE(w::frameDone(900.0, 0.9));   // a 900 ms load frame would otherwise look like the cap
    CHECK(w::g_frames == 0);
    CHECK(w::warming());
}

TEST_CASE("mission_warmup/steady_frames_end_at_the_floor") {
    armFresh();
    CHECK(runSteady(8.0, 0.008) == w::kMinFrames);   // all three frame-in-flight slots drawn plus two steady ones
}

TEST_CASE("mission_warmup/slow_frames_end_at_the_frame_cap") {
    armFresh();
    int frames = 0;
    REQUIRE_FALSE(w::frameDone(500.0, 0.0));
    // Alternating 5 and 40 ms never settles (each frame is >2x the best), so only the cap ends it.
    for (int n = 1; n <= 100 && !frames; ++n)
        if (w::frameDone(n % 2 ? 40.0 : 5.0, 0.001 * n)) frames = w::g_frames;
    CHECK(frames == w::kMaxFrames);
}

TEST_CASE("mission_warmup/wall_cap_ends_it_early") {
    armFresh();
    REQUIRE_FALSE(w::frameDone(500.0, 0.0));
    CHECK_FALSE(w::frameDone(40.0, 0.5));
    CHECK(w::frameDone(40.0, w::kMaxSeconds));   // frame 2 of a slow machine: out at 1.5 s
    CHECK(w::g_frames == 2);
}

TEST_CASE("mission_warmup/hidden_window_frames_are_not_counted") {
    armFresh();
    REQUIRE_FALSE(w::frameDone(500.0, 0.0));
    // Minimized: a throttled 10 ms frame, nothing reaches the GPU. Five of them must not satisfy the floor.
    for (int n = 1; n <= 20; ++n) CHECK_FALSE(w::frameDone(10.0, 0.01 * n, /*drew*/ false));
    CHECK(w::g_frames == 0);
    CHECK(w::frameDone(10.0, w::kMaxSeconds, false));   // the wall cap still ends it: a window kept minimized does not hold the mission
    CHECK(w::g_frames == 0);
}

TEST_CASE("mission_warmup/restored_window_resumes_counting") {
    armFresh();
    REQUIRE_FALSE(w::frameDone(500.0, 0.0));
    for (int n = 1; n <= 3; ++n) CHECK_FALSE(w::frameDone(10.0, 0.01 * n, false));
    for (int n = 1; n < w::kMinFrames; ++n) CHECK_FALSE(w::frameDone(8.0, 0.1 + 0.008 * n));
    CHECK(w::frameDone(8.0, 0.2));
    CHECK(w::g_frames == w::kMinFrames);
}

TEST_CASE("mission_warmup/finish_keeps_the_world_drawn_and_drops_the_overlay") {
    armFresh();
    static void (*const kOverlay)() = [] {};
    w::arm(kOverlay, 0);
    CHECK(w::g_overlay == kOverlay);
    CHECK(w::drawsWorld());
    w::finish();
    CHECK_FALSE(w::warming());
    CHECK(w::drawsWorld());   // turn is still below 2 here: the reveal must not show an unrendered frame
    CHECK(w::g_overlay == nullptr);
}

TEST_CASE("mission_warmup/reset_between_missions_leaves_nothing") {
    armFresh();
    w::finish();
    w::reset();   // Mission::destroy
    CHECK_FALSE(w::drawsWorld());
    CHECK_FALSE(w::warming());
    CHECK(w::g_overlay == nullptr);
    w::arm(nullptr, 0);   // the second map arms from scratch: its load frame is skipped again and its counters restart
    CHECK(w::warming());
    CHECK(w::g_frames == 0);
    CHECK_FALSE(w::frameDone(800.0, 0.8));
    CHECK(w::g_frames == 0);
}

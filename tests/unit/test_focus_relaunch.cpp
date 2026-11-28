// Trigger paths: focus_regain_meter.h, relaunch_handshake.h (alt-tab regain meter, relaunch cover handoff).
#include "doctest.h"
#include "../../GameOS/gameos/focus_regain_meter.h"
#include "../../GameOS/gameos/relaunch_handshake.h"

using mc2::focus::RegainMeter;

TEST_CASE("focus regain: reports once, after the first present and the settle window") {
    RegainMeter m;
    m.lost(1000);
    m.gained(3000);
    CHECK(m.awayMs == 2000);
    CHECK_FALSE(m.frame(3016, 16, 0));        // first frame back; nothing presented yet
    CHECK(m.regainMs == 16);
    CHECK_FALSE(m.frame(3400, 380, 3390));    // first present 390 ms after the gain
    CHECK(m.firstPresentMs == 390);
    CHECK_FALSE(m.frame(8000, 20, 7990));     // inside the settle window
    CHECK(m.frame(8100, 900, 8090));          // past it: the line is ready, the late slow frame is outside the window
    CHECK(m.worstFrameMs == 380);
    CHECK(m.frames == 3);
    CHECK_FALSE(m.frame(8200, 16, 8190));     // once per gain
}

TEST_CASE("focus regain: a present from before the gain never counts; no present reports at the give-up bound") {
    RegainMeter m;
    m.gained(10000);
    CHECK_FALSE(m.frame(10016, 16, 9990));
    CHECK(m.firstPresentMs == -1);
    CHECK_FALSE(m.frame(20000, 16, 9990));
    CHECK(m.frame(10000 + RegainMeter::kGiveUpMs + 1, 16, 9990));
    CHECK(m.firstPresentMs == -1);
}

TEST_CASE("relaunch cover: parent and child agree on the event name, and the wait result names why the cover came down") {
    CHECK(mc2::relaunch::presentedEventName(4242) == "Local\\mc2-relaunch-presented-4242");
    using mc2::relaunch::CoverEnd;
    CHECK(mc2::relaunch::coverEnd(0, 0) == CoverEnd::Presented);
    CHECK(mc2::relaunch::coverEnd(1, 0) == CoverEnd::ChildExited);
    CHECK(mc2::relaunch::coverEnd(0x102, 0) == CoverEnd::TimedOut);   // WAIT_TIMEOUT
    CHECK(mc2::relaunch::coverEnd(0xFFFFFFFFu, 0) == CoverEnd::TimedOut);   // WAIT_FAILED
}

TEST_CASE("relaunch cover: uncovered time is zero only when the cover spans window close to child first frame") {
    CHECK(mc2::relaunch::uncoveredMs(100, 400, 2000, 2010) == 0);
    CHECK(mc2::relaunch::uncoveredMs(450, 400, 2000, 2010) == 50);    // cover went up after the game window closed
    CHECK(mc2::relaunch::uncoveredMs(100, 400, 2000, 1990) == 10);    // cover came down before the child's frame
}

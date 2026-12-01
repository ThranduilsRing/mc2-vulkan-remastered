// Trigger paths: hung_watch.h, focus_regain_meter.h (HUNG v1 rows, [FOCUS v1] alt-tab regain line).
#include "doctest.h"
#include "../../GameOS/gameos/hung_watch.h"
#include "../../GameOS/gameos/focus_regain_meter.h"

using mc2::hung::Edge;
using mc2::hung::Watch;

TEST_CASE("HUNG v1: one begin and one end per Windows hung span, with duration and page faults") {
    Watch w;
    CHECK(w.step(1000, false, 100) == Edge::None);
    CHECK(w.step(1500, true, 140) == Edge::Begin);
    CHECK(w.pfDelta == 40);                       // faults in the tick that saw the hang
    CHECK(w.step(2000, true, 900) == Edge::None);
    CHECK(w.step(2500, true, 950) == Edge::None);
    CHECK(w.step(3000, false, 1000) == Edge::End);
    CHECK(w.hungMs == 1500);
    CHECK(w.pfDelta == 860);                      // faults while hung
    CHECK(w.step(3500, false, 1000) == Edge::None);
}

TEST_CASE("HUNG v1: watchdog lateness, and the late row only past 2 s") {
    Watch w;
    w.step(1000, false, 0);
    CHECK(w.lateMs == 0);
    w.step(1500, false, 0);
    CHECK(w.lateMs == 0);
    w.step(3500, false, 0);                       // woke 2000 ms late: not over the row bound
    CHECK(w.lateMs == 1500);
    CHECK_FALSE(w.lateRow());
    CHECK(w.step(50000, true, 0) == Edge::Begin); // a 47 s freeze, seen hung on wake
    CHECK(w.lateMs == 46000);
    CHECK(w.lateRow());
}

TEST_CASE("SLOW_FRAME: time per phase within a frame, a revisited phase adds up, clear keeps the running phase") {
    static const char draw[] = "draw", swap[] = "swap";
    mc2::hung::PhaseClock c;
    c.enter(draw, 0);
    c.enter(swap, 300);
    c.enter(draw, 350);
    c.charge(600);
    REQUIRE(c.count == 2);
    CHECK(c.ms[0] == 550);
    CHECK(c.ms[1] == 50);
    c.clear();
    c.charge(700);
    CHECK(c.count == 1);
    CHECK(c.ms[0] == 100);
}

TEST_CASE("FOCUS v1: reports once, after the first present and the settle window") {
    mc2::focus::RegainMeter m;
    m.lost(1000);
    m.gained(3000);
    CHECK(m.awayMs == 2000);
    CHECK_FALSE(m.frame(3016, 16, 0));
    CHECK(m.regainMs == 16);
    CHECK_FALSE(m.frame(3400, 380, 3390));
    CHECK(m.firstPresentMs == 390);
    CHECK(m.frame(8100, 900, 8090));              // past the settle window: ready, the late frame is outside it
    CHECK(m.worstFrameMs == 380);
    CHECK_FALSE(m.frame(8200, 16, 8190));
}

TEST_CASE("hang dump: a pumped wait on a never-finishing worker trips the predicate, load checkpoints hold it off") {
    mc2::hung::HangClock stuck{0, 0};
    CHECK_FALSE(stuck.step(0, 7, 0));
    bool dumped = false;
    // The wait pumps the window every tick, but only a load checkpoint feeds lastLoadMs: it stays at the start.
    for (std::uint64_t now = 500; now <= 13000 && !dumped; now += 500) dumped = stuck.step(now, 7, 0);
    CHECK(dumped);
    CHECK_FALSE(stuck.step(13500, 7, 0));   // one dump per stall
    mc2::hung::HangClock loading{0, 0};
    loading.step(0, 7, 0);
    for (std::uint64_t now = 500; now <= 30000; now += 500) CHECK_FALSE(loading.step(now, 7, now - 1000));
}

TEST_CASE("hang dump: an open quick-load scope holds the dump off for at most 60 s") {
    mc2::hung::LoadHold hold;
    mc2::hung::HangClock clock{0, 0};
    clock.step(0, 7, 0);
    bool dumped = false;
    std::uint64_t at = 0;
    for (std::uint64_t now = 500; now <= 70000 && !dumped; now += 500) {
        dumped = clock.step(now, 7, hold.stamp(now, 1, now));   // even continuous load checkpoints cannot renew the outer budget
        at = now;
    }
    CHECK(dumped);
    CHECK(at >= 500 + mc2::hung::LoadHold::kCapMs);
    CHECK(hold.stamp(80000, 0, 1234) == 1234);   // closed: the last checkpoint
    CHECK(hold.stamp(80500, 2, 1234) == 80500);   // a new scope gets a fresh cap
    // one scope closes and the next opens between two samples: the new one still gets its own cap
    CHECK(hold.stamp(80500 + mc2::hung::LoadHold::kCapMs + 500, 3, 1234) == 80500 + mc2::hung::LoadHold::kCapMs + 500);
}

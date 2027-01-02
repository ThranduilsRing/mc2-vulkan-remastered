// Trigger paths: hung_watch.h, focus_regain_meter.h (HUNG v1 rows, [FOCUS v1] alt-tab regain line).
#include "doctest.h"
#include "../../GameOS/gameos/hung_watch.h"
#include "../../GameOS/gameos/focus_regain_meter.h"
#include "../../GameOS/gameos/present_thread_wait.h"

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

TEST_CASE("hang dump: load progress renews the hold but a stuck load still dumps") {
    mc2::hung::LoadHold hold;
    mc2::hung::HangClock clock{0, 0};
    clock.step(0, 7, 0);
    bool dumped = false;
    std::uint64_t at = 0;
    for (std::uint64_t now = 500; now <= 70000 && !dumped; now += 500) {
        dumped = clock.step(now, 7, hold.stamp(now, 1, now));
        at = now;
    }
    CHECK_FALSE(dumped);
    CHECK(at == 70000);
    dumped = false;
    auto later = hold;   // the hold itself is read again below
    for (std::uint64_t now = 70500; now <= 135000 && !dumped; now += 500) dumped = clock.step(now, 7, later.stamp(now, 1, 70000));
    CHECK(dumped);   // ticked on, as the watch does: a jump between two ticks would start the clocks anew
    CHECK(hold.stamp(80000, 0, 79000) == 79000);   // closed: the last checkpoint
    CHECK(hold.stamp(80000, 0, 1234) == 70000);   // or the last sample that found the load held
    CHECK(hold.stamp(80500, 2, 1234) == 80500);   // a new scope gets a fresh cap
    // one scope closes and the next opens between two samples: the new one still gets its own cap
    CHECK(hold.stamp(80500 + mc2::hung::LoadHold::kCapMs + 500, 3, 1234) == 80500 + mc2::hung::LoadHold::kCapMs + 500);
}

// merge-1223-121700, saveload-mc2_01: one frame held an 8.1 s quick load and a 5.2 s save after it; the game ran on.
TEST_CASE("hang dump: the time of a load does not count against the step after it, a real hang there still dumps") {
    for (const bool checkpoint : {true, false}) {   // a load that ends with a checkpoint, and one that has none
        mc2::hung::LoadHold hold;
        mc2::hung::HangClock clock{0, 0};
        clock.step(31000, 1200, 0);
        std::uint64_t now = 31500;
        for (; now <= 39000; now += 500) CHECK_FALSE(clock.step(now, 1200, hold.stamp(now, 1, checkpoint ? now : 0)));
        const std::uint64_t pump = checkpoint ? 39000 : 0;
        for (; now <= 44500; now += 500) CHECK_FALSE(clock.step(now, 1200, hold.stamp(now, 0, pump)));
        std::uint64_t at = 0;
        for (; now <= 60000 && !at; now += 500) if (clock.step(now, 1200, hold.stamp(now, 0, pump))) at = now;
        CHECK(at == 51500);   // more than 12 s after the load
    }
}

// After a mission the program needed 12 to 16 s to end (the wait was in the exit, after main had returned) and the 12 s rule wrote a hang
// report for a normal quit. Once the loop is over the ordinary watchdog is silent and the exit timer fires at 60 s, not before.
TEST_CASE("hang dump: the ordinary watchdog is silent once the loop ended, the exit timer fires at 60 s") {
    CHECK(mc2::hung::ExitTimer::ordinaryVerdict(false, true));
    CHECK_FALSE(mc2::hung::ExitTimer::ordinaryVerdict(true, true));
    CHECK_FALSE(mc2::hung::ExitTimer::ordinaryVerdict(false, false));
    CHECK_FALSE(mc2::hung::ExitTimer::due(mc2::hung::LoadHold::kCapMs - 1));
    CHECK(mc2::hung::ExitTimer::due(mc2::hung::LoadHold::kCapMs));
}

// Sleep and wake, a debugger stop, a long build inside a frame: the game runs on, no dump. A real stall is still reported.
TEST_CASE("hang dump: a gap between ticks, a debugger and a build inside a frame are no hang, a stuck frame still dumps") {
    using mc2::hung::HangClock;
    using mc2::hung::LoadHold;
    HangClock slept{0, 0};
    slept.step(0, 7, 0);
    slept.step(500, 7, 0);
    CHECK_FALSE(slept.step(500 + 30 * 60 * 1000, 7, 0));   // woke after 30 min, the frame has not moved yet
    CHECK_FALSE(slept.step(500 + 30 * 60 * 1000 + 500, 7, 0));
    bool dumped = false;
    for (std::uint64_t now = 500 + 30 * 60 * 1000 + 1000; now <= 500 + 30 * 60 * 1000 + 13000 && !dumped; now += 500) dumped = slept.step(now, 7, 0);
    CHECK(dumped);   // a hang after the wake is counted from the wake

    HangClock dbg{0, 0};
    dbg.step(0, 7, 0);
    for (std::uint64_t now = 500; now <= 120000; now += 500) CHECK_FALSE(dbg.step(now, 7, 0, true));
    CHECK_FALSE(dbg.step(120500, 7, 0, false));   // detached: the clock starts anew
    dumped = false;
    std::uint64_t at = 0;
    for (std::uint64_t now = 121000; now <= 140000 && !dumped; now += 500) if ((dumped = dbg.step(now, 7, 0))) at = now;
    CHECK(at == 132500);

    for (const std::uint64_t buildMs : {30000u, 90000u}) {   // a pipeline build or a save holds a load scope open
        LoadHold hold;
        HangClock clock{0, 0};
        clock.step(0, 7, 0);
        bool fired = false;
        for (std::uint64_t now = 500; now <= buildMs; now += 500) fired |= clock.step(now, 7, hold.stamp(now, 1, 0));
        CHECK(fired == (buildMs > LoadHold::kCapMs));
    }

    HangClock stuck{0, 0};
    stuck.step(0, 7, 0);
    bool fired = false;
    std::uint64_t firedAt = 0;
    for (std::uint64_t now = 500; now <= 13000 && !fired; now += 500) if ((fired = stuck.step(now, 7, 0))) firedAt = now;
    CHECK(firedAt == 12500);   // ordinary frame, 12 s as today

    mc2::hung::ExitTimer exit{0, 0};
    for (std::uint64_t now = 500; now < LoadHold::kCapMs; now += 500) CHECK_FALSE(exit.due(now, false));
    CHECK(exit.due(LoadHold::kCapMs, false));
    mc2::hung::ExitTimer woke{0, 0};
    for (std::uint64_t now = 500; now <= 30000; now += 500) woke.due(now, false);
    CHECK_FALSE(woke.due(95000, false));   // the clock jumped: 60 s start anew
    for (std::uint64_t now = 95500; now < 95000 + LoadHold::kCapMs; now += 500) CHECK_FALSE(woke.due(now, false));
    CHECK(woke.due(95000 + LoadHold::kCapMs, false));
}

TEST_CASE("hang dump: frame progress seen during a pause rearms the next hang") {
    for (const bool byDebugger : {false, true}) {
        mc2::hung::HangClock c{0, 0};
        c.step(0, 7, 0);
        bool first = false;
        std::uint64_t now = 500;
        for (; now <= 13000 && !first; now += 500) first = c.step(now, 7, 0);
        REQUIRE(first);
        const std::uint64_t seen = byDebugger ? now : now + 60000;   // the new frame is first seen in a paused sample
        CHECK_FALSE(c.step(seen, 8, 0, byDebugger));
        bool second = false;
        for (now = seen + 500; now <= seen + 13000 && !second; now += 500) second = c.step(now, 8, 0);
        CHECK(second);
    }
}

TEST_CASE("hang dump: an open load gets a fresh allowance after a pause") {
    mc2::hung::LoadHold hold;
    mc2::hung::HangClock c{0, 0};
    c.step(0, 7, 0);
    std::uint64_t now = 500;
    for (; now <= 50000; now += 500) CHECK_FALSE(c.step(now, 7, hold.stamp(now, 1, 0)));   // 50 s into an inline build
    now += 30 * 60 * 1000;   // suspended inside it
    if (c.pausedAt(now, false)) hold.restart(now);
    CHECK_FALSE(c.step(now, 7, hold.stamp(now, 1, 0)));
    for (now += 500; now <= 50000 + 30 * 60 * 1000 + 55000; now += 500) CHECK_FALSE(c.step(now, 7, hold.stamp(now, 1, 0)));
}

TEST_CASE("hang dump: shutdown restarts its deadline after suspend and debugger detach") {
    using mc2::hung::ExitTimer;
    ExitTimer held{0, 0};
    for (std::uint64_t now = 1000; now <= 3 * ExitTimer::kMs; now += 1000) CHECK_FALSE(held.due(now, true));   // a debugger holds the teardown
    CHECK_FALSE(held.due(3 * ExitTimer::kMs + 1000, false));   // detached: counted from here
    for (std::uint64_t now = 3 * ExitTimer::kMs + 2000; now < 4 * ExitTimer::kMs + 1000; now += 1000) CHECK_FALSE(held.due(now, false));
    CHECK(held.due(4 * ExitTimer::kMs + 1000, false));
    ExitTimer plain{0, 0};
    bool fired = false;
    for (std::uint64_t now = 1000; now <= 2 * ExitTimer::kMs && !fired; now += 1000) fired = plain.due(now, false);
    CHECK(plain.lastMs == ExitTimer::kMs);   // an uninterrupted stall is reported at 60 s
}

TEST_CASE("present wait: a debugger or a resume gives the wait a fresh limit, a plain stand-still still ends it") {
    namespace d = mc2vk::present_thread::detail;
    std::mutex m;
    std::condition_variable cv;
    std::unique_lock lock(m);
    using namespace std::chrono_literals;
    int looks = 0;
    const auto start = d::Clock::now();
    CHECK_FALSE(d::waitPumping(lock, cv, [] { return false; }, [] {}, 30ms, 2ms, d::NoProgress{}, [&] { return ++looks < 40 && d::Clock::now() - start < 1s; }));
    CHECK(d::Clock::now() - start > 60ms);   // held past the limit while the debugger was there
    CHECK_FALSE(d::waitPumping(lock, cv, [] { return false; }, [] {}, 30ms));
}

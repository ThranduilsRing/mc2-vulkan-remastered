// Present worker waits and pacing (present_thread_wait.h): main keeps the window thread's queue serviced while it waits on the worker,
// gives up at a limit instead of hanging, sees a worker failure at the seal, and the cap spaces present starts by a full period.
#include "doctest.h"
#include "present_thread_wait.h"
#include "present_thread.h"
#include "gos_render.h"

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

using namespace std::chrono_literals;
namespace d = mc2vk::present_thread::detail;

// Trigger paths: code/loadscreen.cpp, GameOS/gameos/gos_render.h.
TEST_CASE("loading label: wall-time dots and named stages") {
    CHECK(graphics::loading_dots(0) == 0);
    CHECK(graphics::loading_dots(333) == 0);
    CHECK(graphics::loading_dots(334) == 1);
    CHECK(graphics::loading_dots(667) == 2);
    CHECK(graphics::loading_dots(1000) == 3);
    CHECK(graphics::loading_dots(1334) == 0);
    CHECK(graphics::loading_label("mission_settings_ready") == "Terrain");
    CHECK(graphics::loading_label("terrain_textures") == "Terrain textures");
    CHECK(graphics::loading_label("vegetation_pack") == "Vegetation");
    CHECK(graphics::loading_label("prop_materials") == "Materials");
    CHECK(graphics::loading_label("mission_ready") == "Ready");
}

// Trigger paths: gos_render.cpp, present_thread_wait.h, vk_render_infra.cpp, terrtxm2_load.cpp.
TEST_CASE("loading work: pumps while blocked and joins before returning") {
    std::atomic<bool> release = false;
    int pumps = 0, output = 0;
    const auto mainThread = std::this_thread::get_id();
    d::workPumping([&] {
        CHECK(std::this_thread::get_id() != mainThread);
        while (!release.load()) std::this_thread::yield();
        output = 42;
    }, [&] {
        CHECK(std::this_thread::get_id() == mainThread);
        if (++pumps == 3) release = true;
    });
    CHECK(pumps >= 3);   // the main thread may pump again after the release, before the worker has ended
    CHECK(output == 42);
}

TEST_CASE("loading work: propagates a worker failure after joining") {
    CHECK_THROWS_AS(d::workPumping([] { throw std::runtime_error("decode failed"); }, [] {}), std::runtime_error);
}

// Trigger paths: GameOS/gameos/gos_render.{h,cpp}, gameosmain.cpp.
TEST_CASE("loading pump: longest actual interval retains its phase and resets") {
    graphics::LoadingPumpStats stats;
    stats.begin(1000);
    stats.pumped(1050);
    stats.phase = "terrain";
    stats.pumped(6250);
    stats.phase = "models";
    stats.pumped(6300);
    CHECK(stats.maxGap == 5200);
    CHECK(stats.maxPhase == "terrain");
    stats.phase = {};
    stats.pumped(50000);
    CHECK(stats.maxGap == 5200);
    stats.begin(60000);
    stats.pumped(60099);
    CHECK(stats.maxGap == 99);
    CHECK(stats.maxPhase == "mission_load_start");
}

TEST_CASE("present split: blocked acquire releases Render after exactly one seal") {
    std::mutex mutex;
    std::condition_variable cv;
    bool finished = false, sealed = false, acquireEntered = false, releaseAcquire = false;
    int seals = 0;
    std::thread worker([&] {
        CHECK(d::afterRenderTail([&] {
            std::lock_guard lock(mutex);
            finished = true;
            return true;
        }, [&] {
            std::lock_guard lock(mutex);
            CHECK(finished);
            sealed = true;
            ++seals;
            cv.notify_all();
        }, [&] {
            std::unique_lock lock(mutex);
            acquireEntered = true;
            cv.notify_all();
            cv.wait(lock, [&] { return releaseAcquire; });
            return true;
        }));
    });
    std::unique_lock lock(mutex);
    const bool entered = d::waitPumping(lock, cv, [&] { return acquireEntered; }, [] {}, 5s);
    CHECK(entered);
    CHECK(finished);
    CHECK(sealed);
    CHECK(seals == 1);
    CHECK(d::canEnqueue(false, sealed));
    releaseAcquire = true;
    cv.notify_all();
    lock.unlock();
    worker.join();
}

TEST_CASE("present split: late failure drains a pending packet before teardown") {
    // Main enqueues N+1 during N's acquire. N then fails; the same production predicates keep teardown waiting for N+1.
    bool pending = false, busy = true, failed = false;
    int seals = 0, wsi = 0;
    CHECK_FALSE(d::afterRenderTail([] { return true; }, [&] { ++seals; }, [&] {
        REQUIRE(d::canEnqueue(pending, true));
        pending = true;
        ++wsi;
        failed = true;
        return false;
    }));
    CHECK_FALSE(d::drained(pending, busy));
    busy = false;
    CHECK_FALSE(d::drained(pending, busy));
    CHECK(d::discardPresent(failed));
    pending = false;
    busy = true;
    CHECK(d::afterRenderTail([] { return true; }, [&] { ++seals; }, [&] {
        if (!d::discardPresent(failed)) ++wsi;
        return true;
    }));
    CHECK_FALSE(d::drained(pending, busy));
    busy = false;
    CHECK(d::drained(pending, busy));
    CHECK(seals == 2);
    CHECK(wsi == 1);
    CHECK_FALSE(d::canEnqueue(true, true));
    CHECK_FALSE(d::canEnqueue(false, false));
}

TEST_CASE("present wait: the pump unblocks a worker stuck in a WSI SendMessage to main") {
    // The worker cannot finish until main services its sent message (the pump). A plain cv wait here would deadlock.
    std::mutex m;
    std::condition_variable cv;
    bool sealed = false;
    std::atomic<bool> serviced{false};
    std::atomic<int> pumps{0};
    std::thread worker([&] {
        while (!serviced.load()) std::this_thread::yield();   // blocked in vkQueuePresentKHR -> SendMessage(main)
        { std::lock_guard l(m); sealed = true; }
        cv.notify_all();
    });
    std::unique_lock lock(m);
    const bool ok = d::waitPumping(lock, cv, [&] { return sealed; }, [&] { ++pumps; serviced = true; }, 5s);
    CHECK(lock.owns_lock());
    lock.unlock();
    worker.join();
    CHECK(ok);
    CHECK(pumps.load() >= 1);
}

TEST_CASE("present wait: bounded, pumping every slice, lock held on return") {
    std::mutex m;
    std::condition_variable cv;
    int pumps = 0;
    std::unique_lock lock(m);
    const auto t0 = d::Clock::now();
    const bool ok = d::waitPumping(lock, cv, [] { return false; }, [&] { ++pumps; }, 40ms, 2ms);
    const auto took = d::Clock::now() - t0;
    CHECK_FALSE(ok);
    CHECK(lock.owns_lock());
    CHECK(took >= 40ms);
    CHECK(took < 2s);
    // A requested 2ms wait may sleep a full Windows timer tick. The deadline
    // bounds the wait, not the number of times this thread gets scheduled.
    CHECK(pumps >= 1);

    // Exercise repeated slices independently of the timer resolution. Each
    // callback must run unlocked; the fifth pump satisfies the predicate.
    pumps = 0;
    CHECK(d::waitPumping(lock, cv, [&] { return pumps == 5; }, [&] {
        CHECK_FALSE(lock.owns_lock());
        ++pumps;
    }, 5s, 2ms));
    CHECK(pumps == 5);
    CHECK(lock.owns_lock());
}

TEST_CASE("present wait: each finished step restarts the limit, a stand-still still ends") {
    std::mutex m;
    std::condition_variable cv;
    std::unique_lock lock(m);
    uint64_t steps = 0;
    const auto t0 = d::Clock::now();
    // 30 steps of 5 ms each: 150 ms of work against a 40 ms limit, then no step at all.
    const bool ok = d::waitPumping(lock, cv, [] { return false; }, [&] {
        if (steps < 30) { std::this_thread::sleep_for(5ms); ++steps; }
    }, 40ms, 2ms, [&] { return steps; });
    const auto took = d::Clock::now() - t0;
    CHECK_FALSE(ok);
    CHECK(steps == 30);
    CHECK(took >= 150ms);
    CHECK(took < 5s);
}

TEST_CASE("present wait: an already-true predicate returns without pumping") {
    std::mutex m;
    std::condition_variable cv;
    int pumps = 0;
    std::unique_lock lock(m);
    CHECK(d::waitPumping(lock, cv, [] { return true; }, [&] { ++pumps; }, 0s));
    CHECK(pumps == 0);
}

TEST_CASE("present handoff: a worker failure is visible to main as soon as the seal wait returns") {
    // Production order (present_thread.cpp run(), engine_present_vk.cpp presentFrame): reportFailure under the mailbox mutex, then seal.
    // Main's waitSealed is followed by recoverAsyncPresentFailure, so it must never see the seal without the failure.
    for (int i = 0; i < 200; ++i) {
        std::mutex m;
        std::condition_variable cv;
        bool sealed = false, failed = false;
        std::string failure;
        std::thread worker([&] {
            { std::lock_guard l(m); failed = true; failure = "vkAcquireNextImageKHR failed (-4)"; }
            { std::lock_guard l(m); sealed = true; }
            cv.notify_all();
        });
        std::unique_lock lock(m);
        REQUIRE(d::waitPumping(lock, cv, [&] { return sealed; }, [] {}, 5s));
        CHECK(failed);
        CHECK(failure == "vkAcquireNextImageKHR failed (-4)");
        lock.unlock();
        worker.join();
    }
}

TEST_CASE("present pacing: the period keeps sub-millisecond precision") {
    CHECK(d::presentPeriod(0) == d::Clock::duration::zero());
    CHECK(d::presentPeriod(-1) == d::Clock::duration::zero());
    CHECK(std::chrono::duration_cast<std::chrono::nanoseconds>(d::presentPeriod(60)).count() == 16'666'666);
    const auto p144 = std::chrono::duration_cast<std::chrono::microseconds>(d::presentPeriod(144)).count();
    CHECK(p144 == 6944);   // 1000/144 truncated to 6 ms would run the cap at 166 fps
}

TEST_CASE("present pacing: a late frame never earns a short interval for the next") {
    const int fps = 100;   // 10 ms
    const auto period = d::presentPeriod(fps);
    d::Clock::time_point t{};
    d::Clock::time_point lastStart = t;
    // Alternate a 25 ms present (late) with a 1 ms one; every packet is already waiting when the worker frees up.
    for (int i = 0; i < 20; ++i) {
        const auto presentTook = (i % 2 == 0) ? 25ms : 1ms;
        const auto end = lastStart + presentTook;
        const auto nextStart = d::presentNotBefore(lastStart, end, fps);
        CHECK(nextStart - lastStart >= period);
        CHECK(nextStart >= end);
        lastStart = nextStart;
    }
    // Uncapped: next start is now.
    CHECK(d::presentNotBefore(t, t + 3ms, 0) == t + 3ms);
}

TEST_CASE("present acquire: bounded timeout and cumulative drop reports survive repeated occlusion") {
    CHECK(d::acquireTimeoutNs == 250000000);
    uint64_t dropped = 0;
    int reports = 0;
    for (uint64_t i = 1; i <= 65; ++i) {
        const bool report = d::noteAcquireDrop(dropped);
        CHECK(dropped == i);
        CHECK(report == (i == 1 || i % 16 == 0));
        if (report) ++reports;
    }
    CHECK(reports == 5);
}

// Trigger paths: GameOS/gameos/gos_render.h, present_thread.h, code/missiongui_update.cpp, engine_present_vk.cpp.
TEST_CASE("background pause: takes a pause only when none is up and releases only a pause it took") {
    using A = BackgroundPause;
    CHECK(backgroundPauseAction(true, false, false) == A::Take);
    CHECK(backgroundPauseAction(true, false, true) == A::None);    // F1 help / server-migration pause already up: never touched
    CHECK(backgroundPauseAction(true, true, true) == A::None);     // still held
    CHECK(backgroundPauseAction(false, true, true) == A::Release);
    CHECK(backgroundPauseAction(false, false, true) == A::None);   // a pause we did not take stays
    CHECK(backgroundPauseAction(false, false, false) == A::None);
}

TEST_CASE("present teardown: a present still parked in the driver means leak the WSI objects and skip device destruction") {
    CHECK(d::leakWsiAtTeardown(true));
    CHECK(!d::leakWsiAtTeardown(false));
}

// Trigger paths: GameOS/gameos/gos_render.h, gos_render.cpp.
TEST_CASE("background classification: only an unseen window skips present; focus loss alone pauses only on the player's choice") {
    CHECK(!gos_BackgroundSkipsPresent(true, false));    // visible but unfocused: keeps drawing
    CHECK(gos_BackgroundSkipsPresent(false, false));    // minimized / hidden / off every display
    CHECK(gos_BackgroundSkipsPresent(true, true));      // cloaked (other virtual desktop)
    CHECK(!gos_BackgroundPauses(false, true));          // focused and visible
    CHECK(gos_BackgroundPauses(false, false));          // unfocused: Pause mode pauses
    CHECK(gos_BackgroundPauses(true, true));
}

// Trigger paths: GameOS/gameos/present_thread_wait.h, vulkan_context.cpp (lockSubmit).
TEST_CASE("queue lock wait: a parked present never ends the game, an unparked 31 s wait does") {
    CHECK(!d::giveUp(31s, 30s, true));
    CHECK(!d::giveUp(3600s, 30s, true));
    CHECK(d::giveUp(31s, 30s, false));
    CHECK(!d::giveUp(29s, 30s, false));
}

// Trigger paths: GameOS/gameos/present_thread_wait.h, present_thread.h, engine_present_vk.cpp, vulkan_context.cpp.
namespace {
bool idleWithin(d::BoundedCall& call, std::chrono::milliseconds bound) {
    const auto end = d::Clock::now() + bound;
    while (call.busy()) { if (d::Clock::now() > end) return false; std::this_thread::yield(); }
    return true;
}
// The present body's order: frame-top gate, then the rebuild/resize/waitIdle work, then the bounded present. `queue` stands for the present
// queue mutex a parked vkQueuePresentKHR holds; the waitIdle inside the rebuild needs it (an unbounded wait would park the worker, as in life).
struct FakeWsi {
    std::timed_mutex queue;
    std::atomic<bool> release = false, locked = false;
    std::atomic<int> rebuilds = 0, drops = 0, presents = 0, rebuildBlocked = 0;
    // The parked call holds the queue only once its thread ran: wait for that, never for time.
    void waitParked() { while (!locked.load()) std::this_thread::yield(); }
    d::BoundedCall call;
    bool gated = true;
    void frame(bool displayChanged) {
        if (gated && d::parkedGate([&] { return call.busy(); }, [&] { ++drops; }, [] {})) return;
        if (displayChanged) {   // WM_DISPLAYCHANGE / resize / vsync-change rebuild
            if (!queue.try_lock_for(100ms)) { ++rebuildBlocked; return; }
            queue.unlock();
            ++rebuilds;
        }
        if (call.run([&] { std::lock_guard g(queue); locked = true; while (!release.load()) std::this_thread::yield(); }, 20ms) != d::BoundedCall::Result::Busy)
            ++presents;
    }
};
}

TEST_CASE("bounded WSI call: a parked driver call returns to the caller at the bound, refuses new calls, and recovers") {
    std::atomic<bool> release = false;
    std::atomic<int> inits = 0, ran = 0;
    d::BoundedCall call([&] { ++inits; });
    CHECK(call.run([&] { ++ran; }, 10s) == d::BoundedCall::Result::Done);
    CHECK(ran == 1);
    const auto t0 = d::Clock::now();
    CHECK(call.run([&] { while (!release.load()) std::this_thread::yield(); ++ran; }, 50ms) == d::BoundedCall::Result::Pending);
    CHECK(d::Clock::now() - t0 < 10s);                  // the caller is back at the bound, not when the driver returns
    CHECK(call.busy());
    CHECK(call.run([&] { ++ran; }, 50ms) == d::BoundedCall::Result::Busy);   // frame dropped: the job never started
    release = true;                                      // focus regained: the driver returns the call
    CHECK(idleWithin(call, 20s));
    CHECK(ran == 2);
    CHECK(call.run([&] { ++ran; }, 10s) == d::BoundedCall::Result::Done);
    CHECK(ran == 3);
    CHECK(inits == 1);
}

TEST_CASE("bounded WSI call: the parked flag lasts from the timeout to the call's own return, so a finished call leaves no stale park") {
    std::atomic<bool> release = false;
    d::BoundedCall call;
    const auto parked = call.parkedFlag();
    CHECK(!parked->load());
    CHECK(call.run([&] { while (!release.load()) std::this_thread::yield(); }, 30ms) == d::BoundedCall::Result::Pending);
    CHECK(parked->load());
    release = true;
    CHECK(idleWithin(call, 20s));
    CHECK(!parked->load());   // the queue lock wait in lockSubmit keeps its 30 s exit for a stall that is not this call
    CHECK(call.run([] {}, 10s) == d::BoundedCall::Result::Done);
    CHECK(!parked->load());
}

TEST_CASE("bounded WSI call: destroying it while the driver still holds the call does not block") {
    auto release = std::make_shared<std::atomic<bool>>(false);
    auto exited = std::make_shared<std::atomic<bool>>(false);
    auto started = std::make_shared<std::atomic<bool>>(false);
    d::Clock::time_point t0;
    {
        d::BoundedCall call;
        CHECK(call.run([release, exited, started] { *started = true; while (!release->load()) std::this_thread::yield(); *exited = true; }, 20ms) == d::BoundedCall::Result::Pending);
        // The bound can elapse before the worker thread is scheduled (loaded machine); a job still queued when the object dies never runs
        // by design, so wait until the driver call is really held before destroying it.
        const auto up = d::Clock::now() + 10s;
        while (!started->load() && d::Clock::now() < up) std::this_thread::yield();
        REQUIRE(started->load());
        t0 = d::Clock::now();   // the destructor at the closing brace is what must not block
    }
    CHECK(d::Clock::now() - t0 < 10s);
    *release = true;   // let the detached thread finish before the process exits
    const auto end = d::Clock::now() + 20s;
    while (!exited->load() && d::Clock::now() < end) std::this_thread::yield();
    CHECK(exited->load());
}

TEST_CASE("present body order: a parked present drops the frame before a displayChanged rebuild can wait on its queue") {
    FakeWsi w;
    w.frame(false);                    // present parks in the driver
    w.waitParked();
    CHECK(w.call.busy());
    w.frame(true);                     // WM_DISPLAYCHANGE frame while parked
    w.frame(true);
    CHECK(w.drops == 2);
    CHECK(w.rebuilds == 0);
    CHECK(w.rebuildBlocked == 0);      // never reached the queue wait
    w.release = true;                  // focus regained
    CHECK(idleWithin(w.call, 2s));
    w.release = false;
    w.frame(true);                     // presenting and the rebuild both resume
    CHECK(w.rebuilds == 1);
    w.release = true;
    CHECK(idleWithin(w.call, 2s));
}

TEST_CASE("present body order: without the frame-top gate the rebuild waits on the parked queue (f3ec8c6d5 ordering)") {
    FakeWsi w;
    w.gated = false;
    w.frame(false);
    w.waitParked();
    CHECK(w.call.busy());
    w.frame(true);
    CHECK(w.rebuildBlocked == 1);      // the worker would be parked here, holding submitMutex_, with main stuck in waitSealed
    w.release = true;
    CHECK(idleWithin(w.call, 2s));
}

// A fake clock that moves `step` ms per look, so the wait's decision runs without real time.
namespace {
struct FakeClock {
    uint64_t t = 0, step = 1000;
    uint64_t operator()() { const uint64_t v = t; t += step; return v; }
};
bool waitFake(FakeClock& clock, uint64_t limitMs, auto pred, auto paused, auto loading) {
    std::mutex m;
    std::condition_variable cv;
    std::unique_lock lock(m);
    return d::waitPumping(lock, cv, pred, [] {}, std::chrono::milliseconds(limitMs), 1ms, d::NoProgress{}, paused, std::ref(clock), loading);
}
}

TEST_CASE("a marked present build can finish after the ordinary deadline") {
    const auto never = [] { return false; };
    FakeClock plain;
    CHECK_FALSE(waitFake(plain, 5000, [&] { return plain.t >= 35000; }, never, never));   // unmarked: the ordinary deadline holds
    FakeClock build;
    CHECK(waitFake(build, 5000, [&] { return build.t >= 35000; }, never, [] { return true; }));
    FakeClock tsan;   // a limit above the cap is never cut short by it
    CHECK(waitFake(tsan, 900000, [&] { return tsan.t >= 65000; }, never, [] { return true; }));
    FakeClock ends;   // the mark closes at 30 s: the 5 s limit counts from the last look that saw it
    CHECK(waitFake(ends, 5000, [&] { return ends.t >= 33000; }, never, [&] { return ends.t < 30000; }));
    FakeClock after;
    CHECK_FALSE(waitFake(after, 5000, [&] { return after.t >= 36000; }, never, [&] { return after.t < 30000; }));
}

TEST_CASE("present deadlines restart on resume and debugger detach") {
    const auto never = [] { return false; };
    FakeClock resumed;
    bool slept = false;
    CHECK(waitFake(resumed, 5000, [&] { if (!slept && resumed.t >= 4000) { resumed.t += 30 * 60 * 1000; slept = true; } return slept && resumed.t >= 30 * 60 * 1000 + 8000; }, never, never));
    FakeClock dbg;
    CHECK(waitFake(dbg, 5000, [&] { return dbg.t >= 24000; }, [&] { return dbg.t < 22000; }, never));   // detached just before the old limit would end it
}

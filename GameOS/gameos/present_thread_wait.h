// present_thread_wait.h - the pure pieces of the present worker's mailbox (no Vulkan, no SDL), so tests/unit can drive them.
//
// WHAT: the main-thread wait that keeps the window thread's message queue serviced, and the present-cap deadline.
// WHY: a Win32 WSI call on the worker (acquire, present, swapchain create) may SendMessage to the window-owning thread, which is main. A main
// thread parked in a plain condition wait never answers, so the worker never returns and the wait never ends. Every wait here hands each
// slice to `pump` with the lock released, and gives up at a limit so the caller can recover or fail instead of hanging.
#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <thread>
#include <algorithm>
#ifndef _WIN32
#include <time.h>
#endif
#include "hung_watch.h"

namespace mc2vk::present_thread::detail {
using Clock = std::chrono::steady_clock;

// Only service on the window owner, and credit progress after dispatch returns.
template<class Pump, class Stamp>
void serviceWindow(bool owner, Pump&& pump, Stamp&& stamp) {
    if (!owner) return;
    pump();
    stamp();
}

// Keep the window thread responsive while a synchronous driver/decoder call runs.
// get() joins before the caller's captured inputs or output storage can expire.
template<class Work, class Pump>
void workPumping(Work&& work, Pump&& pump) {
    auto result = std::async(std::launch::async, std::forward<Work>(work));
    while (result.wait_for(std::chrono::milliseconds(25)) != std::future_status::ready)
        pump();
    result.get();
}

struct NoProgress { constexpr uint64_t operator()() const { return 0; } };
struct NeverPaused { constexpr bool operator()() const { return false; } };

struct NeverLoading { constexpr bool operator()() const { return false; } };

// Milliseconds on a clock that keeps counting through a system suspend (steady_clock on Linux does not), so a wake shows as a gap.
struct RealNow {
    uint64_t operator()() const {
#ifdef _WIN32
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count());
#else
        timespec ts{};
#ifdef __linux__
        clock_gettime(CLOCK_BOOTTIME, &ts);   // steady_clock stops in suspend here; macOS' CLOCK_MONOTONIC keeps counting
#else
        clock_gettime(CLOCK_MONOTONIC, &ts);
#endif
        return static_cast<uint64_t>(ts.tv_sec) * 1000u + static_cast<uint64_t>(ts.tv_nsec) / 1000000u;
#endif
    }
};

// Wait for pred() with `lock` held on entry and on return. Returns false only when `limit` passed with pred() still false.
// `limit` counts from the last change of progress(): a wait whose other side keeps finishing steps is not a stand-still. It counts anew
// after a gap between two looks of this thread (sleep and wake) and whenever paused() says a debugger holds the process. While loading()
// says a marked shader build runs, the limit counts from the last look that saw it, for at most the load allowance (LoadHold::kCapMs).
// The clock and the probes are passed in so tests/unit drive the decision with a fake clock.
template <class Pred, class Pump, class Progress = NoProgress, class Paused = NeverPaused, class Now = RealNow, class Loading = NeverLoading>
bool waitPumping(std::unique_lock<std::mutex>& lock, std::condition_variable& cv, Pred pred, Pump&& pump, Clock::duration limit,
                 Clock::duration slice = std::chrono::milliseconds(2), Progress progress = {}, Paused paused = {}, Now nowMs = {}, Loading loading = {}) {
    const auto limitMs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(limit).count());
    uint64_t prev = nowMs();   // the deadline and the gap check start from one read: a suspend between two reads could not be seen
    uint64_t anchor = prev;
    auto seen = progress();
    uint64_t markedSince = prev;
    bool marked = false;
    while (!pred()) {
        const uint64_t now = nowMs();
        if (paused() || mc2::hung::HangClock::jumped(prev, now)) { anchor = now; markedSince = now; }
        prev = now;
        if (const auto step = progress(); step != seen) { seen = step; anchor = now; }
        // The limit counts from the last look that saw the mark (as the frame watchdog's load hold does), and one mark run ends after kCapMs.
        if (loading()) {
            if (!marked) { marked = true; markedSince = now; }
            if (now - markedSince < mc2::hung::LoadHold::kCapMs) anchor = now;   // past the cap the ordinary limit decides, never sooner than `limit`
        } else {
            marked = false;
        }
        if (now - anchor >= limitMs) return false;
        const Clock::duration left = std::chrono::milliseconds(limitMs - (now - anchor));
        if (cv.wait_for(lock, left < slice ? left : slice, pred)) return true;
        lock.unlock();
        pump();
        lock.lock();
    }
    return true;
}

// Main's wait for the queue lock (lockSubmit) ends the game only when the limit passed and no present call is parked in the driver: the
// parked call holds the one queue lock and the driver may keep it past the limit (covered window, locked session, monitor off).
constexpr bool giveUp(Clock::duration elapsed, Clock::duration limit, bool presentParked) { return elapsed >= limit && !presentParked; }

// Present-start spacing for a cap, in the clock's own ticks: 144 fps is 6.944 ms, not the 6 ms that 1000/fps gives. 0 = uncapped.
constexpr Clock::duration presentPeriod(int fps) {
    return fps > 0 ? std::chrono::duration_cast<Clock::duration>(std::chrono::nanoseconds(1'000'000'000LL / fps)) : Clock::duration::zero();
}
// When the worker may take the next packet after a present that STARTED at `started`: one full period later, or now if that has passed.
// Spacing starts (not ends) means a late frame never earns a short interval for the frame behind it.
constexpr Clock::time_point presentNotBefore(Clock::time_point started, Clock::time_point now, int fps) {
    const auto due = started + presentPeriod(fps);
    return due > now ? due : now;
}

// One blocking driver call (vkQueuePresentKHR) at a time on a thread of its own, so a driver that parks the call (occluded, ghosted or
// fullscreen-transitioning window) can never park the present worker, and through the one-deep mailbox the main thread, for longer than `bound`.
// While a call is still parked a new run() is refused (Busy) so the caller drops that frame; once the driver returns, the next run() proceeds,
// which is the recovery on focus regain. The parked job's captures live in the shared state, so the object may be destroyed while it runs.
class BoundedCall {
public:
    enum class Result { Done, Pending, Busy };
    using Job = std::function<void()>;
    explicit BoundedCall(Job threadInit = {}) : st_(std::make_shared<State>()) { st_->init = std::move(threadInit); }
    BoundedCall(const BoundedCall&) = delete;
    BoundedCall& operator=(const BoundedCall&) = delete;
    ~BoundedCall() {
        { std::lock_guard g(st_->m); st_->quit = true; }
        st_->cv.notify_all();
        if (th_.joinable()) th_.detach();   // a parked driver call may never return: never join it
    }
    bool busy() const { std::lock_guard g(st_->m); return st_->has || st_->running; }
    // True from the moment run() returned Pending until the call itself returns; set and cleared under the state lock, so a call that
    // finishes cannot leave it stale. The flag outlives this object (a parked call may).
    std::shared_ptr<std::atomic<bool>> parkedFlag() const { return st_->parked; }
    Result run(Job job, Clock::duration bound) {
        std::unique_lock lock(st_->m);
        if (st_->has || st_->running) return Result::Busy;
        st_->job = std::move(job);
        st_->has = true;
        const auto ticket = ++st_->issued;
        if (!th_.joinable()) th_ = std::thread([s = st_] { loop(s); });
        st_->cv.notify_all();
        if (st_->cv.wait_for(lock, bound, [&] { return st_->finished >= ticket; })) return Result::Done;
        st_->parked->store(true, std::memory_order_relaxed);
        return Result::Pending;
    }

private:
    struct State {
        std::mutex m;
        std::condition_variable cv;
        Job job, init;
        bool has = false, running = false, quit = false;
        uint64_t issued = 0, finished = 0;
        std::shared_ptr<std::atomic<bool>> parked = std::make_shared<std::atomic<bool>>(false);
    };
    static void loop(std::shared_ptr<State> s) {
        if (s->init) s->init();
        std::unique_lock lock(s->m);
        for (;;) {
            s->cv.wait(lock, [&] { return s->has || s->quit; });
            if (s->quit || !s->has) return;   // a job queued after quit never runs
            Job job = std::move(s->job);
            s->has = false;
            s->running = true;
            lock.unlock();
            job();
            lock.lock();
            s->running = false;
            s->parked->store(false, std::memory_order_relaxed);
            ++s->finished;
            s->cv.notify_all();
        }
    }
    std::shared_ptr<State> st_;
    std::thread th_;
};
}  // namespace mc2vk::present_thread::detail

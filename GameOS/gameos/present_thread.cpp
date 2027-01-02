#include "Platform/Clock.hpp"
#include "Platform/Thread.hpp"
#include "present_thread.h"
#include "load_plan.h"
#include "gos_render.h"
#include "present_thread_wait.h"
#include "engine_present_vk.h"
#include "vulkan_context.h"
#include "vk_render_infra.h"
#include "vk_texture_residency.h"
#include "render_backend_select.h"
#include "gos_crashbundle.h"
#include "../../mclib/sim_overlap.h"
#include "../../mclib/battle_bench_wait.h"
#include "Gates/gate.h"
#include "diagnostic_trace.h"
#include <SDL3/SDL.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>
#include <cassert>
#include "Platform/Window.hpp"

namespace mc2vk::present_thread {
namespace {
struct Packet {
    uint32_t width, height, renderFrame, fireFrame;
    bool verify;
    int fps;
    double barTag;
    std::vector<ResidentTextureRef> retiredTextures;
    std::vector<uint32_t> retiredHudTextures;
};
std::mutex mutex;
std::condition_variable changed;
std::thread worker;
thread_local bool isWorker = false;
thread_local double workerBarTag = -1;
std::atomic<std::thread::id> mainThread{};
bool running = false, quitting = false, pending = false, busy = false, sealed = true, ready = false;
bool rollback = false;
bool failed = false;          // the worker's present path is broken; main recovers at the next frame top
std::string failure;
Packet packet{};
int paceFps = 0;
std::vector<ResidentTextureRef> retiredTextures;
std::vector<uint32_t> retiredHudTextures;

// Past kStall the session rolls back to the inline present (as before). Past kHung the worker is not coming back: a frozen game is worse
// than an exit that names the wait, so leave unless a debugger holds the worker.
#ifdef MC2_TSAN   // ThreadSanitizer + software Vulkan (lavapipe): a frame takes seconds, which is neither a stall nor a hang.
// kStall scales with kHung: a 5 s stall under TSan rolled the present worker back to the inline present, and the run lost its Main-vs-worker overlap.
constexpr auto kStall = std::chrono::seconds(900);
constexpr auto kHung = std::chrono::seconds(1800);
#else
constexpr auto kStall = std::chrono::seconds(5);
constexpr auto kHung = std::chrono::seconds(30);
#endif

// Cap sleep. std::this_thread::sleep_until rounds to the 1 ms system tick: a 165 fps cap (6.06 ms) slept to 7.0 ms (143 fps), which main
// saw as ~4 ms of Frame.WaitSealed per frame. A high-resolution waitable timer covers all but the last 300 us, a short spin the rest.
void sleepUntilPrecise(detail::Clock::time_point due) { mc2::platform::SleepUntilPrecise(due); }
bool debuggerAttached() { return mc2::platform::DebuggerAttached(); }
// A marked shader build (HDR rebuild, pipeline compile) on the worker being waited on gets the frame watchdog's load allowance here too.
bool buildMarked() { return graphics::g_workerLoads.load(std::memory_order_relaxed) > 0; }
std::atomic<uint64_t> steps{0};   // rebuild steps the worker finished (noteStep)

// Main-side wait on the worker, `lock` held. Pumps the window thread's sent messages throughout (see present_thread_wait.h).
template <class Pred>
void waitWorker(std::unique_lock<std::mutex>& lock, Pred pred, std::string_view hungReason) {
    if (detail::waitPumping(lock, changed, pred, pumpWindowMessages, kStall, std::chrono::milliseconds(2), detail::NoProgress{}, debuggerAttached, detail::RealNow{}, buildMarked)) return;
    std::fprintf(stderr, "[PRESENT_THREAD] STALL >5s; inline rollback after owner quiescence\n");
    rollback = true;
    // A slow swapchain rebuild that still finishes steps is not hung; the limit counts from its last step.
    while (!detail::waitPumping(lock, changed, pred, pumpWindowMessages, kHung - kStall, std::chrono::milliseconds(2),
                                [] { return steps.load(std::memory_order_relaxed); }, debuggerAttached, detail::RealNow{}, buildMarked)) {
        if (debuggerAttached()) continue;
        lock.unlock();
        mc2::fatalBackendFailure(mc2::FatalKind::Stall, std::string(hungReason).c_str());
    }
}

// start(): the worker only flags itself ready, so no stall rollback; past kHung it never started.
template <class Pred>
void waitStarted(std::unique_lock<std::mutex>& lock, Pred pred) {
    while (!detail::waitPumping(lock, changed, pred, pumpWindowMessages, kHung, std::chrono::milliseconds(2), detail::NoProgress{}, debuggerAttached, detail::RealNow{}, buildMarked)) {
        if (debuggerAttached()) continue;
        lock.unlock();
        mc2::fatalBackendFailure("present worker never started");
    }
}

void run() {
    isWorker = true;
    graphics::t_presentWorker = true;
    crashbundle_guard_thread_stack();
    mc2::overlap::registerThread(mc2::overlap::Owner::Render);
    {
        std::lock_guard lock(mutex);
        mc2::overlap::setRenderWorkerOwns(false);
        ready = true;
    }
    changed.notify_all();
    for (;;) {
        Packet next;
        bool discard = false;
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [] { return pending || quitting; });
            if (!pending && quitting) break;
            next = std::move(packet);
            pending = false;
            busy = true;
            discard = detail::discardPresent(failed);
        }
        mc2::overlap::registerThread(mc2::overlap::Owner::Render);
        next.retiredTextures.clear();
        const auto started = detail::Clock::now();
        auto& present = getOrCreateEnginePresentVk();
        present.retireHudTextures(std::move(next.retiredHudTextures));
        if (infra::deviceLostLatched()) {
            // No further queue work on a lost device: decline the frame and let main end the session.
            reportFailure("Vulkan device lost");
            seal();
        } else {
            workerBarTag = next.barTag;
            present.setCaptureFrame(next.renderFrame, next.fireFrame);
            if (!present.presentFrame(discard ? 0 : next.width, discard ? 0 : next.height, !discard && next.verify)) {
                std::fprintf(stderr, "[PRESENT_THREAD] present failed: %s\n", present.health().fallback_reason.c_str());
            }
        }
        // The cap spaces present STARTS, so a late frame cannot buy a short interval for the one behind it. Main records the next frame
        // during this sleep: the frame above is already sealed.
        sleepUntilPrecise(detail::presentNotBefore(started, detail::Clock::now(), next.fps));
        {
            std::lock_guard lock(mutex);
            busy = false;
        }
        changed.notify_all();
    }
}
}

void pumpWindowMessages() {
    graphics::pump_window_events();
    detail::serviceWindow(std::this_thread::get_id() == mainThread.load(std::memory_order_relaxed), mc2::platform::ServiceSentMessages,
                          graphics::note_window_pumped);
}

double frameBarTag() { return isWorker ? std::exchange(workerBarTag, -1.0) : mc2::load::g_frames.takeNext(); }
void settleFrameBar(double tag, bool shown) { mc2::load::g_frames.settleBarSample(tag, shown, SDL_GetTicks()); }
namespace { std::atomic<uint64_t> s_lastPresentedMs{0}, s_presentedCount{0}; }
void notePresented() { const uint64_t now = SDL_GetTicks(); s_lastPresentedMs.store(now ? now : 1, std::memory_order_relaxed); s_presentedCount.fetch_add(1, std::memory_order_relaxed); }
uint64_t presentedCount() { return s_presentedCount.load(std::memory_order_relaxed); }
uint64_t lastPresentedMs() { return s_lastPresentedMs.load(std::memory_order_relaxed); }
namespace { std::mutex s_parkedM; std::shared_ptr<std::atomic<bool>> s_presentParked; }
void setPresentParkedFlag(std::shared_ptr<std::atomic<bool>> flag) { std::lock_guard g(s_parkedM); s_presentParked = std::move(flag); }
bool presentParked() { std::lock_guard g(s_parkedM); return s_presentParked && s_presentParked->load(std::memory_order_relaxed); }
void noteStep() { steps.fetch_add(1, std::memory_order_relaxed); }

void start() {
    mc2::overlap::assertMainThread("present_thread::start");
    std::unique_lock lock(mutex);
    if (running) return;
    mainThread.store(std::this_thread::get_id(), std::memory_order_relaxed);
    running = true;
    quitting = false;
    ready = false;
    mc2::overlap::setPresentWorkerRegistered(true);
    worker = std::thread(run);
    waitStarted(lock, [] { return ready; });
    if (mc2_diag::tagRequested("PRESENT_THREAD"))   // the worker ships ON: the start line is opt-in (stall / failure lines stay fail-loud)
        std::fprintf(stderr, "[PRESENT_THREAD] enabled mailbox_depth=1\n");
}
bool enabled() { return running; }
void hungWait(std::string_view reason) {
    if (!debuggerAttached()) mc2::fatalBackendFailure(mc2::FatalKind::Stall, std::string(reason).c_str());
}
bool onWorker() { return isWorker; }
void waitSealed(std::source_location site) {
    if (!running || isWorker) return;
    std::unique_lock lock(mutex);
    const auto began = std::chrono::steady_clock::now();
    if (!sealed) mc2::battlebench::noteVkWait(site.function_name(), began);
    mc2::battlebench::WaitScope timed(mc2::battlebench::WaitSealedNs);
    waitWorker(lock, [] { return sealed; }, "Vulkan present worker hung: no seal for 30 s");
    if (rollback && std::this_thread::get_id() == mainThread.load(std::memory_order_relaxed)) {
        lock.unlock();
        stop();
        std::fprintf(stderr, "[PRESENT_THREAD] INLINE FALLBACK active\n");
    }
}
void waitIdle() {
    if (!running || isWorker) return;
    std::unique_lock lock(mutex);
    waitWorker(lock, [] { return detail::drained(pending, busy); }, "Vulkan present worker hung: not idle for 30 s");
}
void enqueue(uint32_t width, uint32_t height, bool verify, uint32_t renderFrame, uint32_t fireFrame) {
    mc2::overlap::assertMainThread("present_thread::enqueue");
    // Recorded islands still reserved record here, on main, before the worker can queue anything: the worker's composite submit must never overtake an
    // unrecorded entry (it only ever queues a prefix, VulkanContext::flushPendingLocked).
    if (auto* ctx = engineVulkanContextIfValid()) ctx->resolveRecorded();
    std::lock_guard lock(mutex);
    assert(detail::canEnqueue(pending, sealed));
    packet = {width, height, renderFrame, fireFrame, verify, paceFps, mc2::load::g_frames.takeNext(), std::move(retiredTextures), std::move(retiredHudTextures)};
    sealed = false;
    pending = true;
    mc2::overlap::setRenderWorkerOwns(true);
    changed.notify_all();
}
void seal() {
    if (!isWorker) return;
    mc2::overlap::assertOwner(mc2::overlap::Owner::Render, "present_thread::seal");
    std::lock_guard lock(mutex);
    assert(!sealed);
    mc2::overlap::setRenderWorkerOwns(false);
    mc2::overlap::registerThread(mc2::overlap::Owner::Present);
    sealed = true;
    changed.notify_all();
}
void pace(int fps) {
    mc2::overlap::assertMainThread("present_thread::pace");
    paceFps = fps;
}
void forgetTexture(uint32_t handle) {
    mc2::overlap::assertMainThread("present_thread::forgetTexture");
    retiredHudTextures.push_back(handle);
    auto retired = getOrCreateEngineVulkanContext().textures().detachLegacyUi(handle);
    for (auto& texture : retired) retiredTextures.push_back(std::move(texture));
}
void reportFailure(std::string_view reason) {
    if (!isWorker) return;   // the inline present returns false to its host, which recovers on the spot
    std::lock_guard lock(mutex);
    if (!failed) failure = reason.empty() ? std::string("(unspecified)") : std::string(reason);
    failed = true;
}
bool takeFailure(std::string& reason) {
    mc2::overlap::assertMainThread("present_thread::takeFailure");
    std::unique_lock lock(mutex);
    if (!failed) return false;
    // Post-seal failure may race a new enqueue. The worker retires that packet without WSI; teardown waits for both packets to drain.
    if (running) waitWorker(lock, [] { return detail::drained(pending, busy); }, "Vulkan present worker hung: not idle for 30 s after a failure");
    failed = false;
    reason = std::move(failure);
    failure.clear();
    return true;
}
void stop() {
    mc2::overlap::assertMainThread("present_thread::stop");
    if (!running) return;
    waitIdle();
    {
        std::lock_guard lock(mutex);
        quitting = true;
    }
    changed.notify_all();
    // The inline rollback stops a worker that stalled >5 s; it may still sit in a WSI call that waits on this (the window) thread.
    detail::workPumping([] { worker.join(); }, pumpWindowMessages);
    running = false;
    mc2::overlap::setRenderWorkerOwns(false);
    mc2::overlap::setPresentWorkerRegistered(false);
    retiredTextures.clear();
    for (const auto handle : retiredHudTextures) getOrCreateEnginePresentVk().releaseHudTextures(handle);
    retiredHudTextures.clear();
}
}

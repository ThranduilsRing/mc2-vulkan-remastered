#include "Platform/Thread.hpp"
// G7 sim/render overlap worker and audit hooks. Design and the shared-structure audit: docs/plans/2026-10-28-g7-overlap-audit.md.
#include "../../mclib/sim_overlap.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <mutex>
#include <random>
#include <map>
#include <string>
#include <thread>
#include <utility>

#include "Gates/gate.h"
#include "mission_warmup.h"
#ifdef TRACY_ENABLE
#include <tracy/Tracy.hpp>
#endif
#include "Platform/Crash.hpp"

namespace mc2::overlap {
namespace {

Hooks g_hooks{};
constexpr int kUnregistered = -1;
thread_local int t_role = kUnregistered;   // Owner value once the thread registered
thread_local bool t_onSimWorker = false;
thread_local uint32_t t_simFrame = 0;
std::atomic<bool> g_renderThread{false};   // a dedicated render thread registered: Main no longer owns Render
std::atomic<bool> g_presentThread{false};
std::atomic<bool> g_inFlight{false};
std::atomic<unsigned> g_violations{0};
char g_lastSite[96] = "none";                // diagnostic only: site of the most recent violation (racy by design)
void (*g_fatalSink)(std::string_view) = nullptr;   // crash-bundle writer, set by installFatalHandlers (the lib also links into tools without one)

// Audit levels above 2 add jitter with a private RNG, leaving the sim's streams unchanged.
void jitterSleep() {
    const int maxMs = mc2::gate::get<"MC2_SIM_OVERLAP_AUDIT">() - 2;
    if (maxMs <= 0) return;
    thread_local std::minstd_rand rng(static_cast<unsigned>(std::chrono::steady_clock::now().time_since_epoch().count()));
    const int ms = static_cast<int>(rng() % static_cast<unsigned>(maxMs + 1));
    if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

struct Worker {
    std::mutex m;
    std::condition_variable cv;        // wakes the worker (job posted) and the joiner (job finished)
    std::function<void()> job;
    bool posted = false;
    bool started = false;
    bool quit = false;                 // shutdownWorker: the worker returns once no job is posted
    void* thread = nullptr;
    ~Worker() { mc2::platform::DetachThread(thread); }
};
Worker g_worker;

// Test-only (MC2_SIM_FAULT_INJECT): 1 throws on the worker, 2 trips the CRT invalid-parameter handler, 3 a hard violation.
void faultInject();

void workerMain() {
    registerThread(Owner::Sim);
#ifdef TRACY_ENABLE
    tracy::SetThreadName("SimOverlap");
#endif
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lk(g_worker.m);
            g_worker.cv.wait(lk, [] { return g_worker.posted || g_worker.quit; });
            if (!g_worker.posted) return;   // quit with nothing posted
            job = std::move(g_worker.job);
            g_worker.posted = false;
        }
        {
#ifdef TRACY_ENABLE
            ZoneScopedN("SimOverlap.Tick");
#endif
            jitterSleep();
            faultInject();
            // No catch here: an uncaught exception must reach the top-level crash-bundle filter on THIS thread with the
            // throw stack intact (a barrier that rethrew on Main moved the minidump away from the throw site).
            job();
        }
        {
            std::lock_guard<std::mutex> lk(g_worker.m);
            g_inFlight.store(false, std::memory_order_release);
        }
        g_worker.cv.notify_all();
    }
}

void startWorker() {
    // Preserve the ABL/path/LOS recursion stack size.
    g_worker.thread = mc2::platform::StartThread(workerMain, 8u << 20);
}

void violation(std::string_view kind, std::string_view site, bool hard = false) {
    const unsigned n = g_violations.fetch_add(1, std::memory_order_relaxed) + 1;
    // Audit >= 2 is the read-set listing mode (the tick always kicks early now): every distinct site prints once, nothing aborts.
    const int audit = mc2::gate::get<"MC2_SIM_OVERLAP_AUDIT">();
    const bool listMode = audit >= 2;
    const bool abortNow = hard || (audit && !listMode);
    std::snprintf(g_lastSite, sizeof g_lastSite, "%.*s %.*s", static_cast<int>(kind.size()), kind.data(),
        static_cast<int>(site.size()), site.data());
    // First hit of each distinct site prints (a read-set list), capped; repeats of a printed site stay silent.
    bool firstOfSite = false;
    {
        // Per-site hit counts, printed as a table every 2048 hits (the last table of a run is the census).
        static std::mutex m;
        static std::map<std::string, std::uint64_t> seen;
        std::lock_guard<std::mutex> lk(m);
        const std::string key = std::string(kind) + " " + std::string(site);
        if (seen.contains(key) || seen.size() < 400) {
            std::uint64_t& hits = seen[key];
            firstOfSite = hits == 0;
            ++hits;
        }
        if (listMode && (n & 2047u) == 0) {
            for (const auto& [k, c] : seen) std::fprintf(stderr, "[SIM_OVERLAP v1] VIOLATION census site=\"%s\" count=%llu\n", k.c_str(), static_cast<unsigned long long>(c));
            std::fflush(stderr);
        }
    }
    if (firstOfSite || n <= 20 || abortNow) {
        std::fprintf(stderr, "[SIM_OVERLAP v1] VIOLATION %.*s site=%.*s count=%u%s\n",
            static_cast<int>(kind.size()), kind.data(), static_cast<int>(site.size()), site.data(), n, abortNow ? " abort=1" : "");
        std::fflush(stderr);   // smoke/video_decode grep this line: it must be out before the bundle ends the process
    }
    if (abortNow) {
        char line[192];
        std::snprintf(line, sizeof line, "[SIM_OVERLAP v1] VIOLATION %.*s site=%.*s count=%u abort=1", static_cast<int>(kind.size()),
            kind.data(), static_cast<int>(site.size()), site.data(), n);
        if (g_fatalSink) g_fatalSink(line);
        std::abort();
    }
}

const char* ownerName(Owner o) { return o == Owner::Main ? "main" : o == Owner::Sim ? "sim" : o == Owner::Present ? "present" : o == Owner::Prewarm ? "prewarm" : "render"; }

// Bundle line written before a fast-fail so a worker CTD names its thread and the last audit site instead of a bare 0xC0000409.
void logFatal(std::string_view what) {
    const char* role = t_role == kUnregistered ? "other" : ownerName(static_cast<Owner>(t_role));
    char site[sizeof g_lastSite];          // bounded private copy: g_lastSite is written racily by other threads
    std::memcpy(site, g_lastSite, sizeof site);
    site[sizeof site - 1] = '\0';
    char line[256];
    std::snprintf(line, sizeof line, "[SIM_OVERLAP v1] FATAL %.*s thread=%s in_flight=%d last_site=%.95s", static_cast<int>(what.size()),
        what.data(), role, g_inFlight.load(std::memory_order_relaxed) ? 1 : 0, site);
    std::fprintf(stderr, "%s\n", line);
    std::fflush(stderr);
    if (g_fatalSink) g_fatalSink(line);               // stderr is NUL in normal play; the bundle (WriteFile) is the durable record
}
void onSigAbort(int) { logFatal("SIGABRT"); std::signal(SIGABRT, SIG_DFL); std::abort(); }

void faultInject() {
    switch (mc2::gate::get<"MC2_SIM_FAULT_INJECT">()) {
    case 1: throw std::runtime_error("fault-inject worker throw");
    case 2: mc2::platform::InjectInvalidParameterFault(); break;
    case 3: violation("fault-inject", "test-knob", true); break;
    default: break;
    }
}

// True when the calling thread may enter `domain`. Unregistered threads (job pool, tools) are not judged.
bool owns(Owner domain) {
    if (t_role == kUnregistered) return true;
    const Owner me = static_cast<Owner>(t_role);
    switch (domain) {
    case Owner::Main:   return me == Owner::Main;
    case Owner::Render: return (me == Owner::Render && g_renderThread.load(std::memory_order_acquire)) ||
                               (me == Owner::Main && !g_renderThread.load(std::memory_order_acquire));
    case Owner::Present: return me == Owner::Present || (me == Owner::Main && !g_presentThread.load(std::memory_order_acquire));
    case Owner::Sim:    return me == Owner::Sim || (me == Owner::Main && !g_inFlight.load(std::memory_order_acquire));
    case Owner::Prewarm: return me == Owner::Prewarm; // private decode only; no engine domain
    }
    return false;
}

void checkOwner(Owner domain, std::string_view site, bool hard) {
    if (owns(domain)) return;
    char kind[64];
    std::snprintf(kind, sizeof kind, "%s-thread-called-%s-api", ownerName(static_cast<Owner>(t_role)), ownerName(domain));
    violation(kind, site, hard);
}

} // namespace

std::atomic<bool> g_renderFence{false};
std::atomic<long> g_extractedTick{0};

namespace {
std::atomic<uint32_t> g_recHit[3], g_recMiss[3];
}
void noteDrawRecord(DrawRecordClass c, bool hit) {
    (hit ? g_recHit : g_recMiss)[static_cast<int>(c)].fetch_add(1, std::memory_order_relaxed);
}
void flushDrawRecordCounts(uint32_t frame) {
    uint32_t h[3], m[3];
    for (int i = 0; i < 3; ++i) { h[i] = g_recHit[i].exchange(0, std::memory_order_relaxed); m[i] = g_recMiss[i].exchange(0, std::memory_order_relaxed); }
    static const bool s_log = mc2::gate::get<"MC2_SIM_OVERLAP_AUDIT">() >= 2;
    if (s_log && (h[0] | h[1] | h[2] | m[0] | m[1] | m[2]))
        std::fprintf(stderr, "[DRAW_RECORD v1] frame=%u bldg_hit=%u bldg_fallback=%u tree_hit=%u tree_fallback=%u generic_hit=%u generic_fallback=%u\n",
                     frame, h[0], m[0], h[1], m[1], h[2], m[2]);
}

void fenceRead(std::string_view site) {
    if (t_role == static_cast<int>(Owner::Main)) violation("main-read-live-sim-inside-render-fence", site);
}

void guardThreadStack() { mc2::platform::GuardThreadStack(); }

void registerThread(Owner role) {
    t_role = static_cast<int>(role);
    guardThreadStack();
    t_onSimWorker = role == Owner::Sim;
    if (role == Owner::Render) g_renderThread.store(true, std::memory_order_release);
}
void assertOwner(Owner domain, std::string_view site) { checkOwner(domain, site, false); }
bool isOwner(Owner domain) { return owns(domain); }
void setRenderWorkerOwns(bool owns) { g_renderThread.store(owns, std::memory_order_release); }
void setPresentWorkerRegistered(bool registered) { g_presentThread.store(registered, std::memory_order_release); }
void requireOwner(Owner domain, std::string_view site) { checkOwner(domain, site, true); }

void installFatalHandlers(void (*fatalSink)(std::string_view)) {
    g_fatalSink = fatalSink;
    static std::once_flag once;
    std::call_once(once, [] {
        std::signal(SIGABRT, onSigAbort);
        mc2::platform::InstallInvalidParameterHandler([] { logFatal("invalid-parameter"); });
    });
}

void installHooks(const Hooks& hooks) { g_hooks = hooks; }
void extractRender() { if (g_hooks.extract) g_hooks.extract(); }
void beginFrameDraw() {
    if (mc2::warmup::warming()) return;   // a warm-up frame banks no tick and starts no worker job: the sim has not started
    if (g_hooks.kick) g_hooks.kick();   // runOnWorker armed the fence: a tick that already finished still holds it
    jitterSleep();
}
void joinTail() { if (g_hooks.join) g_hooks.join(); }
bool drawKickEarly() { return !(g_hooks.drawReadsLiveSim && g_hooks.drawReadsLiveSim()); }

void runOnWorker(std::function<void()> job) {
    {
        std::lock_guard<std::mutex> lk(g_worker.m);
        if (!g_worker.started) { g_worker.started = true; startWorker(); }
        g_worker.job = std::move(job);
        g_worker.posted = true;
        g_inFlight.store(true, std::memory_order_release);
        // Armed before the worker can run and held until waitWorker, so the audit does not depend on the tick's speed.
        if (mc2::gate::get<"MC2_SIM_OVERLAP_AUDIT">() >= 2) g_renderFence.store(true, std::memory_order_release);
    }
    g_worker.cv.notify_all();
}

static std::atomic<void (*)()> g_waitPump{nullptr};
void setWaitPump(void (*pump)()) { g_waitPump.store(pump, std::memory_order_relaxed); }
void waitWorker() {
    g_renderFence.store(false, std::memory_order_release);
    if (g_inFlight.load(std::memory_order_acquire)) {
        // The sim join runs every frame on the window thread: a long tick must not read as "not responding" to Windows.
        std::unique_lock<std::mutex> lk(g_worker.m);
        const auto done = [] { return !g_inFlight.load(std::memory_order_acquire); };
        while (!g_worker.cv.wait_for(lk, std::chrono::milliseconds(25), done)) {
            if (const auto pump = g_waitPump.load(std::memory_order_relaxed)) {
                lk.unlock();
                pump();
                lk.lock();
            }
        }
    }
}

void shutdownWorker() {
    waitWorker();
    {
        std::lock_guard<std::mutex> lk(g_worker.m);
        if (!g_worker.started) return;
        g_worker.quit = true;
    }
    g_worker.cv.notify_all();
    mc2::platform::JoinThread(g_worker.thread);
    g_worker.thread = nullptr;
    std::lock_guard<std::mutex> lk(g_worker.m);
    g_worker.started = false;
    g_worker.quit = false;
}

bool jobInFlight() { return g_inFlight.load(std::memory_order_acquire); }
bool onSimWorker() { return t_onSimWorker; }
uint32_t simulationFrame(uint32_t serialFrame) { return t_onSimWorker ? t_simFrame : serialFrame; }
void setSimulationFrame(uint32_t frame) { t_simFrame = frame; }

void assertSimQuiescent(std::string_view site) {
    if (g_inFlight.load(std::memory_order_acquire) && !t_onSimWorker) violation("render-read-while-tick-in-flight", site);
    // The fence (audit >= 2) holds from the kick to the join even after the tick finished, so a site is flagged every frame, not by luck.
    else if (t_role == static_cast<int>(Owner::Main) && g_renderFence.load(std::memory_order_relaxed)) violation("main-read-live-sim-inside-render-fence", site);
}

} // namespace mc2::overlap

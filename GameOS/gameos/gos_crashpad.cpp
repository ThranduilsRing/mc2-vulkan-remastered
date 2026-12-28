#include "gos_crashpad.h"
#include "gameos.hpp"
#include "gos_render.h"
#include "hung_watch.h"
#include "diagnostic_trace.h"
#include "mc2fmt.h"
#include <SDL3/SDL.h>
#include <atomic>
#include <cstdint>
#include <format>
#include <iterator>
#include <sentry.h>
#include <filesystem>
#include <string>
#include <cstdio>
#include <cstring>
#include <chrono>
#include "Platform/CrashpadHost.hpp"

namespace {
bool g_active = false;
bool g_tried = false;
std::string g_db;  // <exe_dir>/crashes/crashpad

}  // namespace

bool crashpad_start()
{
    if (g_tried) return g_active;
    g_tried = true;
    try {
        const std::filesystem::path dir = mc2::platform::CrashpadExecutableDir();
        if (dir.empty()) return false;
        const auto handler = dir / mc2::platform::CrashpadHandlerName();
        std::error_code ec;
        if (!std::filesystem::exists(handler, ec)) return false;  // no handler shipped: the legacy writer stays in charge
#ifdef _WIN32
        const auto db = dir / "crashes" / "crashpad";
#else
        char userDir[1024];
        if (!gos_GetUserDataDirectory(userDir)) return false;
        const auto db = std::filesystem::path(userDir) / "crashes" / "crashpad";
#endif
        std::filesystem::create_directories(db, ec);
        g_db = db.string();

        sentry_options_t* o = sentry_options_new();
        if (!o) return false;
        // No DSN and the null transport: nothing is ever sent. Crashpad is also given an empty upload URL.
        sentry_options_set_dsn(o, nullptr);   // sentry_options_new takes SENTRY_DSN from the environment
        sentry_options_set_auto_session_tracking(o, 0);
        sentry_options_set_system_crash_reporter_enabled(o, 1);  // keep WER/OS reporting as before
        mc2::platform::ConfigureCrashpad(o, handler, db);

        g_active = sentry_init(o) == 0;
    } catch (...) {
        g_active = false;
    }
    if (g_active)
        std::fprintf(stderr, "[CRASH] crashpad handler started, database=%s\n", g_db.c_str());
    else
        std::fprintf(stderr, "[CRASH] crashpad handler NOT started, legacy dump writer stays active\n");
    return g_active;
}

bool crashpad_active() { return g_active; }

const char* crashpad_db_dir() { return g_db.c_str(); }

bool crashpad_newest_dump(char* out, size_t cap)
{
    if (!g_active || !out || cap == 0) return false;
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::file_time_type best{};
    std::string bestPath;
    for (const char* sub : { "pending", "completed" }) {
        for (fs::directory_iterator it(fs::path(g_db) / sub, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path().extension() != ".dmp") continue;
            const auto t = it->last_write_time(ec);
            if (ec) { ec.clear(); continue; }
            if (bestPath.empty() || t > best) { best = t; bestPath = it->path().string(); }
        }
        ec.clear();
    }
    if (bestPath.empty() || bestPath.size() >= cap) return false;
    if (fs::file_time_type::clock::now() - best > std::chrono::seconds(60)) return false;  // a dump from an earlier run
    std::memcpy(out, bestPath.c_str(), bestPath.size() + 1);
    return true;
}

// Main-phase diagnostics are shared by the game and editor crash paths.
extern std::atomic<uint32_t> g_mc2FrameCounter;

namespace graphics {
static std::atomic<const char*> s_mainPhase{"start"};
static std::atomic<std::uint64_t> s_mainPhaseSinceMs{0};
static std::atomic<const char*> s_loadingPhase{nullptr};
static std::atomic<std::uint64_t> s_loadingPhaseSinceMs{0};
struct PhaseMark {
    std::atomic<uint64_t> sequence{0};
    std::atomic<const char*> phase{nullptr};
    std::atomic<uint64_t> ms{0};
    std::atomic<uint32_t> frame{0};
};
static PhaseMark s_phaseHistory[64];
static std::atomic<uint64_t> s_phaseSerial{0};
static mc2::hung::PhaseClock s_phaseClock;   // main thread only
static double phase_now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void main_phase(std::string_view literal) {   // literals only: NUL-terminated, static
    s_mainPhase.store(literal.data(), std::memory_order_relaxed);
    s_mainPhaseSinceMs.store(SDL_GetTicks(), std::memory_order_relaxed);
    const auto serial = s_phaseSerial.load(std::memory_order_relaxed);
    auto& mark = s_phaseHistory[serial % 64];
    mark.sequence.store(serial * 2 + 1);
    mark.phase.store(literal.data());
    mark.ms.store(SDL_GetTicks());
    mark.frame.store(g_mc2FrameCounter.load(std::memory_order_relaxed));
    mark.sequence.store(serial * 2 + 2);
    s_phaseSerial.store(serial + 1, std::memory_order_release);
    s_phaseClock.enter(literal, phase_now_ms());
}
// Separate from the log ring: a verbose load cannot evict the phase that stopped advancing.
void write_main_phase_history(void* fileHandle)
{
    const auto end = s_phaseSerial.load(std::memory_order_acquire);
    for (auto serial = end > 64 ? end - 64 : 0; serial < end; ++serial) {
        auto& mark = s_phaseHistory[serial % 64];
        const auto sequence = mark.sequence.load();
        if (sequence != serial * 2 + 2) continue;
        char line[192];
        const int n = mc2::fmt::to_buf(line, "[FRAME_PHASE v1] seq={} ms={} frame={} phase={}\n", serial,
            mark.ms.load(), mark.frame.load(),
            mc2::fmt::safe(mark.phase.load()));
        if (sequence != mark.sequence.load()) continue;
        if (n > 0) mc2::platform::WriteCrashPhaseLine(fileHandle, line, n);
    }
}
void end_frame_phases(uint64_t frameMs, uint32_t frame, bool asyncPresent, bool parked)
{
    s_phaseClock.charge(phase_now_ms());
    // MC2_DIAG_TAGS=HITCH lowers the bar to 25 ms so a mission-start frame 3x its neighbours names its phases too.
    const uint64_t slowMs = mc2_diag::tagRequested("HITCH") ? 25 : mc2::hung::PhaseClock::kSlowFrameMs;
    if (frameMs >= slowMs) {
        std::string data = std::format("{{\"frame_ms\":{},\"present\":\"{}\",\"parked\":{},\"phases\":{{", frameMs, asyncPresent ? "async" : "inline",
                                       parked ? "true" : "false");
        for (int i = 0; i < s_phaseClock.count; ++i)
            std::format_to(std::back_inserter(data), "{}\"{}\":{:.1f}", i ? "," : "", s_phaseClock.names[i], s_phaseClock.ms[i]);
        data += "}}";
        mc2::fmt::print_out("[SLOW_FRAME v1] frame={} {}\n", frame, data);   // stdout too: harness logs see it when the trace is off
        if (mc2_diag::enabled()) mc2_diag::writeEvent("SLOW_FRAME", 1, frame, data.c_str());
    }
    s_phaseClock.clear();
}

const char* current_main_phase() { return s_mainPhase.load(std::memory_order_relaxed); }
void note_loading_phase(const char* literal) {
    s_loadingPhase.store(literal, std::memory_order_relaxed);
    s_loadingPhaseSinceMs.store(SDL_GetTicks(), std::memory_order_relaxed);
}
const char* current_loading_phase() { return s_loadingPhase.load(std::memory_order_relaxed); }
std::uint64_t current_main_phase_ms() {
    const Uint64 since = s_mainPhaseSinceMs.load(std::memory_order_relaxed);
    return since ? SDL_GetTicks() - since : 0;
}
std::uint64_t current_loading_phase_ms() {
    const Uint64 since = s_loadingPhaseSinceMs.load(std::memory_order_relaxed);
    return since ? SDL_GetTicks() - since : 0;
}
} // namespace graphics

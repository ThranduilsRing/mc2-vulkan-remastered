#include "gos_render.h"
#include "hung_watch.h"
#include "diagnostic_trace.h"
#include "mc2fmt.h"
#include <SDL3/SDL.h>
#include <atomic>
#include <chrono>
#include <format>
#include <iterator>
#include <string>
#ifdef PLATFORM_WINDOWS
#include <windows.h>
#endif

extern std::atomic<uint32_t> g_mc2FrameCounter;

namespace graphics {
static std::atomic<const char*> s_mainPhase{"start"};
struct PhaseMark {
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
    const auto serial = s_phaseSerial.load(std::memory_order_relaxed);
    auto& mark = s_phaseHistory[serial % 64];
    mark.phase.store(literal.data(), std::memory_order_relaxed);
    mark.ms.store(SDL_GetTicks(), std::memory_order_relaxed);
    mark.frame.store(g_mc2FrameCounter.load(std::memory_order_relaxed), std::memory_order_relaxed);
    s_phaseSerial.store(serial + 1, std::memory_order_release);
    s_phaseClock.enter(literal, phase_now_ms());
}
// Separate from the log ring: a verbose load cannot evict the phase that stopped advancing.
void write_main_phase_history(void* fileHandle)
{
#ifdef PLATFORM_WINDOWS
    const auto end = s_phaseSerial.load(std::memory_order_acquire);
    for (auto serial = end > 64 ? end - 64 : 0; serial < end; ++serial) {
        auto& mark = s_phaseHistory[serial % 64];
        char line[192];
        const int n = mc2::fmt::to_buf(line, "[FRAME_PHASE v1] seq={} ms={} frame={} phase={}\n", serial,
            mark.ms.load(std::memory_order_relaxed), mark.frame.load(std::memory_order_relaxed),
            mc2::fmt::safe(mark.phase.load(std::memory_order_relaxed)));
        DWORD wrote = 0;
        if (n > 0) WriteFile(static_cast<HANDLE>(fileHandle), line, static_cast<DWORD>(n), &wrote, nullptr);
    }
#else
    (void)fileHandle;
#endif
}
void end_frame_phases(uint64_t frameMs, uint32_t frame, bool asyncPresent, bool parked)
{
    s_phaseClock.charge(phase_now_ms());
    if (frameMs >= mc2::hung::PhaseClock::kSlowFrameMs) {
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
} // namespace graphics

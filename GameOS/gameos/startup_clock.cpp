#include "startup_clock.h"
#include "mc2fmt.h"
#include "gos_smoke.h"
#include <string>

// Startup phase timing. Anchor at the top of main(). Cheap printfs --
// total cost is microseconds, but the signal for triage is high.
Uint64 g_startup_t0 = 0;
double startup_elapsed() {
    const Uint64 now = SDL_GetPerformanceCounter();
    const double freq = static_cast<double>(SDL_GetPerformanceFrequency());
    return static_cast<double>((now - g_startup_t0)) / freq;
}
void startup_phase(std::string_view name) {
    static double firstAudio = -1.0;
    const double elapsed = startup_elapsed();
    if (name == "first_audio_queued") {
        if (firstAudio >= 0.0) return;
        firstAudio = elapsed;
    }
    const std::string nameZ(name);   // printf / emitTiming take a NUL-terminated string
    mc2::fmt::print_out("[TIME] t={:6.2f}s  phase={}\n", elapsed, nameZ.c_str());
    if (name == "first_frame_presented")
        mc2::fmt::print_out("[STARTUP] first_present_s={:.3f} first_audio_queued_s={:.3f}\n", elapsed, firstAudio);
    if (SmokeMode::state().enabled) {
        // Emit canonical smoke-line for the same milestone.
        SmokeMode::emitTiming(nameZ.c_str());
    }
}

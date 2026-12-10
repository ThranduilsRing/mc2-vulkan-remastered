#pragma once
// Mission-start warm-up: the first frames after a mission loads pay one-time GPU/driver costs (first command-buffer begins, first
// pipeline and BLAS uses, first-touch descriptors). They are rendered behind the loading screen with the sim paused, so the
// player's first visible frame is already a steady one.
// WHY frames and not synthetic work: the cost lives in the real draw of the real start view; nothing else touches the same paths.
// The sim never runs (no logic pass, no kick, no tick, no turn advance) and the presentation-side extract that the warm frames run
// drains no queue and steps no effect (render_view.cpp), so determinism and the replay digest are unchanged. The frame counter keeps
// counting, as it does for every loading-screen present: nothing the sim reads derives from it (the SIMID chain is keyed by turn).
#include <algorithm>
#include <cstdint>

namespace mc2::warmup {

// Off: no mission loaded. Warming: frames behind the loading screen. Done: this mission's view has been drawn once, so the extract and
// the camera draw the world from here on even while the tick counter is still below its first real turn (never an unrendered frame).
enum class State : int { Off, Warming, Done };

inline State g_state = State::Off;
inline void (*g_overlay)() = nullptr;   // the loading screen's own draw, painted over each warm frame; null once the warm-up ends
inline int g_frames = 0;
inline double g_minMs = 1e30, g_lastMs = 0.0;
inline std::uint64_t g_t0 = 0;
inline bool g_skipLoadFrame = false;    // the frame that armed the warm-up is the load frame: its time is the whole load, not a warm frame

// The warm frames draw the real start view (objects extracted, no tick), so they cost what a real frame costs.
// Floor: every frame-in-flight slot (3) has drawn the real view once, plus two to show it steady.
// Caps: about 12 frames or 1.5 s of wall time.
inline constexpr int kMinFrames = 5;
inline constexpr int kMaxFrames = 12;
inline constexpr double kMaxSeconds = 1.5;
inline constexpr double kMinFrameFloorMs = 0.5;   // a skipped (minimized) frame reads ~0 ms and must not make every real frame look slow

inline bool warming() { return g_state == State::Warming; }
// The world is extracted and drawn: always during warm-up and from then on; before it the first ticks have not run and the view is empty.
inline bool drawsWorld() { return g_state != State::Off; }

// A new load starts (or the mission ended): nothing of the previous warm-up survives.
inline void reset() { g_state = State::Off; g_overlay = nullptr; g_skipLoadFrame = false; }

// Arms the warm-up. Call after the one-time memory reservations, so the clock does not charge them to the warm frames.
inline void arm(void (*overlay)(), std::uint64_t nowTicks) {
    g_overlay = overlay;
    g_frames = 0;
    g_minMs = 1e30;
    g_lastMs = 0.0;
    g_t0 = nowTicks;
    g_skipLoadFrame = true;
    g_state = State::Warming;
}

// Called once per frame while warming, with that frame's wall time. True when the warm-up is over.
// Converged = the last two frames are both under 2x the best frame seen (steady within a factor of two).
// `drew` false = the window was minimized or hidden: nothing reached the GPU, so the frame warms nothing and is not counted (the wall cap still
// ends the warm-up, so a window kept minimized never holds the mission back).
inline bool frameDone(double frameMs, double elapsedSeconds, bool drew = true) {
    if (g_skipLoadFrame) { g_skipLoadFrame = false; return false; }   // the load frame itself is not a warm frame
    if (!drew) return elapsedSeconds >= kMaxSeconds;
    ++g_frames;
    g_minMs = std::min(g_minMs, std::clamp(frameMs, kMinFrameFloorMs, 1e30));
    const bool settled = g_frames >= kMinFrames && frameMs < 2.0 * g_minMs && g_lastMs < 2.0 * g_minMs;
    g_lastMs = frameMs;
    return settled || g_frames >= kMaxFrames || elapsedSeconds >= kMaxSeconds;
}

// Ends the warm-up: the overlay is dropped (the loading screen's own state is the logic's again) and the world stays drawn.
inline void finish() { g_state = State::Done; g_overlay = nullptr; }

}  // namespace mc2::warmup

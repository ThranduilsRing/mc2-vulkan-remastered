#pragma once
// Mission-start warm-up: the first frames after a mission loads pay one-time GPU/driver costs (first command-buffer begins, first
// pipeline and BLAS uses, first-touch descriptors). They are rendered behind the loading screen with the sim paused, so the
// player's first visible frame is already a steady one.
// WHY frames and not synthetic work: the cost lives in the real draw of the real start view; nothing else touches the same paths.
// The sim never runs (no logic pass, no tick, no turn advance) and the frame counter is put back afterwards, so determinism and the
// replay digest are unchanged.
#include <algorithm>
#include <cstdint>

namespace mc2::warmup {

enum class State : int { Off, Warming, Done };

inline State g_state = State::Off;
inline void (*g_overlay)() = nullptr;   // the loading screen's own draw, painted over each warm frame
inline std::uint32_t g_savedFrameCounter = 0;
inline int g_frames = 0;
inline double g_minMs = 1e30, g_lastMs = 0.0;
inline std::uint64_t g_t0 = 0;

// The warm frames draw the real start view (objects extracted, no tick), so they cost what a real frame costs.
// Floor: every frame-in-flight slot (3) has drawn the real view once, plus two to show it steady.
// Caps: about 12 frames or 1.5 s of wall time.
inline constexpr int kMinFrames = 5;
inline constexpr int kMaxFrames = 12;
inline constexpr double kMaxSeconds = 1.5;

inline bool warming() { return g_state == State::Warming; }

// Called once per warm frame with that frame's wall time. True when the warm-up is over.
// Converged = the last two frames are both under 2x the best frame seen (steady within a factor of two).
inline bool frameDone(double frameMs, double elapsedSeconds) {
    ++g_frames;
    g_minMs = std::min(g_minMs, frameMs);
    const bool settled = g_frames >= kMinFrames && frameMs < 2.0 * g_minMs && g_lastMs < 2.0 * g_minMs;
    g_lastMs = frameMs;
    return settled || g_frames >= kMaxFrames || elapsedSeconds >= kMaxSeconds;
}

}  // namespace mc2::warmup

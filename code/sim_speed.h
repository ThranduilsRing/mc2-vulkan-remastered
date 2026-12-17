#pragma once
#include <algorithm>
#include <atomic>

namespace mc2::sim {
inline float speedClamp(float speed) { return std::clamp(speed, 0.25f, 4.f); }
inline float speedEffective(float speed, bool multiplayer) { return multiplayer ? 1.f : speed; }
inline float speedSet(float current, float requested, bool multiplayer) {
    return multiplayer ? current : speedClamp(requested);
}
// ACCESS-15: the SlowSpeeds option (options.cfg, default FALSE) adds a 0.25x step below 0.5x. slow=false is the stock
// 0.5/1/2/4 ladder, unchanged.
inline float speedFloor(bool slow) { return slow ? 0.25f : 0.5f; }
inline float speedCycle(float speed, bool down, bool multiplayer, bool slow = false) {
    if (multiplayer) return speed;
    const float lo = speedFloor(slow);
    if (down) return speed > 2.f ? 2.f : speed > 1.f ? 1.f : speed > 0.5f ? 0.5f : speed > lo ? lo : 4.f;
    return speed < lo ? lo : speed < 0.5f ? 0.5f : speed < 1.f ? 1.f : speed < 2.f ? 2.f : speed < 4.f ? 4.f : lo;
}
// Keyboard stepping shares the button's steps, but stops at either end (no wrap).
inline float speedKeyStep(float speed, bool down, bool multiplayer, bool slow = false) {
    const bool atEnd = down ? speed <= speedFloor(slow) : speed >= 4.f;
    return atEnd ? speed : speedCycle(speed, down, multiplayer, slow);
}

// ACCESS-15: auto-pause when one of the player's pilots reports being under attack (AutoPauseUnderAttack, default
// FALSE). The sim only raises the latch; the mission interface takes it once per frame and pauses without the menu,
// so orders can still be given. Single-player only; never stacks on an existing pause.
inline std::atomic<bool>& autoPauseLatch() { static std::atomic<bool> latch{false}; return latch; }
inline void autoPauseRequest() { autoPauseLatch().store(true, std::memory_order_relaxed); }
inline bool autoPauseDue(bool requested, bool enabled, bool multiplayer, bool paused) {
    return requested && enabled && !multiplayer && !paused;
}
}

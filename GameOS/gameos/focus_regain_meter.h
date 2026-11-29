#pragma once
#include <algorithm>
#include <cstdint>

// WHAT: how long the game takes to come back after the window regains focus (alt-tab back): the first main-loop frame, the first
// frame the present worker put on screen, and the worst frame time in the settle window that follows.
// WHY: the owner sees a grey "not responding" window and slow recovery on alt-tab back; this is the one number that says where it goes.
// Pure (no SDL), so tests/unit drive it with synthetic clocks.
namespace mc2::focus {
struct RegainMeter {
    static constexpr std::uint64_t kSettleMs = 5000;     // worst-frame window after the gain
    static constexpr std::uint64_t kGiveUpMs = 60000;    // report anyway when nothing presents for this long
    bool pending = false;
    std::uint64_t gainedMs = 0, awayMs = 0, lostMs = 0;
    std::int64_t regainMs = -1, firstPresentMs = -1;     // -1 = not seen
    std::uint64_t worstFrameMs = 0, frames = 0;

    void lost(std::uint64_t now) { lostMs = now; }
    void gained(std::uint64_t now) {
        *this = RegainMeter{.lostMs = lostMs};
        pending = true;
        gainedMs = now;
        awayMs = lostMs && now >= lostMs ? now - lostMs : 0;
    }
    // Main finished a frame at `now` that took `frameMs`; `lastPresentMs` is when the worker last presented (0 = never).
    // Returns true once, when the line is ready: the first present after the gain was seen and the settle window passed (or the give-up).
    bool frame(std::uint64_t now, std::uint64_t frameMs, std::uint64_t lastPresentMs) {
        if (!pending) return false;
        if (regainMs < 0) regainMs = static_cast<std::int64_t>(now - gainedMs);
        if (firstPresentMs < 0 && lastPresentMs >= gainedMs) firstPresentMs = static_cast<std::int64_t>(lastPresentMs - gainedMs);
        if (now - gainedMs <= kSettleMs) { worstFrameMs = std::max(worstFrameMs, frameMs); ++frames; }
        const bool settled = now - gainedMs > kSettleMs;
        if ((settled && firstPresentMs >= 0) || now - gainedMs > kGiveUpMs) { pending = false; return true; }
        return false;
    }
};
}

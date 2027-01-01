#pragma once
#include <algorithm>
#include <cstdint>
#include <string_view>

// WHAT: the HUNG v1 trace rows: edges of Windows' own "not responding" verdict (IsHungAppWindow) sampled by the hang watchdog, and how
// late the watchdog itself woke up.
// WHY: the owner's alt-tab "not responding" hangs left no MAIN_STALL row: our pump stamp is not what Windows measures, and in one session
// the watchdog thread itself did not run for ~47 s (process-wide freeze). Pure (no Win32/SDL) so tests/unit drive it with a fake clock.
namespace mc2::hung {
enum class Edge { None, Begin, End };
struct Watch {
    static constexpr std::uint64_t kPeriodMs = 500;    // the watchdog's sleep
    static constexpr std::uint64_t kLateRowMs = 2000;  // a MAIN_STALL row when the watchdog woke this much later than asked
    bool hung = false;
    std::uint64_t lastTickMs = 0, beganMs = 0, pfAtBegin = 0, pfAtTick = 0;
    // Per tick: `now` (ms), Windows' verdict, the process page-fault count. Fills the row fields; returns the edge.
    std::uint64_t lateMs = 0, hungMs = 0, pfDelta = 0;
    Edge step(std::uint64_t now, bool isHung, std::uint64_t pageFaults) {
        lateMs = lastTickMs && now - lastTickMs > kPeriodMs ? now - lastTickMs - kPeriodMs : 0;
        const std::uint64_t pfTick = lastTickMs ? pageFaults - pfAtTick : 0;
        lastTickMs = now;
        pfAtTick = pageFaults;
        if (isHung == hung) return Edge::None;
        hung = isHung;
        if (isHung) { beganMs = now; pfAtBegin = pageFaults; hungMs = 0; pfDelta = pfTick; return Edge::Begin; }
        hungMs = now - beganMs;            // end: how long Windows called it hung, and the faults taken meanwhile
        pfDelta = pageFaults - pfAtBegin;
        return Edge::End;
    }
    bool lateRow() const { return lateMs > kLateRowMs; }
};

// Hang dump verdict: the frame counter still for kFrameMs outside loading, once per stall. A load that stands inside one frame (a quick
// load) does not count: until 12-23 its 8 s were added to the 5 s of the save after it, and a slow PC got a hang dump of a game that ran
// on (merge-1223-121700). `lastLoadMs` comes from load checkpoints and held loads (LoadHold) only:
// a pumped wait on a sim worker or the GPU keeps the window answering but must not hide a hang (11-29 review).
struct HangClock {
    static constexpr std::uint64_t kFrameMs = 12000;
    std::uint32_t lastFrame = 0;
    std::uint64_t frameChangedMs = 0;
    bool dumped = false;
    bool step(std::uint64_t now, std::uint32_t frame, std::uint64_t lastLoadMs) {
        if (frame != lastFrame) { lastFrame = frame; frameChangedMs = now; dumped = false; return false; }
        if (frame == 0 || dumped || now - (std::max)(frameChangedMs, lastLoadMs) <= kFrameMs) return false;
        return dumped = true;
    }
};

// The load stamp HangClock reads: an open HangLoadScope holds the dump off for kCapMs since its last checkpoint, so a load
// that stops progressing still dumps. Otherwise the last load checkpoint, or the last sample that found a load held (not every
// scope ends with a checkpoint). `scope` names the newest scope opened (0 = none open), so a scope that opens right after another
// closed, between two samples, gets its own cap.
struct LoadHold {
    static constexpr std::uint64_t kCapMs = 60000;
    std::uint32_t open = 0;
    std::uint64_t openSinceMs = 0;
    std::uint64_t heldMs = 0;
    std::uint64_t stamp(std::uint64_t now, std::uint32_t scope, std::uint64_t lastPumpMs) {
        if (scope == 0) { open = 0; return (std::max)(lastPumpMs, heldMs); }
        if (open != scope) { open = scope; openSinceMs = now; }
        openSinceMs = (std::max)(openSinceMs, lastPumpMs);
        return now - openSinceMs < kCapMs ? heldMs = now : openSinceMs;
    }
};

// The scope id LoadHold.stamp takes (0 = no hold). Once the program is ending, the frame counter stands still for good: the teardown
// and the static destructors and driver unload after main returns run where no load scope can stay open, and a graphics driver may
// need more than kFrameMs there. The exit has ONE scope id that no load scope can equal and that wins over every open load, so the
// 60 s cap (LoadHold::kCapMs) runs once from the loop's end: a load scope opening or closing inside the exit cannot restart it, and a
// real hang in the exit still gets its dump.
constexpr std::uint32_t kExitScope = 0xFFFFFFFFu;
inline std::uint32_t holdScope(int openLoads, bool ending, std::uint32_t newestScope) {
    if (ending) return kExitScope;
    return openLoads > 0 ? (std::max)(newestScope, 1u) : 0u;
}

// SLOW_FRAME row: main-loop time per main_phase breadcrumb within one frame. Phases are string literals, compared by address.
struct PhaseClock {
    static constexpr std::uint64_t kSlowFrameMs = 500;
    static constexpr int kMax = 32;
    const char* current = nullptr;
    double sinceMs = 0;
    int count = 0;
    const char* names[kMax + 1]{};
    double ms[kMax + 1]{};
    void charge(double nowMs) {
        if (current) {
            static constexpr char otherName[] = "other";
            int i = 0;
            while (i < count && names[i] != current) ++i;
            if (i == count) {
                if (count < kMax) { names[count] = current; ms[count++] = 0; }
                else {
                    i = 0;
                    while (i < count && names[i] != otherName) ++i;
                    if (i == count) { names[count] = otherName; ms[count++] = 0; }
                }
            }
            ms[i] += nowMs - sinceMs;
        }
        sinceMs = nowMs;
    }
    void enter(std::string_view phase, double nowMs) { charge(nowMs); current = phase.data(); }   // a literal: compared by address
    void clear() { count = 0; }   // after charge(now) and reading names/ms at the frame end
};
}

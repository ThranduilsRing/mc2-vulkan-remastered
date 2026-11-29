#pragma once
#include <cstdint>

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
}

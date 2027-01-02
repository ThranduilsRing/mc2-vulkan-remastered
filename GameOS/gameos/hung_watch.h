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
    // Two ticks of a 0.5 s watch further apart than this mean the process was not running (sleep, suspend, a frozen box): the time
    // in between is no stall of ours, every deadline starts anew.
    static constexpr std::uint64_t kGapMs = 5000;
    static bool jumped(std::uint64_t prevMs, std::uint64_t nowMs) { return nowMs - prevMs > kGapMs; }
    std::uint32_t lastFrame = 0;
    std::uint64_t frameChangedMs = 0;
    bool dumped = false;
    bool ticked = false;
    std::uint64_t lastTickMs = 0;
    // A stopped debugger stands the game still as well; the clock restarts when it lets go.
    bool pausedAt(std::uint64_t now, bool debugger) const { return debugger || (ticked && jumped(lastTickMs, now)); }
    bool step(std::uint64_t now, std::uint32_t frame, std::uint64_t lastLoadMs, bool debugger = false) {
        const bool paused = pausedAt(now, debugger);
        ticked = true;
        lastTickMs = now;
        if (paused) { if (frame != lastFrame) dumped = false; lastFrame = frame; frameChangedMs = now; return false; }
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
    void restart(std::uint64_t now) { if (open) openSinceMs = now; }   // after a pause: an open load's allowance starts anew as well
    std::uint64_t stamp(std::uint64_t now, std::uint32_t scope, std::uint64_t lastPumpMs) {
        if (scope == 0) { open = 0; return (std::max)(lastPumpMs, heldMs); }
        if (open != scope) { open = scope; openSinceMs = now; }
        openSinceMs = (std::max)(openSinceMs, lastPumpMs);
        return now - openSinceMs < kCapMs ? heldMs = now : openSinceMs;
    }
};

// One tick of the verdict thread. The pause check, the load restart, the load stamp and the step share ONE `now`: a suspend between
// separate clock reads would restart the frame clock but leave the open load expired.
struct MainWatch {
    HangClock hang;
    LoadHold load;
    bool tick(std::uint64_t now, std::uint32_t frame, std::uint32_t scope, std::uint64_t lastPumpMs, bool debugger) {
        if (hang.pausedAt(now, debugger)) load.restart(now);
        return hang.step(now, frame, load.stamp(now, scope, lastPumpMs), debugger);
    }
};

// The program exit: the frame counter stands still for good once the loop is over, and the teardown, the static destructors and the
// driver unload after main returns may take more than kFrameMs. The ordinary watchdog gives no verdict once disarmed; a separate timer
// dumps after kMs if the process still lives, so a real hang in the exit is still reported.
struct ExitTimer {
    static constexpr std::uint64_t kMs = LoadHold::kCapMs;
    static bool due(std::uint64_t waitedMs) { return waitedMs >= kMs; }
    static bool ordinaryVerdict(bool disarmed, bool stepFired) { return stepFired && !disarmed; }
    // The waiting thread's own clock: a jump between two of its looks or an attached debugger starts the wait anew.
    std::uint64_t startMs = 0, lastMs = 0;
    bool due(std::uint64_t now, bool debugger) {
        if (debugger || HangClock::jumped(lastMs, now)) startMs = now;
        lastMs = now;
        return due(now - startMs);
    }
};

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

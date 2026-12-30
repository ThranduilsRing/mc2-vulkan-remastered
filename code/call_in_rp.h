#pragma once
// CALL-IN support page: the selected entry's cost is spent on select, refunded exactly once on cancel,
// and stays spent once placed. Pure selection bookkeeping so a unit test pins the RP flow.
#include <cstddef>
namespace mc2::callin {
constexpr int firstPageEnd(int count) { return (count + 1) / 2; }
inline void select(int& selected, int index) { selected = index; }
// Returns the refund (0 when nothing valid is selected) and clears the selection.
template<class CostOf>
inline long cancel(int& selected, std::size_t entryCount, CostOf costOf) {
    const long refund = (selected >= 0 && static_cast<std::size_t>(selected) < entryCount) ? costOf(static_cast<std::size_t>(selected)) : 0;
    selected = -1;
    return refund;
}
inline void placed(int& selected) { selected = -1; }
}
namespace mc2 {
// A purchase that is paid but not yet placed: the RP it cost, and the strike-count button it used (-1 = none).
struct PendingSupport {
    long points = 0;
    int strikeButton = -1;
};
}
namespace mc2 {
// A mission that names strike counts pays with them, not with RP (MechCommander 1). Index = support button.
struct StrikeCounts {
    struct Kind { const char* key; const char* label; int button; };
    static constexpr Kind kinds[] = {{"StrikesLarge", "LARGE", 0}, {"StrikesSmall", "SMALL", 1}, {"StrikesSensor", "SENSOR", 2}, {"StrikesCamera", "CAMERA", 4}};
    bool on = false;
    long left[8]{};
    // read(key, value) returns true when the mission names the key. None named: off, and the mission runs on RP.
    template<class Read> void load(Read read) {
        *this = {};
        for (const Kind& k : kinds) {
            long n = 0;
            if (read(k.key, n)) { on = true; left[k.button] = n > 0 ? n : 0; }
        }
    }
    template<class Write> void save(Write write) const {
        if (on) for (const Kind& k : kinds) write(k.key, left[k.button]);
    }
    bool shows(int button) const { return !on || button == 7 || label(button); }   // 7 = the stop button
    static const char* label(int button) {
        for (const Kind& k : kinds) if (k.button == button) return k.label;
        return nullptr;
    }
    bool affords(int button, long cost, long points) const { return on ? left[button] > 0 || button == 7 : cost <= points; }
};
// The purchase paid for and not yet placed. pressed[i] = stock button i is selected; page2Cost = the selected support-page entry's cost (0 = none).
// The adding flags stay set until the craft leaves; a craft already flying is placed and paid for, so it is not pending.
inline bool awaitsPlacement(bool addingFlags, bool craftInFlight) { return addingFlags && !craftInFlight; }
// A button greyed out (a full roster) loses its press: the purchase stays held while a placement is waiting, and goes with it.
inline void holdPressed(bool* held, const bool* pressed, int buttons, bool adding) {
    for (int i = 0; i < buttons; ++i) held[i] = adding && (held[i] || pressed[i]);
}
inline PendingSupport pendingSupport(bool adding, const StrikeCounts& strikes, const bool* pressed, const long* costs, int buttons, long page2Cost) {
    PendingSupport pending;
    if (!adding) return pending;
    for (int i = 0; i < buttons; ++i) {
        if (!pressed[i]) continue;
        if (strikes.on) pending.strikeButton = i;
        else pending.points += costs[i];
    }
    pending.points += page2Cost;
    return pending;
}
}

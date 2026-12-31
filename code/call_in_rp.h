#pragma once
#include <optional>
#include <string>
#include <string_view>
// CALL-IN support page: the selected entry awaits placement; its cost is refunded through ControlGui::paid (below).
namespace mc2::callin {
constexpr int firstPageEnd(int count) { return (count + 1) / 2; }
inline void select(int& selected, int index) { selected = index; }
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
// The purchase paid for and not yet placed is one PendingSupport record.
// The adding flags stay set until the craft leaves; a craft already flying is placed and paid for, so it is not pending.
inline bool awaitsPlacement(bool addingFlags, bool craftInFlight) { return addingFlags && !craftInFlight; }
// Cancel, STOP and a save read the record (ControlGui::paid, written where RP is charged): exactly what was paid, never the button states.
// The one place a purchase is recorded: both charge sites call it right after taking the RP or the strike.
inline void charge(PendingSupport& paid, long points, int strikeButton) { paid = {points, strikeButton}; }
// Dispatch: the craft is placed, its price stays spent.
inline void dispatched(PendingSupport& paid) { paid = {}; }
inline PendingSupport pendingSupport(const PendingSupport& paid, bool adding, bool craftInFlight) { return awaitsPlacement(adding, craftInFlight) ? paid : PendingSupport{}; }
inline PendingSupport takeRefund(PendingSupport& paid) { const PendingSupport refund = paid; paid = {}; return refund; }
}

namespace mc2 {
// What a mission script switched on ('1') or off ('0') per support button, for an in-mission save; '-' = the campaign's rule stands,
// "" = nothing was switched.
template <class Switches> std::string switchText(const Switches& switches) {
    std::string text;
    bool any = false;
    for (const std::optional<bool>& s : switches) { text += !s ? '-' : *s ? '1' : '0'; any |= s.has_value(); }
    return any ? text : std::string();
}
inline std::optional<bool> switchAt(std::string_view text, size_t i) {
    return i < text.size() && (text[i] == '0' || text[i] == '1') ? std::optional(text[i] == '1') : std::nullopt;
}
}

#pragma once
#include <unordered_map>

#include "unit_stance.h"

// Imported campaigns: an order past another team's shut gate finds no path. The decision is pure so a test can hold it.
struct GateOnPath {
    bool exists;     // the area's owner resolves to a gate object
    bool destroyed;
    bool ownTeam;    // the gate belongs to the ordered unit's team
};

// Index of the first gate of the closed-areas path that stops the unit, or -1 to leave the order alone.
// `pathFound` is the plain search (open areas only): a unit that finds its way is never touched.
inline long gateInTheWay(bool pathFound, const GateOnPath* gates, long count)
{
    if (pathFound)
        return -1;
    for (long i = 0; i < count; ++i)
        if (gates[i].exists && !gates[i].destroyed && !gates[i].ownTeam)
            return i;
    return -1;
}

// What the order does once a blocking gate is found. The player is told whenever a gate blocks (also a unit that already stands at the
// stopping distance). The order moves only when it may: an attack that holds position (no pursuit) stays what the player said, and a unit
// within `keep` of the gate has nowhere closer to go.
struct GateStop {
    bool notice;
    bool redirect;
};
inline GateStop gateStopPlan(long hit, bool isMove, bool pursue, float distance, float keep)
{
    if (hit < 0)
        return {false, false};
    return {true, (isMove || pursue) && distance > keep};
}

// Whether an attack order pursues once the unit's stance has been applied to it (tacordr.cpp does so when the order starts): a Defensive
// unit holds its ground whatever the order says, and FIRERANGE_CURRENT stays hold-position under every stance.
inline bool gateAttackPursues(mc2::stance::UnitStance stance, long range, bool pursue)
{
    return mc2::stance::apply(stance, {range, pursue}).pursue;
}

// The same gate is announced at most once per `gap` seconds; `last` < 0 means never.
inline bool gateNoticeDue(float now, float last, float gap)
{
    return last < 0.0f || now - last >= gap;
}

// Notice history of the running mission. Mission time running backwards (restart, an earlier save loaded, the next mission starts at 0)
// ends the history: watch IDs are reused there and the old times belong to another timeline.
struct GateNoticeHistory {
    std::unordered_map<long, float> last;
    float seen = -1.0f;

    bool due(long gateId, float now, float gap)
    {
        if (now < seen)
            last.clear();
        seen = now;
        auto it = last.try_emplace(gateId, -1.0f).first;
        if (!gateNoticeDue(now, it->second, gap))
            return false;
        it->second = now;
        return true;
    }
};

// One history for the process; every mission start and end empties it (no encounter needed to notice a new timeline).
inline GateNoticeHistory& gateNoticeHistory()
{
    static GateNoticeHistory history;
    return history;
}

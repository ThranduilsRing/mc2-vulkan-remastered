#pragma once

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

// The same gate is announced at most once per `gap` seconds; `last` < 0 means never.
inline bool gateNoticeDue(float now, float last, float gap)
{
    return last < 0.0f || now - last >= gap;
}

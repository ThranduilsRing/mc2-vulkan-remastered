// Remember game speed: the pure rules for seeding a mission's sim speed from the last speed the player chose.
//
// WHAT: seed precedence (env MC2_SIM_SPEED > remembered LastGameSpeed > 1.0, never in multiplayer) and the "player changed it" test.
// WHY: header-only so the unit test pins the precedence; code/mission_init.cpp seeds, code/missiongui_update.cpp records.
#pragma once

namespace mc2::sim {

// The speed to seed at mission start, or < 0 for "leave it to the normal seed" (env var or 1.0).
inline float rememberedSeed(bool envSet, bool remember, float last, bool net) {
    if (net || envSet || !remember) return -1.f;
    return last < 0.25f ? 0.25f : last > 4.f ? 4.f : last;
}

// True when the current speed is a new player choice worth saving.
inline bool shouldRecord(bool remember, bool net, float current, float seen, float last) {
    return remember && !net && current != seen && current != last;
}

// The speed this mission last saw (reset to the seeded value at mission start).
inline float g_speedSeen = -1.f;

}  // namespace mc2::sim

// mp_watch_hook.h -- 242: the pure part of the test-only MC2_MP_WATCH_HOOK (mission_update_test.cpp): its spec and its per-match
// state, so the unit tests can show that a spec which could never act is refused (the match stops) instead of passing quietly.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace mc2::mp_watch_hook {

inline constexpr std::uint32_t kPeers = 2;          // a network match is two PCs, slots 0 and 1 (net/lockstep.cpp)
inline constexpr std::uint64_t kEchoTicks = 60;     // both games print the next free watch number again this many steps after the act

struct Spec {
    std::uint32_t slot = 0;
    bool attack = false;       // false: point
    std::uint64_t tick = 300;
    long part = 0;             // 0: the first unnumbered enemy building or turret
};

// "<slot>:point|attack[:<tick>[:<part>]]" -> "" and out filled, or why the hook could never act. tickBudget = --ticks (0: none):
// the act and its echo must both fall inside the run.
inline std::string_view parse(std::string_view text, std::uint64_t tickBudget, Spec& out) {
    const std::string s(text);
    char mode[16] = {};
    unsigned slot = 0, tick = 300;
    long part = 0;
    if (std::sscanf(s.c_str(), "%u:%15[a-z]:%u:%ld", &slot, mode, &tick, &part) < 2) return "bad spec";
    const std::string_view m(mode);
    if (m != "point" && m != "attack") return "unknown mode";
    if (slot >= kPeers) return "slot is not in the match";
    if (part < 0) return "bad part id";
    if (tickBudget && tick + kEchoTicks >= tickBudget) return "tick past the end of the run";
    out = Spec{slot, m == "attack", tick, part};
    return {};
}

// A new match counts its steps from 0 again: the hook acts once per match, not once per process.
struct State {
    bool done = false;
    std::uint64_t echoTick = 0;
    std::uint64_t lastTick = 0;
    void observe(std::uint64_t tick) {
        if (tick < lastTick) { done = false; echoTick = 0; }
        lastTick = tick;
    }
};

}  // namespace mc2::mp_watch_hook

#pragma once
// The pause of a co-op match as a pure rule: who may pause, at which agreed step it holds, and when the stall clock stands still.
// Nothing here reads a game header; both PCs feed it the same asks at the same agreed steps and so hold the same state.
#include <cstdint>
#include <span>
#include <type_traits>

namespace mc2::net::pause {

// Per seat, so one player cannot hold the other for ever; going on costs nothing.
constexpr std::uint32_t pausesPerMission = 5;

struct State {
    bool paused = false;
    std::uint64_t sinceStep = 0;   // the agreed step the pause took effect at; 0 while playing
    std::uint8_t bySeat = 0;       // who paused; 0 while playing
    std::uint32_t left[2] = {pausesPerMission, pausesPerMission};
};

struct Ask {
    std::uint8_t seat;
    bool pause;   // true: pause, false: go on
};

// An ask counts at the agreed step it arrives in, never earlier. A refused or meaningless ask leaves every field unchanged.
constexpr State apply(State s, Ask ask, std::uint64_t agreedStep) {
    if (ask.seat > 1) return s;
    if (ask.pause) {
        if (s.paused || s.left[ask.seat] == 0) return s;
        s.paused = true;
        s.sinceStep = agreedStep;
        s.bySeat = ask.seat;
        --s.left[ask.seat];
    } else {
        if (!s.paused) return s;
        s.paused = false;
        s.sinceStep = 0;
        s.bySeat = 0;
    }
    return s;
}

// All asks that arrived in one agreed step: the first valid ask of each seat counts, seat 0 is applied before seat 1,
// so the order of arrival does not matter.
constexpr State applyStep(State s, std::span<const Ask> asks, std::uint64_t agreedStep) {
    for (std::uint8_t seat = 0; seat < 2; ++seat)
        for (const Ask& ask : asks)
            if (ask.seat == seat) { s = apply(s, ask, agreedStep); break; }
    return s;
}

constexpr bool stepRuns(const State& s) { return !s.paused; }

// Only a dead link during a pause counts toward the stall limit; a partner that still answers is not stalled.
constexpr bool stallClockRuns(const State& s, bool linkAlive) { return !s.paused || !linkAlive; }

// Fixed order for the state hash and a resume. The scalars go through copies because an archive takes mutable fields.
template<class Archive>
constexpr void fields(Archive& a, const State& s) {
    bool paused = s.paused;
    std::uint64_t sinceStep = s.sinceStep;
    std::uint8_t bySeat = s.bySeat;
    std::uint32_t left0 = s.left[0], left1 = s.left[1];
    a(paused, sinceStep, bySeat, left0, left1);
}

// Reading: the values land in the state.
template<class Archive>
constexpr void fields(Archive& a, State& s) {
    a(s.paused, s.sinceStep, s.bySeat, s.left[0], s.left[1]);
}

}  // namespace mc2::net::pause

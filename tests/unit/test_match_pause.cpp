#include "doctest.h"
#include "net/match_pause.h"
#include "save_archive.h"

#include <array>
#include <vector>

namespace {
using namespace mc2::net::pause;

constexpr bool same(const State& a, const State& b) {
    return a.paused == b.paused && a.sinceStep == b.sinceStep && a.bySeat == b.bySeat && a.left[0] == b.left[0] && a.left[1] == b.left[1];
}

constexpr State paused1 = apply(State{}, {1, true}, 100);
constexpr State resumed = apply(paused1, {0, false}, 400);
static_assert(paused1.paused && paused1.sinceStep == 100 && paused1.bySeat == 1);
static_assert(!resumed.paused && resumed.left[0] == pausesPerMission && resumed.left[1] == pausesPerMission - 1);

constexpr std::array<Ask, 2> ab{{{0, true}, {1, true}}};
constexpr std::array<Ask, 2> ba{{{1, true}, {0, true}}};
static_assert(same(applyStep(State{}, ab, 7), applyStep(State{}, ba, 7)));
constexpr std::array<Ask, 2> mixAb{{{0, true}, {1, false}}};
constexpr std::array<Ask, 2> mixBa{{{1, false}, {0, true}}};
static_assert(same(applyStep(State{}, mixAb, 7), applyStep(State{}, mixBa, 7)));

struct Recorder {
    std::vector<std::uint64_t> seen;
    template<class... T> void operator()(T&... v) { (seen.push_back(static_cast<std::uint64_t>(v)), ...); }
};
}

TEST_CASE("match pause: pause by seat 1, go on by seat 0") {
    CHECK(paused1.paused);
    CHECK(paused1.sinceStep == 100);
    CHECK(!stepRuns(paused1));
    CHECK(stepRuns(resumed));
    CHECK(resumed.left[0] == 5);
    CHECK(resumed.left[1] == 4);
}

TEST_CASE("match pause: the budget of a seat ends, the other seat keeps its own") {
    State s;
    for (std::uint32_t i = 0; i < pausesPerMission; ++i) {
        s = apply(s, {0, true}, 10 + i * 2);
        s = apply(s, {1, false}, 11 + i * 2);
    }
    CHECK(s.left[0] == 0);
    CHECK(!s.paused);
    const State refused = apply(s, {0, true}, 99);
    CHECK(same(refused, s));
    const State other = apply(s, {1, true}, 99);
    CHECK(other.paused);
    CHECK(other.left[1] == pausesPerMission - 1);
}

TEST_CASE("match pause: both ask in one step, either arrival order") {
    CHECK(same(applyStep(State{}, ab, 7), applyStep(State{}, ba, 7)));
    CHECK(applyStep(State{}, ab, 7).bySeat == 0);
    CHECK(!applyStep(State{}, mixAb, 7).paused);
}

TEST_CASE("match pause: meaningless asks change nothing") {
    CHECK(same(apply(State{}, {0, false}, 5), State{}));
    CHECK(same(apply(paused1, {0, true}, 200), paused1));
    CHECK(same(apply(State{}, {7, true}, 5), State{}));
    CHECK(same(apply(paused1, {7, false}, 5), paused1));
}

TEST_CASE("match pause: the stall clock stands still only for a live partner") {
    CHECK(stallClockRuns(State{}, true));
    CHECK(!stallClockRuns(paused1, true));
    CHECK(stallClockRuns(paused1, false));
}

TEST_CASE("match pause: fields visit the values in the written order") {
    Recorder rec;
    fields(rec, paused1);
    REQUIRE(rec.seen.size() == 5);
    CHECK(rec.seen[0] == 1);
    CHECK(rec.seen[1] == paused1.sinceStep);
    CHECK(rec.seen[2] == paused1.bySeat);
    CHECK(rec.seen[3] == paused1.left[0]);
    CHECK(rec.seen[4] == paused1.left[1]);

    mc2::save::Archive out;
    fields(out, paused1);
    REQUIRE(out.good());
    mc2::save::Archive in(out.bytes());
    State back;
    fields(in, back);
    CHECK(in.good());
    CHECK(same(back, paused1));
}

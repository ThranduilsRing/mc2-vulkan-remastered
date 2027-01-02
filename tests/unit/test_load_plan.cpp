// Load bar value: never falls, marks and inner counts, timed terrain phase, cold-shader hold, reset.
#include "doctest.h"
#include "../../GameOS/gameos/load_plan.h"
using namespace mc2::load;

static void markAll(Bar& b, std::size_t upTo) { for (std::size_t i = 0; i < upTo; ++i) b.mark(kPlan[i].name, 0); }

TEST_CASE("load plan: twelve marks run 0 to 1 and never fall") {
    Bar b; b.begin(0);
    double last = b.fraction(0);
    CHECK(last == 0);
    for (const auto& p : kPlan) {
        for (double in : {0.0, 0.5, 1.0}) { b.inner(in); const double f = b.fraction(0); CHECK(f >= last); last = f; }
        b.mark(p.name, 0);
        const double f = b.fraction(0); CHECK(f >= last); last = f;
    }
    CHECK(last == doctest::Approx(1.0));
}

TEST_CASE("load plan: unknown mark counted, out of order and out of range change nothing") {
    Bar b; b.begin(0);
    markAll(b, 5);
    const double at = b.fraction(0);
    b.mark("no_such_mark", 0); b.mark(kPlan[1].name, 0);
    CHECK(b.fraction(0) == at);
    CHECK(b.finish(0).unknownMarks == 1);
    b.inner(-3); CHECK(b.fraction(0) == at);
    b.inner(7);
    const double clamped = b.fraction(0);
    CHECK(clamped > at);
    b.mark(kPlan[5].name, 0);
    CHECK(b.fraction(0) == doctest::Approx(clamped));
}

TEST_CASE("load plan: terrain phase moves by time, stops at 90 percent of its weight, the next mark completes it") {
    Bar b; b.begin(0);
    markAll(b, kTimedPhase);
    const double start = b.fraction(0);
    const auto w = static_cast<std::uint64_t>(kPlan[kTimedPhase].weight);
    const double half = b.fraction(w / 2), capped = b.fraction(3 * w);
    CHECK(half > start);
    CHECK(capped > half);
    CHECK(b.fraction(100 * w) == capped);
    b.mark(kPlan[kTimedPhase].name, 3 * w);
    CHECK(b.fraction(3 * w) > capped);
}

TEST_CASE("load plan: cold shaders hold until the total is known, then max(families, done/total)") {
    Bar b; b.begin(0);
    markAll(b, kRenderPhase);
    const double start = b.fraction(0);
    b.shaders(40, 0);
    CHECK(b.fraction(0) == start);
    b.family(5);
    const double families = b.fraction(0);
    b.shaders(10, 130);
    CHECK(b.fraction(0) == families);
    b.shaders(130, 130);
    const double end = b.fraction(0);
    CHECK(end > families);
    b.shaders(999, 130);
    CHECK(b.fraction(0) == end);
    b.family(kRenderFamilies);
    CHECK(b.fraction(0) > end);
}

TEST_CASE("load plan: reset after a failed load starts again at 0; presented values set the stats") {
    Bar b; b.begin(0);
    markAll(b, 8);
    b.undrawn(); b.presented(b.pending(), 5);   // a frame whose layout drew no bar counts nothing
    b.presented(b.fraction(10), 10);
    b.mark(kPlan[8].name, 20);
    b.presented(b.fraction(60), 60);
    const BarStats s = b.finish(500);
    CHECK(s.presents == 2);
    CHECK(s.longestStillMs == 440);
    CHECK(s.largestJumpPct > 0);
    b.reset();
    CHECK_FALSE(b.active());
    b.begin(1000);
    CHECK(b.fraction(1000) == 0);
}

TEST_CASE("bar samples use their own windowed present result and completion time") {
    Bar b; b.begin(0);
    FrameBars f;
    // Frame A is parked, frame B fails its present, frame C is offscreen (never settles), frame D shows; A's late success lands after B.
    f.tagNext(0.1); const double a = f.takeNext();
    f.tagNext(0.2); const double bTag = f.takeNext();
    f.settleBarSample(bTag, false, 40);
    f.settleBarSample(a, true, 90);
    f.tagNext(0.3); const double d = f.takeNext();
    CHECK(f.takeNext() == -1);
    f.settleBarSample(d, true, 120);
    f.settleBarSample(-1, true, 130);
    f.drainInto(b);
    const BarStats s = b.finish(120);
    CHECK(s.presents == 2);
    CHECK(s.largestJumpPct == doctest::Approx(20.0));
    CHECK(s.longestStillMs == 90);
    // A late final success still counts once it is drained, and not twice.
    f.settleBarSample(0.5, true, 200);
    f.drainInto(b); f.drainInto(b);
    CHECK(b.finish(200).presents == 3);
    f.tagNext(0.9); f.reset();
    CHECK(f.takeNext() == -1);
}

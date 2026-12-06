#include "doctest.h"
#include "deferred_steps.h"
#include <vector>

using mc2::DeferredSteps;
using Result = DeferredSteps::Result;

TEST_CASE("deferred steps: sliced one at a time, Done on the last") {
    DeferredSteps d;
    std::vector<int> ran;
    auto run = [&](int i) { ran.push_back(i); return true; };
    CHECK(d.step(run) == Result::Idle);   // not armed
    d.arm(3);
    CHECK(d.pending());
    CHECK(d.step(run) == Result::Progress);
    CHECK(d.step(run) == Result::Progress);
    CHECK(d.step(run) == Result::Done);
    CHECK_FALSE(d.pending());
    CHECK(ran == std::vector<int>{0, 1, 2});
    CHECK(d.step(run) == Result::Idle);
}

TEST_CASE("deferred steps: finishAll from any point runs each step exactly once, in order") {
    for (int slicedFirst = 0; slicedFirst <= 7; ++slicedFirst) {   // skip the intro / enter a screen at every possible moment
        DeferredSteps d;
        std::vector<int> ran;
        auto run = [&](int i) { ran.push_back(i); return true; };
        d.arm(7);
        for (int i = 0; i < slicedFirst; ++i) d.step(run);
        const Result r = d.finishAll(run);
        CHECK(r == (slicedFirst >= 7 ? Result::Idle : Result::Done));
        CHECK_FALSE(d.pending());
        CHECK(ran == std::vector<int>{0, 1, 2, 3, 4, 5, 6});
        CHECK(d.finishAll(run) == Result::Idle);   // already built: a no-op
        CHECK(ran.size() == 7);
    }
}

TEST_CASE("deferred steps: a failing step stops the build and is reported once") {
    DeferredSteps d;
    int calls = 0;
    auto run = [&](int i) { ++calls; return i != 2; };
    d.arm(7);
    CHECK(d.finishAll(run) == Result::Failed);
    CHECK(calls == 3);
    CHECK_FALSE(d.pending());
    CHECK(d.finishAll(run) == Result::Idle);
}

TEST_CASE("deferred steps: a step that asks for the result does not recurse") {
    DeferredSteps d;
    int calls = 0;
    d.arm(2);
    auto run = [&](int) { ++calls; CHECK(d.finishAll([](int) { return true; }) == Result::Idle); return true; };
    CHECK(d.finishAll(run) == Result::Done);
    CHECK(calls == 2);
}

TEST_CASE("deferred steps: cancel drops what is pending") {
    DeferredSteps d;
    d.arm(4);
    d.cancel();
    CHECK_FALSE(d.pending());
    CHECK(d.finishAll([](int) { return true; }) == Result::Idle);
}

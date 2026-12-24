// The performance readout: 0.5 s rolling averages and the text line (GameOS/gameos/perf_readout.h).
#include "doctest.h"
#include "../../GameOS/gameos/perf_readout.h"
#include <string>

namespace pr = mc2::perfreadout;

TEST_CASE("perf readout/averages over a 0.5 s window and publishes once") {
    pr::Averager a;
    for (int i = 0; i < 31; ++i) CHECK_FALSE(a.add(16.0, 10.0, 4.0));   // 496 ms: still filling
    CHECK(a.add(16.0, 10.0, 4.0));                                       // 512 ms: the window closes
    pr::Averager b;
    bool done = false;
    for (int i = 0; i < 60 && !done; ++i) done = b.add(10.0, 6.0, 2.0);   // 50 frames of 10 ms
    CHECK(done);
    CHECK(b.fps == doctest::Approx(100.0));
    CHECK(b.cpuMs == doctest::Approx(6.0));
    CHECK(b.gpuMs == doctest::Approx(2.0));
}

TEST_CASE("perf readout/text format per mode, GPU unknown shows --") {
    pr::Averager a;
    a.hasSample = true; a.fps = 143.6; a.cpuMs = 6.94; a.gpuMs = 3.14;
    CHECK(pr::formatLine(pr::Off, a).empty());
    CHECK(pr::formatLine(pr::Fps, a) == "144 FPS");
    CHECK(pr::formatLine(pr::FpsMs, a) == "144 FPS  6.9 ms CPU  3.1 ms GPU");
    a.gpuMs = -1;
    CHECK(pr::formatLine(pr::FpsMs, a) == "144 FPS  6.9 ms CPU  -- ms GPU");
    a.cpuIsWholeFrame = true;
    CHECK(pr::formatLine(pr::FpsMs, a) == "144 FPS  6.9 ms frame  -- ms GPU");
    pr::Averager none;
    CHECK(pr::formatLine(pr::Fps, none).empty());   // no window completed yet
}

TEST_CASE("perf readout/Off draws nothing and the setter clamps and resets") {
    pr::setMode(pr::Off);
    for (int i = 0; i < 100; ++i) pr::frameTick(10.0, 5.0, 1.0);
    CHECK(std::string(pr::text()).empty());
    pr::setMode(7);
    CHECK(pr::mode() == pr::FpsMs);
    for (int i = 0; i < 60; ++i) pr::frameTick(10.0, 5.0, 1.0);
    CHECK(std::string(pr::text()) == "100 FPS  5.0 ms CPU  1.0 ms GPU");
    pr::setMode(pr::Off);
    CHECK(std::string(pr::text()).empty());
}

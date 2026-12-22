#include "../../GameOS/include/steady_ticks.h"
#include "doctest.h"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
#include "timing_math.h"
#include "utils/timing.h"
#include "Platform/Clock.hpp"

namespace {
namespace tmath = timing_math;

TEST_CASE("timing_math_harness/ticks_freq_zero_is_identity") {

    CHECK((tmath::ticks_to_ms(0, 0) == 0));
    CHECK((tmath::ticks_to_ms(1234, 0) == 1234));
    return;
}

TEST_CASE("timing_math_harness/ticks_windows_formula") {

    CHECK((tmath::ticks_to_ms(10000000ull, 10000000ull) == 1000));

    CHECK((tmath::ticks_to_ms(5000000ull, 10000000ull) == 500));

    CHECK((tmath::ticks_to_ms(3, 1000000ull) == 0));
    CHECK((tmath::ticks_to_ms(1500, 1000ull) == 1500));
    return;
}

TEST_CASE("timing_math_harness/ticks_no_overflow_large") {

    const uint64_t freq = 10000000ull;
    const uint64_t ticks = 36000ull * freq;
    CHECK((tmath::ticks_to_ms(ticks, freq) == 36000000ull));
    return;
}

TEST_CASE("timing_math_harness/presentation_retains_submillisecond_frames") {
    CHECK(tmath::ticks_to_ms_fractional(3, 1000000) == doctest::Approx(0.003));
    CHECK(tmath::ticks_to_ms_fractional(166667, 10000000) == doctest::Approx(16.6667));
    CHECK(tmath::ticks_to_ms_fractional(17, 0) == 17.0);
    // The camera integrates this per-frame time. Integer ms lost 4% at 240 Hz.
    double elapsedMs = 0.0;
    for (int i = 0; i < 240; ++i)
        elapsedMs += tmath::ticks_to_ms_fractional(12500, 3000000);
    CHECK(elapsedMs == doctest::Approx(1000.0));
}

TEST_CASE("timing_math_harness/clamp_first_call_seeds") {

    CHECK((tmath::advance_elapsed_clamp(-1.0, 42.0, 1.0) == 42.0));
    CHECK((tmath::advance_elapsed_clamp(-1.0, 42.0, 0.0) == 42.0));
    return;
}

TEST_CASE("timing_math_harness/clamp_small_gap_passes_through") {

    CHECK((tmath::advance_elapsed_clamp(10.0, 10.5, 1.0) == 10.5));
    return;
}

TEST_CASE("timing_math_harness/clamp_large_gap_caps_catchup") {

    CHECK((tmath::advance_elapsed_clamp(10.0, 15.0, 1.0) == 11.0));
    return;
}

TEST_CASE("timing_math_harness/clamp_disabled_when_maxdelta_nonpositive") {

    CHECK((tmath::advance_elapsed_clamp(10.0, 999.0, 0.0) == 999.0));
    CHECK((tmath::advance_elapsed_clamp(10.0, 999.0, -1.0) == 999.0));
    return;
}

TEST_CASE("timing_math_harness/clamp_monotonic_never_backward") {

    double prev = -1.0;
    const double maxDelta = 1.0;
    const double samples[] = {100.0, 100.5, 108.0 , 108.2, 120.0};
    double last = -1e9;
    for (double now : samples) {
        prev = tmath::advance_elapsed_clamp(prev, now, maxDelta);
        CHECK((prev >= last));
        CHECK((prev <= now + 1e-9));
        last = prev;
    }

    CHECK((last < 120.0));
    return;
}

TEST_CASE("timing_math_harness/demo_intentional_fail" * doctest::should_fail()) {
    CHECK((tmath::ticks_to_ms(10000000ull, 10000000ull) == 9999));
    return;
}

}

TEST_CASE("steady_ticks/milliseconds_monotonic_and_legacy_wrap") {
    using namespace std::chrono;
    const steady_clock::time_point epoch{};
    const auto beforeWrap = epoch + milliseconds(0xffffffffull);
    const auto afterWrap = beforeWrap + milliseconds(2);
    CHECK(mc2::time::ticks64(beforeWrap) == 0xffffffffull);
    CHECK(mc2::time::ticks64(afterWrap) == 0x100000001ull);
    CHECK(mc2::time::ticks32(afterWrap) == 1u);
    CHECK(std::uint32_t(mc2::time::ticks32(afterWrap) - mc2::time::ticks32(beforeWrap)) == 2u);
    const auto start = mc2::time::ticks64();
    CHECK(mc2::time::ticks64() >= start);
}

// GameOS/gameos/utils/timing.cpp on the real platform counter.
TEST_CASE("timing/ticks2ms gives whole milliseconds and a second init changes nothing") {
    timing::init();
    const std::uint64_t second = mc2::platform::CounterFrequency();
    REQUIRE(second >= 1000);
    CHECK(timing::ticks2ms(0) == 0);
    CHECK(timing::ticks2ms(second / 1000 - 1) == 0);
    CHECK(timing::ticks2ms(second) == 1000);
    CHECK(timing::ticks2ms(3 * second) == 3000);

    timing::init();
    CHECK(timing::ticks2ms(second) == 1000);
}

TEST_CASE("timing/tick count never goes backwards") {
    const std::uint64_t first = timing::gettickcount();
    CHECK(timing::gettickcount() >= first);
}

TEST_CASE("timing/wall time is the system clock in milliseconds since 1970") {
    using namespace std::chrono;
    const auto systemMs = [] {
        return static_cast<std::uint64_t>(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
    };
    const std::uint64_t before = systemMs();
    const std::uint64_t wall = timing::get_wall_time_ms();
    CHECK(wall >= before);
    CHECK(wall <= systemMs());
}

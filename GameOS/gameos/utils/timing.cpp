#include "timing.h"

#include "Platform/Clock.hpp"
#include "timing_math.h"

#include <cassert>
#include <chrono>

namespace {
std::uint64_t ticksPerSecond = 0;
}

namespace timing {

void init()
{
    ticksPerSecond = mc2::platform::CounterFrequency();
}

void sleep(unsigned int nanoseconds)
{
    mc2::platform::SleepNanoseconds(nanoseconds);
}

std::uint64_t gettickcount()
{
    return mc2::platform::Counter();
}

std::uint64_t ticks2ms(std::uint64_t ticks)
{
    assert(ticksPerSecond != 0);
    return timing_math::ticks_to_ms(ticks, ticksPerSecond);
}

std::uint64_t get_wall_time_ms()
{
    const auto sinceEpoch = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(sinceEpoch).count());
}

}  // namespace timing

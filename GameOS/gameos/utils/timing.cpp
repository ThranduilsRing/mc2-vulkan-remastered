#include "timing.h"
#include "Platform/Clock.hpp"
#include "timing_math.h"

#include <cassert>
#include <chrono>
#include <cstdint>

namespace timing
{
namespace
{
std::uint64_t cached_frequency = 0;
}

void init()
{
    cached_frequency = mc2::platform::CounterFrequency();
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
    assert(cached_frequency != 0);
    return timing_math::ticks_to_ms(ticks, cached_frequency);
}

std::uint64_t get_wall_time_ms()
{
    const auto elapsed = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
}
}

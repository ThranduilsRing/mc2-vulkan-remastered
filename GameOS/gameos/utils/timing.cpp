#include "timing.h"
#include "timing_math.h"
#include "Platform/Clock.hpp"
#include <cassert>
#include <ctime>
namespace timing {
static uint64_t frequency = 0;
void init() { frequency = mc2::platform::CounterFrequency(); }
void sleep(unsigned int nanosec) { mc2::platform::SleepNanoseconds(nanosec); }
uint64_t gettickcount() { return mc2::platform::Counter(); }
uint64_t ticks2ms(uint64_t ticks) { assert(frequency); return timing_math::ticks_to_ms(ticks, frequency); }
uint64_t get_wall_time_ms() {
    timespec ts; timespec_get(&ts, TIME_UTC);
    return static_cast<uint64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}
}

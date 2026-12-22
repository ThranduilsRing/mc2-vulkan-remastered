#pragma once

#include <cstdint>

// The engine clock, on top of Platform/Clock.hpp.
namespace timing
{
void init();                                  // reads the tick frequency; call it before ticks2ms
void sleep(unsigned int nanoseconds);         // Windows rounds down to whole milliseconds
std::uint64_t gettickcount();                 // monotonic, in ticks of the performance counter
std::uint64_t ticks2ms(std::uint64_t ticks);  // whole milliseconds, rounded down
std::uint64_t get_wall_time_ms();             // milliseconds since 1970; jumps when the clock is set
}  // namespace timing

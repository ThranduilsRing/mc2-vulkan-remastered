#pragma once

#include <cstdint>

namespace timing {
void init();
void sleep(unsigned int nanoseconds);
std::uint64_t gettickcount();
std::uint64_t ticks2ms(std::uint64_t ticks);
std::uint64_t get_wall_time_ms();
}

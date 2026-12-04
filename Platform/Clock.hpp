#pragma once
#include <chrono>
#include <cstdint>
namespace mc2::platform {
std::uint64_t TicksMilliseconds();
std::uint64_t Counter();
std::uint64_t CounterFrequency();
void SleepNanoseconds(unsigned int nanoseconds);
void TimerResolution(bool enabled);
void SleepUntilPrecise(std::chrono::steady_clock::time_point due);
}

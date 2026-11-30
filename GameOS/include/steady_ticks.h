#pragma once

#include <chrono>
#include <cstdint>

namespace mc2::time {
// Monotonic milliseconds, preserving the legacy 32-bit wrap where requested.
inline std::uint64_t ticks64(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now())
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count());
}

inline std::uint32_t ticks32(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now())
{
    return static_cast<std::uint32_t>(ticks64(now));
}
}

#pragma once
// Test seam for a failing disk: File asks take() before each write it hands to the operating system. Only tests arm it.
#include <atomic>
#include <cstddef>

namespace mc2::write_fault {

namespace detail {
inline std::atomic<bool> armed{false};
inline std::atomic<long long> remaining{0};
}

// The next writes succeed until `bytes` have been committed; a write that would cross the budget fails and commits nothing,
// and so does every write after it until clear().
inline void failAfter(long long bytes)
{
    detail::remaining.store(bytes < 0 ? 0 : bytes);
    detail::armed.store(true);
}

inline void clear() { detail::armed.store(false); }

// True when this write must fail. Unarmed: one atomic load.
inline bool take(std::size_t bytes)
{
    if (!detail::armed.load(std::memory_order_relaxed))
        return false;
    const auto need = static_cast<long long>(bytes);
    long long left = detail::remaining.load();
    while (need <= left)
        if (detail::remaining.compare_exchange_weak(left, left - need))
            return false;
    detail::remaining.store(-1);
    return true;
}

}

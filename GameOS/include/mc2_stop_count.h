#pragma once
// Count and text of the STOP lines that fired. Lock-free and allocation-free so the crash filter can read it
// while other threads still write: a slot that is being rewritten is left out of the snapshot, never waited for.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <span>
#include <string_view>

namespace mc2::stops {

inline constexpr std::size_t kKept = 4;
inline constexpr std::size_t kLineMax = 160;

namespace detail {
struct Slot {
    std::atomic<unsigned> seq{0};   // odd while a writer is inside
    std::atomic<unsigned> number{0};
    std::atomic<char> text[kLineMax]{};
    std::atomic<unsigned> length{0};
};
inline std::atomic<unsigned> g_count{0};
inline Slot g_slots[kKept];
}  // namespace detail

inline void note(std::string_view line)
{
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
        line.remove_suffix(1);
    if (line.size() > kLineMax)
        line = line.substr(0, kLineMax);
    const unsigned n = detail::g_count.fetch_add(1, std::memory_order_acq_rel);
    detail::Slot& s = detail::g_slots[n % kKept];
    s.seq.fetch_add(1, std::memory_order_acq_rel);
    for (std::size_t i = 0; i < line.size(); ++i)
        s.text[i].store(line[i], std::memory_order_relaxed);
    s.length.store(static_cast<unsigned>(line.size()), std::memory_order_relaxed);
    s.number.store(n + 1, std::memory_order_relaxed);
    s.seq.fetch_add(1, std::memory_order_release);
}

inline unsigned count() { return detail::g_count.load(std::memory_order_acquire); }

inline void reset()
{
    detail::g_count.store(0, std::memory_order_release);
    for (auto& s : detail::g_slots) {
        s.seq.fetch_add(1, std::memory_order_acq_rel);
        s.number.store(0, std::memory_order_relaxed);
        s.length.store(0, std::memory_order_relaxed);
        s.seq.fetch_add(1, std::memory_order_release);
    }
}

// Newest kept lines, oldest first, each ended by '\n'; a line that is being written is left out. Writes a closing
// NUL when there is room and returns the bytes before it.
inline std::size_t last(std::span<char> out)
{
    const unsigned total = count();
    const unsigned first = total > kKept ? total - static_cast<unsigned>(kKept) : 0;
    std::size_t pos = 0;
    for (unsigned n = first; n < total; ++n) {
        const detail::Slot& s = detail::g_slots[n % kKept];
        const unsigned before = s.seq.load(std::memory_order_acquire);
        if (before & 1u || s.number.load(std::memory_order_relaxed) != n + 1)
            continue;
        const std::size_t len = std::min<std::size_t>(s.length.load(std::memory_order_relaxed), kLineMax);
        char copy[kLineMax];
        for (std::size_t i = 0; i < len; ++i)
            copy[i] = s.text[i].load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (s.seq.load(std::memory_order_relaxed) != before)
            continue;
        if (pos + len + 1 > out.size())
            break;
        std::copy_n(copy, len, out.data() + pos);
        pos += len;
        out[pos++] = '\n';
    }
    if (pos < out.size())
        out[pos] = '\0';
    return pos;
}

}  // namespace mc2::stops

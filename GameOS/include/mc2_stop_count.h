#pragma once
// Count and text of the STOP lines that fired. Lock-free and allocation-free so the crash filter can read it
// while other threads still write: a slot that is being rewritten is left out of the snapshot, never waited for.
//
// A record is stamped (generation << 32 | number) and a slot only ever takes a higher stamp, so a writer that was
// overtaken by four newer stops, or that straddles reset(), drops its line instead of replacing a newer one. The count
// and the generation are one word, so a line and its place in the count can never come from different generations.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace mc2::stops {

inline constexpr std::size_t kKept = 4;
inline constexpr std::size_t kLineMax = 160;

namespace detail {
struct Slot {
    std::atomic<unsigned> seq{0};   // odd while a writer owns the slot
    std::atomic<std::uint64_t> stamp{0};
    std::atomic<unsigned> length{0};
    std::atomic<char> text[kLineMax]{};
};
inline std::atomic<std::uint64_t> g_state{0};   // generation in the high half, count in the low half
inline Slot g_slots[kKept];
inline constexpr int kClaimAttempts = 64;
}  // namespace detail

inline void note(std::string_view line)
{
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
        line.remove_suffix(1);
    if (line.size() > kLineMax)
        line = line.substr(0, kLineMax);
    const std::uint64_t before = detail::g_state.fetch_add(1, std::memory_order_acq_rel);
    const auto n = static_cast<std::uint32_t>(before);
    const std::uint64_t stamp = (before & 0xFFFFFFFF00000000ull) | (static_cast<std::uint64_t>(n) + 1);
    detail::Slot& s = detail::g_slots[n % kKept];
    for (int attempt = 0; attempt < detail::kClaimAttempts; ++attempt) {
        unsigned seq = s.seq.load(std::memory_order_acquire);
        if (seq & 1u)
            continue;                                   // another writer is inside: try again, then give the line up
        if (s.stamp.load(std::memory_order_relaxed) >= stamp)
            return;                                     // a newer record holds the slot
        if (!s.seq.compare_exchange_weak(seq, seq + 1, std::memory_order_acq_rel))
            continue;
        for (std::size_t i = 0; i < line.size(); ++i)
            s.text[i].store(line[i], std::memory_order_relaxed);
        s.length.store(static_cast<unsigned>(line.size()), std::memory_order_relaxed);
        s.stamp.store(stamp, std::memory_order_relaxed);
        s.seq.store(seq + 2, std::memory_order_release);
        return;
    }
}

inline unsigned count() { return static_cast<std::uint32_t>(detail::g_state.load(std::memory_order_acquire)); }

inline void reset()
{
    std::uint64_t now = detail::g_state.load(std::memory_order_acquire);
    while (!detail::g_state.compare_exchange_weak(now, (now & 0xFFFFFFFF00000000ull) + (1ull << 32), std::memory_order_acq_rel)) {
    }
}

// Newest kept lines, oldest first, each ended by '\n'; a line that is being written is left out. Writes a closing
// NUL when there is room and returns the bytes before it.
inline std::size_t last(std::span<char> out)
{
    const std::uint64_t state = detail::g_state.load(std::memory_order_acquire);
    const auto total = static_cast<std::uint32_t>(state);
    const std::uint64_t generation = state & 0xFFFFFFFF00000000ull;
    const std::uint32_t first = total > kKept ? total - static_cast<std::uint32_t>(kKept) : 0;
    std::size_t pos = 0;
    for (std::uint32_t n = first; n < total; ++n) {
        const detail::Slot& s = detail::g_slots[n % kKept];
        const unsigned before = s.seq.load(std::memory_order_acquire);
        if (before & 1u || s.stamp.load(std::memory_order_relaxed) != (generation | (static_cast<std::uint64_t>(n) + 1)))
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

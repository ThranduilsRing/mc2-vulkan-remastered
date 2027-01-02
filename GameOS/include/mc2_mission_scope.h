#pragma once
// What a mission owns, listed where each module signs in, and a check at the end of a mission that names what is still alive.
// Main thread only: nothing here is locked. std only, no allocation.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace mc2::mission_scope {

// Battle: gone when the mission is destroyed. Map: lives with the loaded map. Content: lives with loaded game data. Process: lives until exit.
enum class Level { Battle, Map, Content, Process };

struct Row {
    const char* name;          // must outlive the table; compared by content
    Level level;
    std::size_t (*live)();     // how much of this row is still alive; null counts as zero
    void (*reset)();           // run by begin(); may be null
};

struct Left {
    const char* name;
    std::size_t count;
};

inline constexpr std::size_t kMaxRows = 64;

namespace detail {
struct State {
    Row rows[kMaxRows];
    std::size_t count = 0;
    std::uint32_t generation = 0;
};
inline State& state() {
    static State s;
    return s;
}
} // namespace detail

// Returns false, and changes nothing, when the table is full or the name is already signed in.
inline bool signIn(const Row& row) {
    auto& s = detail::state();
    if (!row.name || s.count >= kMaxRows) return false;
    for (std::size_t i = 0; i < s.count; ++i)
        if (std::strcmp(s.rows[i].name, row.name) == 0) return false;
    s.rows[s.count++] = row;
    return true;
}

// Starts a mission: raises the generation and runs every reset in sign-in order.
inline void begin() {
    auto& s = detail::state();
    ++s.generation;
    for (std::size_t i = 0; i < s.count; ++i)
        if (s.rows[i].reset) s.rows[i].reset();
}

inline std::uint32_t generation() { return detail::state().generation; }

// Asks every Battle row in reverse sign-in order and writes those above zero into out.
// Returns how many there were, also when out is too short to hold them all.
inline std::size_t end(std::span<Left> out) {
    auto& s = detail::state();
    std::size_t found = 0;
    for (std::size_t i = s.count; i-- > 0;) {
        const Row& r = s.rows[i];
        if (r.level != Level::Battle || !r.live) continue;
        const std::size_t n = r.live();
        if (n == 0) continue;
        if (found < out.size()) out[found] = Left{r.name, n};
        ++found;
    }
    return found;
}

inline void clearRowsForTest() {
    auto& s = detail::state();
    s.count = 0;
    s.generation = 0;
}

} // namespace mc2::mission_scope

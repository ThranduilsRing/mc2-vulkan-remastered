// code/debug_layout_guards.h
//
// HIGH-1219 (Astra) debug windows and mod layouts: bounded text appends, checked widget counts and lookups.
// Pure helpers so the rules are proven offline (tests/unit/test_debug_layout_guards.cpp).
#pragma once

#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>

namespace mc2::dbg_guard {

// Append `add` to the NUL-terminated `buf` of capacity `cap`, never writing past cap. False when truncated.
inline bool boundedAppend(char* buf, std::size_t cap, std::string_view add)
{
    const std::size_t len = std::strlen(buf);
    const std::size_t room = cap > len + 1 ? cap - len - 1 : 0;
    const std::size_t n = add.size();
    const std::size_t take = n < room ? n : room;
    std::memcpy(buf + len, add.data(), take);
    buf[len + take] = '\0';
    return take == n;
}

// Stem plus suffix with no fixed-size scratch (MECH_PREVIEW_CAPTURE stems are unrestricted).
inline std::string suffixedName(std::string_view stem, std::string_view suffix)
{
    std::string out(stem);
    out.append(suffix);
    return out;
}

// A layout must declare every fixed slot the code indexes (KeyboardRef indexes Rect2 and Button0).
inline bool layoutHasSlots(long declaredCount, long requiredCount)
{
    return declaredCount >= requiredCount;
}

}  // namespace mc2::dbg_guard

// version_table.h -- every number two games or two versions must agree on is the last row of a table here.
//
// RULE: an order never writes a number. It adds the NEXT ROW. Two branches that add a row conflict on the same lines in git, and a
// table with a gap or a repeat does not compile, so two orders cannot ship the same number. The one who rebases second takes the next.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace mc2::versions {

struct Row { std::uint32_t number; std::string_view order, what; };

template<std::size_t N>
constexpr bool dense(const Row (&rows)[N]) {
    for (std::size_t i = 1; i < N; ++i)
        if (rows[i].number != rows[i - 1].number + 1) return false;
    return true;
}
template<std::size_t N>
constexpr std::uint32_t last(const Row (&rows)[N]) { return rows[N - 1].number; }

// The layout of the hello, the lobby packets, the lockstep records and the state hash (net/session.h protocolVersion).
// It moves only when that layout changes. What a mission starts with travels inside the start record (code/mission_start.h)
// and never needs a row here.
inline constexpr Row wire[] = {
    {18, "0.2.4", "as shipped"},
    {19, "ed0bc29fad", "game versions with the same simulation rules play together; hello carries capabilities"},
    {20, "mod-files", "mod files never travel; the hello's mod:<owner> components are compared before any transfer"},
};
static_assert(dense(wire));

}   // namespace mc2::versions

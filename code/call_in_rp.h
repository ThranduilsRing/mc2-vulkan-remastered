#pragma once
// CALL-IN support page: the selected entry's cost is spent on select, refunded exactly once on cancel,
// and stays spent once placed. Pure selection bookkeeping so a unit test pins the RP flow.
#include <cstddef>
namespace mc2::callin {
constexpr int firstPageEnd(int count) { return (count + 1) / 2; }
inline void select(int& selected, int index) { selected = index; }
// Returns the refund (0 when nothing valid is selected) and clears the selection.
template<class CostOf>
inline long cancel(int& selected, std::size_t entryCount, CostOf costOf) {
    const long refund = (selected >= 0 && static_cast<std::size_t>(selected) < entryCount) ? costOf(static_cast<std::size_t>(selected)) : 0;
    selected = -1;
    return refund;
}
inline void placed(int& selected) { selected = -1; }
}

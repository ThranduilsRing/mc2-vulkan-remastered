// Gates/gate_table.cpp -- THE gate table: one row per MC2_* environment variable the engine
// reads. The compiler is its parser (tools/gate_dump emits Gates/gate_table.json from the
// compiled rows); nothing parses this file with a regex.
//
// Row = G(name, Kind, default, owner, retireBy, doc[, options])    Std rule
//       L(Rule, name, Kind, default, owner, retireBy, doc[, options])   legacy rule, kept so a
//                                                                  migrated site reads exactly as before
//       P(...)                                                      numeric row with atoi/atof parsing
// Rows stay one per line, names unique, doc at most 160 characters; long prose lives in
// docs/gate-history.md (see the `// history:` pointers). Keep them in name order; the table is
// sorted here at compile time, because git keeps both lines when two branches add a row at one
// spot (.gitattributes), in either order. After adding or changing a row run
// `py -3 tools/gate_gen.py --sync-verified`.
#include "gate_table_dsl.h"

#include <array>
#include <utility>

#include "gate.h"

// The table lives in rows::tbl so that the kind names (Bool, Tri, ...) found through
// `using enum Kind` in rows win over the type mc2::gate::Tri.
namespace mc2::gate::rows::tbl {

constexpr Row kRows[] = {
#include "gate_rows_0.inc"
#include "gate_rows_1.inc"
#include "gate_rows_2.inc"
#include "gate_rows_3.inc"
#include "gate_rows_4.inc"
};

constexpr std::size_t kCount = sizeof(kRows) / sizeof(kRows[0]);
constexpr std::array<Row, kCount> kTable = sortedByName<kCount>(kRows);

static_assert(nameIsSortedUnique(kTable.data(), kCount), "gate_table.cpp: two rows have the same name");
static_assert(parentsAreValid(kTable.data(), kCount), "gate_table.cpp: an inherits() parent must be an existing Bool Exact1 row with no parent of its own");
static_assert(firstInsaneRow(kTable.data(), kCount) == kCount, "gate_table.cpp: a row breaks a table rule (see rowIsSane in gate_table_dsl.h)");

constexpr std::size_t rowOf(std::string_view name) {
    std::size_t lo = 0;
    std::size_t hi = kCount;
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (kTable[mid].name < name) lo = mid + 1;
        else hi = mid;
    }
    return lo < kCount && kTable[lo].name == name ? lo : kCount;
}

#ifndef GATE_INDEX_BOOTSTRAP
// The shared index is sorted (gate.h searches it by halves) and each of its lines is a row of the table. A row it does not
// list has a header of its own in Gates/own/; the linker checks those (SlotOf in gate.h).
constexpr bool indexMatches() {
    for (std::size_t i = 0; i < mc2::gate::detail::kGateCount; ++i) {
        const IndexEntry& e = mc2::gate::detail::kIndex[i];
        if (i > 0 && !(mc2::gate::detail::kIndex[i - 1].name < e.name)) return false;
        const std::size_t at = rowOf(e.name);
        if (at == kCount) return false;
        const Row& r = kTable[at];
        if (r.kind != e.kind || r.rule != e.rule || r.tokens != e.tokens || r.inherits != e.parent) return false;
    }
    return true;
}
static_assert(indexMatches(), "gate_table.cpp and gate_index.gen.h disagree: run py -3 tools/gate_gen.py --sync-verified");
#endif

}  // namespace mc2::gate::rows::tbl

namespace mc2::gate {
const Row* tableData() noexcept { return rows::tbl::kTable.data(); }
std::size_t tableSize() noexcept { return rows::tbl::kCount; }

namespace detail {
using rows::tbl::kCount;
using rows::tbl::kTable;

// Constant-initialised, so readers running during other TUs' static initialisation are safe.
template <Name n, std::uint64_t signature>
constinit Slot SlotOf<n, signature>::slot{0, &kTable[rows::tbl::rowOf(n.sv())]};

template <std::size_t i>
consteval Slot* slotOfRow() {
    constexpr const Row& r = kTable[i];
    return &SlotOf<nameFrom<r.name.size()>(r.name), signatureOf(r.kind, r.rule, r.tokens, r.inherits)>::slot;
}

template <std::size_t... i>
consteval std::array<Slot*, sizeof...(i)> slotsOf(std::index_sequence<i...>) {
    return {slotOfRow<i>()...};
}

constexpr std::array<Slot*, kCount> kSlots = slotsOf(std::make_index_sequence<kCount>{});

Slot* const* slotData() noexcept { return kSlots.data(); }
}  // namespace detail
}  // namespace mc2::gate

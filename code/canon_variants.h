#pragma once

#include <istream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Canon reference variants per chassis stem (GAMEPLAY-10 slice 1): a read-only data model over a
// generated, checked-in table (tools/canon_variants/make_table.py). Pure functions, no engine
// globals; nothing in the game calls it yet and no value here is sim-visible.
//
// Table text format (one row per line, rows sorted by (stem, normalized label), no duplicates):
//   CanonVariants 1
//   Count <n>
//   <stem>|<label>|<bv>
// stem is the lower-cased file stem ([a-z0-9_]); label has no '"' or '|'; bv is the reference
// battle value or -1 when unknown.
namespace mc2canon {

struct CanonVariant {
    std::string stem;
    std::string label;
    long bv{-1};
};

struct CanonTable {
    std::vector<CanonVariant> rows; // sorted by (stem, normalizeVariantKey(label))
};

// Strict: nullopt on a bad header or version, a Count that disagrees with the rows, a malformed
// row, an empty or non [a-z0-9_] stem, an empty label or one with '"' or '|', a label that
// normalizes to nothing, bv < -1, duplicate or unsorted rows, or anything after the last row.
std::optional<CanonTable> readCanonTable(std::istream& input);

// Lower-case and keep only [a-z0-9]: "Mad Cat" and "MadCat" and "mad-cat" share one key.
std::string normalizeVariantKey(std::string_view label);

// Rows of one chassis stem, in table order (empty when the table does not carry the stem).
std::vector<const CanonVariant*> canonForStem(const CanonTable&, std::string_view stem);

// The row of this stem whose label normalizes like `label`; nullopt when absent.
std::optional<CanonVariant> findCanon(const CanonTable&, std::string_view stem, std::string_view label);

// Canon-only entries for a stem: the stem's rows whose normalized label is not among stockNames.
std::vector<CanonVariant> buildEntries(const CanonTable&, std::string_view stem,
                                       const std::vector<std::string>& stockNames);

} // namespace mc2canon

#include "canon_variants.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <limits>
#include <set>
#include <utility>

namespace mc2canon {
namespace {

std::string_view trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

// The whole token must parse; the C parser needs a terminated copy.
std::optional<long> parseLong(std::string_view token) {
    if (token.empty()) return std::nullopt;
    const std::string copy(token);
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(copy.c_str(), &end, 10);
    if (errno != 0 || end != copy.c_str() + copy.size()) return std::nullopt;
    return value;
}

bool validStem(std::string_view stem) {
    if (stem.empty()) return false;
    return std::all_of(stem.begin(), stem.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}

// Next non-blank line, trimmed; nullopt at end of input.
std::optional<std::string> nextLine(std::istream& input) {
    std::string line;
    while (std::getline(input, line)) {
        const auto text = trimmed(line);
        if (!text.empty()) return std::string(text);
    }
    return std::nullopt;
}

} // namespace

std::string normalizeVariantKey(std::string_view label) {
    std::string key;
    for (const char c : label) {
        if (c >= 'A' && c <= 'Z') key.push_back(static_cast<char>(c - 'A' + 'a'));
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) key.push_back(c);
    }
    return key;
}

std::optional<CanonTable> readCanonTable(std::istream& input) {
    const auto header = nextLine(input);
    if (!header || *header != "CanonVariants 1") return std::nullopt;
    const auto countLine = nextLine(input);
    if (!countLine || !countLine->starts_with("Count ")) return std::nullopt;
    const auto count = parseLong(trimmed(std::string_view(*countLine).substr(6)));
    if (!count || *count < 0 || *count > std::numeric_limits<int>::max()) return std::nullopt;

    CanonTable table;
    std::pair<std::string, std::string> previous; // (stem, key) of the last row
    for (long i = 0; i < *count; ++i) {
        const auto next = nextLine(input);
        if (!next) return std::nullopt;
        const std::string& line = *next;
        const auto bar1 = line.find('|');
        if (bar1 == std::string::npos) return std::nullopt;
        const auto bar2 = line.find('|', bar1 + 1);
        if (bar2 == std::string::npos || line.find('|', bar2 + 1) != std::string::npos) return std::nullopt;
        CanonVariant row;
        row.stem = line.substr(0, bar1);
        row.label = line.substr(bar1 + 1, bar2 - bar1 - 1);
        const auto bv = parseLong(std::string_view(line).substr(bar2 + 1));
        if (!bv || *bv < -1 || !validStem(row.stem) || row.label.empty() ||
            row.label != trimmed(row.label) || row.label.find('"') != std::string::npos)
            return std::nullopt;
        std::string key = normalizeVariantKey(row.label);
        if (key.empty()) return std::nullopt;
        row.bv = *bv;
        // Strictly ascending: this rejects both an unsorted row and a (stem, key) duplicate.
        std::pair<std::string, std::string> id{row.stem, std::move(key)};
        if (i > 0 && !(previous < id)) return std::nullopt;
        previous = std::move(id);
        table.rows.push_back(std::move(row));
    }
    if (nextLine(input)) return std::nullopt; // trailing junk
    return table;
}

std::vector<const CanonVariant*> canonForStem(const CanonTable& table, std::string_view stem) {
    std::vector<const CanonVariant*> out;
    for (const auto& row : table.rows)
        if (row.stem == stem) out.push_back(&row);
    return out;
}

std::optional<CanonVariant> findCanon(const CanonTable& table, std::string_view stem, std::string_view label) {
    const std::string key = normalizeVariantKey(label);
    if (key.empty()) return std::nullopt;
    for (const auto& row : table.rows)
        if (row.stem == stem && normalizeVariantKey(row.label) == key) return row;
    return std::nullopt;
}

std::vector<CanonVariant> buildEntries(const CanonTable& table, std::string_view stem,
                                       const std::vector<std::string>& stockNames) {
    std::set<std::string> stock;
    for (const auto& name : stockNames) stock.insert(normalizeVariantKey(name));
    std::vector<CanonVariant> out;
    for (const auto* row : canonForStem(table, stem))
        if (!stock.contains(normalizeVariantKey(row->label))) out.push_back(*row);
    return out;
}

std::vector<ListedVariant> listVariants(const CanonTable& table, std::string_view stem,
                                        const std::vector<std::string>& stockNames) {
    std::set<std::string> stock;
    for (const auto& name : stockNames) stock.insert(normalizeVariantKey(name));
    std::vector<ListedVariant> out;
    for (const auto* row : canonForStem(table, stem))
        out.push_back({*row, stock.contains(normalizeVariantKey(row->label))});
    return out;
}

Selection classifySelection(const CanonTable& table, std::string_view stem, std::string_view label,
                            const std::vector<std::string>& stockNames) {
    Selection sel;
    sel.readout = findCanon(table, stem, label);
    if (sel.readout) {
        const std::string key = normalizeVariantKey(label);
        bool stock = false;
        for (const auto& name : stockNames) stock = stock || normalizeVariantKey(name) == key;
        sel.assignVariant = stock;
    }
    return sel;
}

std::string readoutText(const CanonVariant& v) {
    return v.bv < 0 ? std::string("Sarna BV unknown") : "Sarna BV " + std::to_string(v.bv);
}

} // namespace mc2canon

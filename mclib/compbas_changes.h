#pragma once
// A mod may change single cells of the component table instead of shipping a whole compbas.csv, which would hide the table of every
// weapon pack the player has switched on. data/objects/compbas_changes.csv: one "id,column,value" a line, columns counted from 0 as in
// compbas.csv. Both readers of the table apply it, line by line, to whichever table is mounted. No file: nothing changes.
#include <charconv>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::components {
struct CompbasChange { long id = 0, column = 0; std::string value; bool done = false; };

inline std::vector<CompbasChange> parseCompbasChanges(std::string_view text) {
    std::vector<CompbasChange> out;
    while (!text.empty()) {
        std::string_view line = text.substr(0, text.find('\n'));
        text.remove_prefix(line.size() + (line.size() < text.size() ? 1 : 0));
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        const std::size_t a = line.find(','), b = a == line.npos ? a : line.find(',', a + 1);
        if (b == line.npos || b + 1 == line.size() || line.find(',', b + 1) != line.npos) continue;
        CompbasChange c;
        const auto id = std::from_chars(line.data(), line.data() + a, c.id);
        const auto col = std::from_chars(line.data() + a + 1, line.data() + b, c.column);
        if (id.ec != std::errc{} || id.ptr != line.data() + a || col.ec != std::errc{} || col.ptr != line.data() + b || c.id < 0 || c.column < 1) continue;
        c.value = line.substr(b + 1);
        out.push_back(std::move(c));
    }
    return out;
}

// Edits a table line in place where a change names its id and column. A row that is "undefined" or "Removed" is no part and stays; so does
// a line that would not fit in `size`. The changes that stay without `done` found no part: the caller names them in the log.
inline void applyCompbasChanges(std::vector<CompbasChange>& changes, char* line, std::size_t size) {
    for (CompbasChange& c : changes) {
        std::string text(line);
        long id = -1;
        const char* const last = text.data() + text.size();
        const auto got = std::from_chars(text.data(), last, id);
        if (got.ec != std::errc{} || got.ptr == last || *got.ptr != ',' || id != c.id) continue;
        const std::string_view rest(got.ptr + 1, static_cast<std::size_t>(last - got.ptr - 1));
        if (rest.starts_with("undefined") || rest.starts_with("Removed")) continue;
        std::size_t at = 0;
        for (long i = 0; i < c.column && at != text.npos; ++i)
            if ((at = text.find(',', at)) != text.npos) ++at;
        if (at == text.npos) continue;
        const std::size_t end = text.find_first_of(",\r\n", at);
        text.replace(at, end == text.npos ? text.npos : end - at, c.value);
        if (text.size() >= size) continue;
        line[text.copy(line, text.size())] = '\0';
        c.done = true;
    }
}

// cmponent.cpp. The changes beside this compbas.csv, from the mounted files; empty without one.
std::vector<CompbasChange> loadCompbasChanges(std::string_view table);
void logCompbasChanges(const std::vector<CompbasChange>& changes);
}  // namespace mc2::components

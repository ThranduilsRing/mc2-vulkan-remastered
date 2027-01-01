#pragma once
#include "career_state.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <map>
#include <optional>
#include <string>

namespace mc2::career {
// The optional [Career] block that rides at the end of a logistics save. Policy:
//  * An inactive career writes NOTHING, so a save without a career is byte-identical to one from a build without this block.
//  * Every invariant (valid(State)) is checked before the first byte is written: a bad state never leaves a partial block.
//  * A block that cannot be read (bad, unknown version, truncated) never fails the load: the campaign loads, the career is inactive,
//    and the block's raw text is kept and written back verbatim by the next save, so a newer or damaged career is not destroyed.
//  * A block that cannot even be kept (larger than maxRawBytes, or a short read) is never dropped silently: the next save with the career
//    inactive is refused (Save::raw_lost), so the previous file, the only copy of that career, is not replaced.
enum class Read { absent, ok, bad };
enum class Save { nothing, wrote, kept_raw, invalid, io_error, raw_lost };
// v2 (GAMEPLAY-18.9): adds Order and the Completed list after the mechs. A v1 block still reads (campaign order, nothing completed).
// v3: adds Order 2 (ALL MAPS), the company's save-file name, and the contract's title, campaign, level and light, all after the Completed
// list. A v1 or v2 block still reads with the same contract, order and fingerprint; every save writes v3. Inactive careers still write
// nothing, so legacy saves stay byte-identical.
// v4: named blocks (career_state.h Block) after the v3 fields. A company without blocks still writes v3, byte for byte as before; an older
// build that meets v4 keeps the body raw like any newer version.
inline constexpr long archiveVersion = 4;
inline constexpr long blockFreeVersion = 3;
inline constexpr long oldestReadableVersion = 1;
inline constexpr std::size_t maxRawBytes = 1 << 20;   // an unreadable block larger than this cannot be kept: saving over it is refused

// Stands in for a file to measure what emit() would put in the block.
struct Measure {
    std::size_t bytes = 0;
    long writeBlock(const char*) { return 12; }   // the header line is not part of the body maxRawBytes bounds
    long writeIdLong(std::string_view key, long n) { const auto size = std::format("l {} = {}\r\n", key, n).size(); bytes += size; return static_cast<long>(size); }
    long writeIdString(const char* key, const char* s) { const auto size = std::format("st {} = \"{}\"\r\n", key, s).size(); bytes += size; return static_cast<long>(size); }
};

template<class File> bool emit(File& file, const State& state) {
    auto number = [&](std::string_view key, long n) {
        return file.writeIdLong(key, n) == static_cast<long>(std::format("l {} = {}\r\n", key, n).size());
    };
    auto text = [&](std::string_view key, std::string_view s) {
        return file.writeIdString(std::string(key).c_str(), std::string(s).c_str()) == static_cast<long>(std::format("st {} = \"{}\"\r\n", key, s).size());
    };
    if (file.writeBlock("Career") != 12) return false;
    bool ok = number("Version", state.blocks.empty() ? blockFreeVersion : archiveVersion) && number("Phase", static_cast<long>(state.phase)) && text("Company", state.company) &&
        text("Location", state.location) && number("Funds", state.funds) && number("Reputation", state.reputation) &&
        number("Day", state.day) && number("Seed", state.seed) && number("NextId", state.nextId) &&
        number("HasContract", state.contract ? 1 : 0) && number("Won", state.result.won ? 1 : 0) && number("Fees", state.result.fees);
    if (ok && state.contract) {
        const auto& c = *state.contract;
        ok = number("ContractId", c.id) && number("Days", c.days) && number("Payout", c.source.payout) &&
            number("Approved", c.source.approved ? 1 : 0) && text("Mod", c.source.mod) && text("Mission", c.source.mission) &&
            text("Fingerprint", c.source.fingerprint) && text("Employer", c.source.employer) && text("Objective", c.source.objective);
    }
    ok = ok && number("PilotCount", std::ssize(state.pilots)) && number("MechCount", std::ssize(state.mechs));
    for (long i = 0; ok && i < std::ssize(state.pilots); ++i)
        ok = text(std::format("Pilot{}", i), state.pilots[i].id) && number(std::format("PilotReady{}", i), state.pilots[i].readyDay);
    for (long i = 0; ok && i < std::ssize(state.mechs); ++i)
        ok = text(std::format("Mech{}", i), state.mechs[i].id) && text(std::format("MechPilot{}", i), state.mechs[i].pilot) &&
            number(std::format("MechReady{}", i), state.mechs[i].readyDay);
    ok = ok && number("Order", static_cast<long>(state.order)) && number("CompletedCount", std::ssize(state.completed));
    for (long i = 0; ok && i < std::ssize(state.completed); ++i) ok = text(std::format("Completed{}", i), state.completed[i]);
    ok = ok && text("CareerFile", state.saveName);
    if (ok && state.contract) {
        const auto& c = *state.contract;
        ok = text("Title", c.source.title) && text("ContractCampaign", c.source.campaign) && number("Level", c.level) && number("Light", c.light);
    }
    if (ok && !state.blocks.empty()) {
        ok = number("BlockCount", std::ssize(state.blocks));
        for (long i = 0; ok && i < std::ssize(state.blocks); ++i) {
            const auto& b = state.blocks[i];
            ok = text(std::format("Block{}Name", i), b.name) && number(std::format("Block{}Version", i), b.version) &&
                number(std::format("Block{}Rows", i), std::ssize(b.rows));
            for (long j = 0; ok && j < std::ssize(b.rows); ++j)
                ok = text(std::format("Block{}K{}", i, j), b.rows[j].first) && text(std::format("Block{}V{}", i, j), b.rows[j].second);
        }
    }
    return ok;
}

// A body an older build could not keep raw (past maxRawBytes) would make the file unsavable for it, so it is never written.
template<class File> bool write(File& file, const State& state) {
    if (!valid(state)) return false;
    if (!state.blocks.empty()) {
        Measure size;
        if (!emit(size, state) || size.bytes > maxRawBytes) return false;
    }
    return emit(file, state);
}

// Parses into a copy and replaces `state` only on Read::ok; a bad block leaves `state` untouched.
template<class File> std::optional<std::string> captureRaw(File& file, const char* block = "Career");

// The FIT lookups take the first line of a name and ignore the rest, so the v4 table is also checked as text: the body is within the bound
// raw preservation uses, no field is there twice (names compare without case, as the lookup does), the numbers are whole, and the block
// fields are exactly the ones the counts declare.
inline bool blockLinesOk(std::string_view body, const State& v) {
    if (body.size() > maxRawBytes) return false;
    constexpr const char* ws = " \t\v\f\r";   // what the FIT lookup skips (isspace) between a name and its '='
    std::map<std::string, std::string> seen;   // id (lower case) -> its value as text
    std::size_t blockIds = 0;
    const auto lower = [](std::string s) { for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; };
    for (std::size_t at = 0; at < body.size();) {
        auto end = body.find_first_of("\r\n", at);   // FIT ends a line at a lone CR too
        if (end == std::string_view::npos) end = body.size();
        const std::string original(body.substr(at, end - at));
        std::string line = lower(original);
        at = end + 1;
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
        const bool number = line.starts_with("l "), str = line.starts_with("st ");
        if (!number && !str) continue;
        std::size_t p = line.find_first_not_of(ws, number ? 2 : 3);
        if (p == std::string::npos) continue;
        const std::size_t idEnd = line.find_first_of(" \t\v\f\r=", p);
        if (idEnd == std::string::npos) continue;
        const std::string id = line.substr(p, idEnd - p);
        p = line.find_first_not_of(ws, idEnd);
        if (p == std::string::npos || line[p] != '=') continue;
        std::string value;
        if (id.starts_with("block")) {
            ++blockIds;
            const std::size_t from = line.find_first_not_of(ws, p + 1);
            if (from == std::string::npos) return false;
            if (number) {
                long n = 0;
                const auto r = std::from_chars(line.data() + from, line.data() + line.size(), n);
                if (r.ec != std::errc{} || r.ptr != line.data() + line.size()) return false;
                value = std::to_string(n);
            } else {
                if (line.size() - from < 2 || line[from] != '"' || line.back() != '"') return false;
                value = original.substr(from + 1, line.size() - from - 2);
            }
        }
        if (!seen.emplace(id, value).second) return false;
    }
    // What the lookups loaded must be what the text says: each field of the loaded table is there once, with the same value.
    std::size_t expected = 1;
    const auto is = [&](const std::string& id, const std::string& value) { const auto at = seen.find(lower(id)); return at != seen.end() && at->second == value; };
    bool all = is("BlockCount", std::to_string(v.blocks.size()));
    for (std::size_t i = 0; i < v.blocks.size(); ++i) {
        const auto& b = v.blocks[i];
        expected += 3 + 2 * b.rows.size();
        all = all && is(std::format("Block{}Name", i), b.name) && is(std::format("Block{}Version", i), std::to_string(b.version)) &&
            is(std::format("Block{}Rows", i), std::to_string(b.rows.size()));
        for (std::size_t j = 0; j < b.rows.size(); ++j)
            all = all && is(std::format("Block{}K{}", i, j), b.rows[j].first) && is(std::format("Block{}V{}", i, j), b.rows[j].second);
    }
    return all && blockIds == expected;
}

template<class File> Read read(File& file, State& state) {
    if (file.seekBlock("Career") != 0) return Read::absent;
    State v;
    auto number = [&](std::string_view key, long& n) { return file.readIdLong(key, n) == 0; };
    auto text = [&](std::string_view key, std::string& s) {
        char buffer[maxText]{};
        if (file.readIdString(key, buffer, sizeof(buffer)) != 0) return false;
        s = buffer; return true;
    };
    long version = 0, phase = 0, hasContract = 0, won = 0, pilotCount = 0, mechCount = 0;
    if (!number("Version", version) || version < oldestReadableVersion || version > archiveVersion || !number("Phase", phase) || phase < 0 || phase > 5 ||
        !text("Company", v.company) || !text("Location", v.location) || !number("Funds", v.funds) ||
        !number("Reputation", v.reputation) || !number("Day", v.day) || !number("Seed", v.seed) || !number("NextId", v.nextId) ||
        !number("HasContract", hasContract) || hasContract < 0 || hasContract > 1 || !number("Won", won) || won < 0 || won > 1 ||
        !number("Fees", v.result.fees)) return Read::bad;
    v.phase = static_cast<Phase>(phase); v.result.won = won != 0;
    if (hasContract) {
        Contract c; long approved = 0;
        if (!number("ContractId", c.id) || !number("Days", c.days) || !number("Payout", c.source.payout) ||
            !number("Approved", approved) || approved < 0 || approved > 1 || !text("Mod", c.source.mod) ||
            !text("Mission", c.source.mission) || !text("Fingerprint", c.source.fingerprint) ||
            !text("Employer", c.source.employer) || !text("Objective", c.source.objective)) return Read::bad;
        c.source.approved = approved != 0;
        v.contract = std::move(c);
    }
    if (!number("PilotCount", pilotCount) || !number("MechCount", mechCount) ||
        pilotCount < 0 || pilotCount > maxRoster || mechCount < 0 || mechCount > maxRoster) return Read::bad;
    v.pilots.resize(pilotCount); v.mechs.resize(mechCount);
    for (long i = 0; i < pilotCount; ++i)
        if (!text(std::format("Pilot{}", i), v.pilots[i].id) || !number(std::format("PilotReady{}", i), v.pilots[i].readyDay)) return Read::bad;
    for (long i = 0; i < mechCount; ++i)
        if (!text(std::format("Mech{}", i), v.mechs[i].id) || !text(std::format("MechPilot{}", i), v.mechs[i].pilot) ||
            !number(std::format("MechReady{}", i), v.mechs[i].readyDay)) return Read::bad;
    if (version >= 2) {
        long order = 0, completedCount = 0;
        const long lastOrder = static_cast<long>(version >= 3 ? Order::allMaps : Order::random);
        if (!number("Order", order) || order < 0 || order > lastOrder || !number("CompletedCount", completedCount) ||
            completedCount < 0 || completedCount > maxCompleted) return Read::bad;
        v.order = static_cast<Order>(order);
        v.completed.resize(completedCount);
        for (long i = 0; i < completedCount; ++i)
            if (!text(std::format("Completed{}", i), v.completed[i])) return Read::bad;
    }
    if (version >= 3) {
        if (!text("CareerFile", v.saveName)) return Read::bad;
        if (v.contract && (!text("Title", v.contract->source.title) || !text("ContractCampaign", v.contract->source.campaign) ||
            !number("Level", v.contract->level) || !number("Light", v.contract->light))) return Read::bad;
    }
    if (version >= 4) {
        long count = 0;
        if (!number("BlockCount", count) || count < 0 || count > static_cast<long>(maxBlocks)) return Read::bad;
        v.blocks.resize(count);
        for (long i = 0; i < count; ++i) {
            auto& b = v.blocks[i];
            long rows = 0;
            if (!text(std::format("Block{}Name", i), b.name) || !number(std::format("Block{}Version", i), b.version) ||
                !number(std::format("Block{}Rows", i), rows) || rows < 0 || rows > static_cast<long>(maxBlockRows)) return Read::bad;
            b.rows.resize(rows);
            for (long j = 0; j < rows; ++j)
                if (!text(std::format("Block{}K{}", i, j), b.rows[j].first) || !text(std::format("Block{}V{}", i, j), b.rows[j].second)) return Read::bad;
        }
        // An inactive company is saved as nothing, so blocks it carries would be dropped by the next save: kept raw instead.
        if (!v.active() && !v.blocks.empty()) return Read::bad;
        // The writer's own size of this state, so what loads can be saved again (the text may be more compact than what write() makes of it).
        Measure size;
        if (!emit(size, v) || size.bytes > maxRawBytes) return Read::bad;
        const auto body = captureRaw(file);
        if (!body || !blockLinesOk(*body, v)) return Read::bad;
    }
    if (!valid(v)) return Read::bad;
    state = std::move(v);
    return Read::ok;
}

// The body of the [Career] block as it sits in the file (header line excluded), for write-back when it cannot be read. Only the block
// itself is bounded (whatever follows it may be any size); nullopt = the block is there but could not be kept (past maxRawBytes, or a
// short read). Absent block = empty body.
template<class File> std::optional<std::string> captureRaw(File& file, const char* block) {
    if (file.seekBlock(block) != 0) return std::string{};
    constexpr unsigned long chunk = 64 * 1024;
    const unsigned long end = file.getLength();
    unsigned long at = file.getLogicalPosition();
    std::string body;
    for (std::size_t line = 0;;) {
        // Classify every line that is in `body`: the block ends where the next block or the FITend terminator (close() appends it) begins.
        for (const bool eof = at >= end;;) {
            if (line > maxRawBytes) return std::nullopt;
            if (body.size() - line < 6 && !eof) break;                     // too little of this line to classify it yet
            if (body.compare(line, 1, "[") == 0 || body.compare(line, 6, "FITend") == 0) { body.resize(line); return body; }
            const auto eol = body.find('\n', line);
            if (eol == std::string::npos) {
                if (body.size() > maxRawBytes) return std::nullopt;         // this line alone already takes the block past the bound
                if (eof) return body;
                break;
            }
            line = eol + 1;
        }
        const unsigned long n = std::min(chunk, end - at);
        const std::size_t had = body.size();
        body.resize(had + n);
        if (file.read(at, reinterpret_cast<unsigned char*>(body.data() + had), static_cast<long>(n)) != static_cast<long>(n)) return std::nullopt;
        at += n;
    }
}

// Called once at the end of LogisticsData::save. `raw` is the unreadable block kept by the last load (empty when none); `rawLost` = the
// last load found one it could not keep (captureRaw nullopt).
template<class File> Save save(File& file, const State& state, std::string_view raw, bool rawLost = false) {
    if (state.active()) {
        if (!valid(state)) return Save::invalid;
        return write(file, state) ? Save::wrote : Save::io_error;
    }
    if (rawLost) return Save::raw_lost;
    if (raw.empty()) return Save::nothing;
    if (file.writeBlock("Career") != 12) return Save::io_error;
    return file.write(reinterpret_cast<unsigned char*>(const_cast<char*>(raw.data())), raw.size()) == static_cast<long>(raw.size()) ? Save::kept_raw : Save::io_error;
}
}

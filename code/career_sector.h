// The sector as data: systems, jumps and who holds a system when, read from a FIT text (data/career/sector/*.fit, data/career/clock.fit).
// Engine-free and pure; it reads with the FIT grammar of career_story.h.
#pragma once
#include "career_story.h"

#include <algorithm>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::career {
struct Date {
    long year = 0, month = 1, day = 1;
    auto operator<=>(const Date&) const = default;
};
// A row holds a system on [from, to): a missing From is the beginning of time, a missing To is forever.
struct HolderRow { std::string power; Date from{-1000000, 1, 1}, to{1000000, 1, 1}; bool sure = true; };
struct SideRow { std::string power, aim; long share = 0; Date from{-1000000, 1, 1}, to{1000000, 1, 1}; bool sure = true; };
struct SectorSystem {
    std::string id, name, text;
    long x = 0, y = 0;
    std::vector<std::string> tags;
    std::vector<HolderRow> holders;
    std::vector<SideRow> sides;
};
struct SectorRoute { std::string from, to; long days = 0, cost = 0; };
struct Sector {
    std::string id, name;
    std::vector<SectorSystem> systems;
    std::vector<SectorRoute> routes;
};
struct SectorClock { long startYear = 0, monthDays = 0, baseDays = 0, daysPerJump = 0, baseFare = 0, farePerJump = 0; };
struct SectorTravel { long days = 0, fare = 0; };

namespace sector_detail {
constexpr std::size_t maxSystems = 64;
constexpr long monthsPerYear = 12;

// YYYY or YYYY-MM-DD; a bare year is 1 January.
inline bool parseDate(std::string_view v, Date& out) {
    const auto digits = [](std::string_view s) { return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; }); };
    if (v.size() == 4 && digits(v)) { out = {std::stol(std::string(v)), 1, 1}; return true; }
    if (v.size() != 10 || v[4] != '-' || v[7] != '-' || !digits(v.substr(0, 4)) || !digits(v.substr(5, 2)) || !digits(v.substr(8, 2))) return false;
    out = {std::stol(std::string(v.substr(0, 4))), std::stol(std::string(v.substr(5, 2))), std::stol(std::string(v.substr(8, 2)))};
    return out.month >= 1 && out.month <= monthsPerYear && out.day >= 1 && out.day <= 31;
}
inline bool dateKey(const story_detail::Section& s, const char* key, Date& out) {
    const auto it = s.find(key);
    return it == s.end() || parseDate(it->second, out);
}
// `prefix` number [`mid` number] -> the numbers; false when the name is not of that shape.
inline bool splitName(std::string_view name, std::string_view prefix, std::string_view mid, long& a, long& b) {
    if (!name.starts_with(prefix)) return false;
    name.remove_prefix(prefix.size());
    const auto num = [&name](long& out) {
        std::size_t n = 0;
        while (n < name.size() && n < 6 && name[n] >= '0' && name[n] <= '9') ++n;
        if (n == 0) return false;
        out = std::stol(std::string(name.substr(0, n)));
        name.remove_prefix(n);
        return true;
    };
    if (!num(a)) return false;
    if (mid.empty()) return name.empty();
    if (!name.starts_with(mid)) return false;
    name.remove_prefix(mid.size());
    return num(b) && name.empty();
}
using Numbered = std::vector<std::pair<std::pair<long, long>, const story_detail::Section*>>;
inline Numbered collect(const story_detail::Sections& all, std::string_view prefix, std::string_view mid) {
    Numbered out;
    for (const auto& [name, section] : all) {
        long a = 0, b = 0;
        if (splitName(name, prefix, mid, a, b)) out.push_back({{a, b}, &section});
    }
    std::sort(out.begin(), out.end(), [](const auto& l, const auto& r) { return l.first < r.first; });
    return out;
}

// At every date a row begins or ends, the sides that stand there must make 100 and at most one may hold.
inline std::string checkSides(const SectorSystem& sys) {
    std::vector<Date> points;
    for (const auto& s : sys.sides) { points.push_back(s.from); points.push_back(s.to); }
    for (const Date& d : points) {
        long sum = 0, hold = 0, n = 0;
        for (const auto& s : sys.sides)
            if (s.from <= d && d < s.to) { sum += s.share; hold += story_detail::lower(s.aim) == "hold"; ++n; }
        if (n > 0 && sum != 100) return "System '" + sys.id + "': the Side shares do not add up to 100";
        if (hold > 1) return "System '" + sys.id + "': more than one Side has Aim = hold";
    }
    return {};
}
}   // namespace sector_detail

inline std::expected<Sector, std::string> readSector(std::string_view fitText) {
    using namespace sector_detail;
    using story_detail::text;
    using story_detail::number;
    const auto all = story_detail::parseFit(fitText);
    Sector out;
    if (const auto* head = story_detail::find(all, "Sector")) { out.id = text(*head, "id"); out.name = text(*head, "name"); }
    std::vector<long> numbers;   // the block number of each system, to attach its rows
    for (const auto& [key, section] : collect(all, "system", {})) {
        const std::string block = "[System" + std::to_string(key.first) + "]";
        if (out.systems.size() >= maxSystems) return std::unexpected(block + ": more than 64 systems");
        SectorSystem sys;
        sys.id = text(*section, "id"); sys.name = text(*section, "name"); sys.text = text(*section, "text");
        if (sys.id.empty()) return std::unexpected(block + ": Id is missing");
        if (std::any_of(out.systems.begin(), out.systems.end(), [&](const auto& o) { return o.id == sys.id; })) return std::unexpected(block + ": the system id '" + sys.id + "' is there twice");
        if (!number(*section, "x", sys.x) || !number(*section, "y", sys.y)) return std::unexpected(block + ": X and Y must be whole numbers");
        sys.tags = story_detail::list(text(*section, "tags"));
        out.systems.push_back(std::move(sys));
        numbers.push_back(key.first);
    }
    const auto systemOf = [&](long n) -> SectorSystem* {
        const auto it = std::find(numbers.begin(), numbers.end(), n);
        return it == numbers.end() ? nullptr : &out.systems[static_cast<std::size_t>(it - numbers.begin())];
    };
    for (const auto& [key, section] : collect(all, "system", "holder")) {
        const std::string block = "[System" + std::to_string(key.first) + "Holder" + std::to_string(key.second) + "]";
        SectorSystem* sys = systemOf(key.first);
        if (!sys) return std::unexpected(block + ": there is no such system");
        HolderRow row;
        row.power = text(*section, "power");
        if (!dateKey(*section, "from", row.from) || !dateKey(*section, "to", row.to) || !story_detail::flag(*section, "sure", row.sure)) return std::unexpected(block + ": From and To must be YYYY or YYYY-MM-DD, Sure true or false");
        if (row.from >= row.to) return std::unexpected(block + ": From must be before To");
        sys->holders.push_back(std::move(row));
    }
    for (const auto& [key, section] : collect(all, "system", "side")) {
        const std::string block = "[System" + std::to_string(key.first) + "Side" + std::to_string(key.second) + "]";
        SectorSystem* sys = systemOf(key.first);
        if (!sys) return std::unexpected(block + ": there is no such system");
        SideRow row;
        row.power = text(*section, "power"); row.aim = text(*section, "aim");
        if (!number(*section, "share", row.share) || row.share < 0 || row.share > 100) return std::unexpected(block + ": Share must be 0 to 100");
        if (!dateKey(*section, "from", row.from) || !dateKey(*section, "to", row.to) || !story_detail::flag(*section, "sure", row.sure)) return std::unexpected(block + ": From and To must be YYYY or YYYY-MM-DD, Sure true or false");
        if (row.from >= row.to) return std::unexpected(block + ": From must be before To");
        sys->sides.push_back(std::move(row));
    }
    for (const auto& sys : out.systems)
        if (const auto why = checkSides(sys); !why.empty()) return std::unexpected(why);
    for (const auto& [key, section] : collect(all, "route", {})) {
        const std::string block = "[Route" + std::to_string(key.first) + "]";
        SectorRoute r;
        r.from = text(*section, "from"); r.to = text(*section, "to");
        const auto known = [&](const std::string& id) { return std::any_of(out.systems.begin(), out.systems.end(), [&](const auto& s) { return s.id == id; }); };
        if (!known(r.from) || !known(r.to)) return std::unexpected(block + ": the route goes to a system that is not there");
        if (!number(*section, "days", r.days) || !number(*section, "cost", r.cost) || r.days < 1 || r.cost < 1) return std::unexpected(block + ": Days and Cost must be 1 or more");
        out.routes.push_back(std::move(r));
    }
    return out;
}

inline std::expected<SectorClock, std::string> readClock(std::string_view fitText) {
    const auto all = story_detail::parseFit(fitText);
    const auto* sec = story_detail::find(all, "Clock");
    if (!sec) return std::unexpected("[Clock] is missing");
    SectorClock c;
    const bool ok = story_detail::number(*sec, "startyear", c.startYear) && story_detail::number(*sec, "monthdays", c.monthDays) && story_detail::number(*sec, "basedays", c.baseDays)
        && story_detail::number(*sec, "daysperjump", c.daysPerJump) && story_detail::number(*sec, "basefare", c.baseFare) && story_detail::number(*sec, "fareperjump", c.farePerJump);
    if (!ok || c.startYear < 1 || c.monthDays < 1 || c.baseDays < 1 || c.daysPerJump < 1 || c.baseFare < 1 || c.farePerJump < 1) return std::unexpected("[Clock]: every number must be given and 1 or more");
    return c;
}

// The calendar date of a career day (day 0 = 1 January of StartYear; every month has MonthDays days; earlier days count back).
inline Date dateOfDay(const SectorClock& clock, long day) {
    const auto floorDiv = [](long a, long b) { return a / b - (a % b < 0 ? 1 : 0); };
    const long months = floorDiv(day, clock.monthDays);
    const long year = floorDiv(months, sector_detail::monthsPerYear);
    return {clock.startYear + year, months - year * sector_detail::monthsPerYear + 1, day - months * clock.monthDays + 1};
}
// The row whose span holds the day; a later row wins where rows overlap. nullptr when none does.
inline const HolderRow* holderOn(const SectorSystem& system, long day, const SectorClock& clock) {
    const Date d = dateOfDay(clock, day);
    const HolderRow* found = nullptr;
    for (const auto& row : system.holders) if (row.from <= d && d < row.to) found = &row;
    return found;
}
inline SectorTravel travel(const SectorClock& clock, long jumps) {
    return {clock.baseDays + clock.daysPerJump * jumps, clock.baseFare + clock.farePerJump * jumps};
}
}   // namespace mc2::career

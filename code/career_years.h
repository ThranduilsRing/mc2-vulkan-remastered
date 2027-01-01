// Years and stages of production (data/career/years.fit): one supply number per item and day, from one formula. Engine-free and pure: whole
// numbers only (thousandths), so two PCs agree; nothing in the game includes this header yet.
#pragma once
#include "career_sector.h"

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::career::years {
using i64 = std::int64_t;
constexpr i64 one = 1000;                       // full supply, price factor 1, chance 1
constexpr long defaultStartYear = 3062, lastYear = 3067;   // the calendar stops at the end of lastYear

enum class Stage { Experimental = 0, Limited, Full, Out };
enum class ItemClass { Ammo = 0, Weapon, Equipment, Mech };
enum class Mark { Book, Unsure, Rule };         // how sure a date is; the market prints a year only for Book
enum class Rank { Green, Regular, Elite };

struct StageRow { bool set = false; long month = 0; Mark mark = Mark::Rule; };   // month = year * 12 + month - 1
struct Item {
    std::string id, maker, fault;
    ItemClass cls = ItemClass::Weapon;
    std::array<StageRow, 4> stage;
};
struct Years {
    long startYear = defaultStartYear;
    std::array<i64, 4> target{30, 250, 1000, 50};   // by Stage
    std::array<i64, 4> half{8, 12, 18, 24};         // months, by ItemClass
    std::vector<Item> items;

    const Item* find(std::string_view id) const {
        for (const Item& it : items) if (it.id == id) return &it;
        return nullptr;
    }
    i64 supply(std::string_view id, long day) const;
    i64 outDecay(std::string_view id, long day) const;
};

namespace years_detail {
constexpr std::array<i64, 25> pow2Table{1000000, 971532, 943874, 917004, 890899, 865537, 840896, 816958, 793701, 771105, 749154, 727827, 707107,
                                        686977, 667420, 648420, 629961, 612027, 594604, 577676, 561231, 545254, 529732, 514651, 500000};
constexpr i64 stepsPerHalfLife = 24;

// 2^(-months / half) in millionths: whole half-lives by shifting, the rest by the 24-step table with a straight line between its steps.
constexpr i64 pow2Neg(i64 months, i64 half) {
    const i64 n = months * stepsPerHalfLife, span = stepsPerHalfLife * half;
    const i64 wholes = n / span, r = n % span, k = r / half, rem = r % half;
    if (wholes >= 20) return 0;
    return (pow2Table[k] + (pow2Table[k + 1] - pow2Table[k]) * rem / half) >> wholes;
}
constexpr i64 approach(i64 from, i64 level, i64 months, i64 half) { return level + (from - level) * pow2Neg(months, half) / 1000000; }
constexpr i64 clamp01(i64 v) { return v < 0 ? 0 : v > one ? one : v; }

// Gregorian, so 1 January always follows 31 December (Howard Hinnant's civil-date arithmetic).
constexpr i64 daysFromCivil(i64 y, i64 m, i64 d) {
    y -= m <= 2;
    const i64 era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
constexpr Date civilFromDays(i64 z) {
    z += 719468;
    const i64 era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const i64 mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    return {static_cast<long>(yoe + era * 400 + (m <= 2)), static_cast<long>(m), static_cast<long>(d)};
}
}   // namespace years_detail

// Day 0 is 1 January of the start year; days before it count back. Empty after 31 December of lastYear.
inline std::optional<Date> date(long day, long startYear = defaultStartYear) {
    const Date d = years_detail::civilFromDays(years_detail::daysFromCivil(startYear, 1, 1) + day);
    if (d.year > lastYear) return std::nullopt;
    return d;
}

inline i64 Years::supply(std::string_view id, long day) const {
    const Item* item = find(id);
    if (!item) return one;
    const Date d = date(day, startYear).value_or(Date{lastYear, 12, 31});
    const i64 m = static_cast<i64>(d.year) * 12 + d.month - 1, H = half[static_cast<int>(item->cls)];
    const bool always = !item->stage[0].set && !item->stage[1].set && !item->stage[2].set;   // no date for its coming: it was always there
    i64 s = 0, level = 0, at = 0;
    bool started = false;
    for (int k = 0; k < 4; ++k) {
        const StageRow& row = item->stage[k];
        if (!row.set || row.month > m) continue;
        if (started) s = years_detail::approach(s, level, row.month - at, H);
        else if (always) s = one;
        started = true;
        at = row.month;
        level = target[k];
    }
    if (!started) return always ? one : 0;
    return years_detail::clamp01(years_detail::approach(s, level, m - at, H));
}

// How far into old stock an item is, 0 to 1000: the same decay as its supply.
inline i64 Years::outDecay(std::string_view id, long day) const {
    const Item* item = find(id);
    if (!item || !item->stage[3].set) return 0;
    const Date d = date(day, startYear).value_or(Date{lastYear, 12, 31});
    const i64 m = static_cast<i64>(d.year) * 12 + d.month - 1;
    return m < item->stage[3].month ? 0 : one - years_detail::pow2Neg(m - item->stage[3].month, half[static_cast<int>(item->cls)]) / 1000;
}

// How likely it lies on the shelf here. place: 1 at the maker's home, 0.7 at a friend's, half for every three jumps, 0.1 at an enemy's;
// want: 0.7 while its maker is at war; known: 0.5 to 1.2 by standing. All in thousandths.
inline i64 shelf(i64 supply, i64 place, i64 want, i64 known) {
    const i64 reach = place * want * known / 1000000;
    return years_detail::clamp01(supply * (one - (one - reach) * (one - supply) / one) / one);
}
// Times the list price; out is outDecay.
inline i64 price(i64 supply, i64 out) {
    const i64 gap = one - supply;
    return (one + 1500 * gap * gap / 1000000) * (one - 400 * out / one) / one;
}
// The chance that an enemy unit has it where the planner may choose.
inline i64 carried(i64 supply, Rank rank) {
    const i64 gap = one - supply;
    if (rank == Rank::Elite) return one - gap * gap * gap / 1000000;
    return rank == Rank::Green ? supply * supply / one : supply;
}

namespace years_detail {
inline std::optional<long> parseMonth(std::string_view v) {   // YYYY-MM
    const auto digit = [&v](std::size_t i) { return v[i] >= '0' && v[i] <= '9'; };
    if (v.size() != 7 || v[4] != '-' || !digit(0) || !digit(1) || !digit(2) || !digit(3) || !digit(5) || !digit(6)) return std::nullopt;
    const long year = std::stol(std::string(v.substr(0, 4))), month = std::stol(std::string(v.substr(5, 2)));
    if (month < 1 || month > 12) return std::nullopt;
    return year * 12 + month - 1;
}
inline bool numberIn(const story_detail::Section& s, const char* key, i64 lo, i64 hi, i64& out) {
    const auto it = s.find(key);
    if (it == s.end()) return false;
    long v = 0;
    if (!story_detail::number(s, key, v)) return false;
    out = v;
    return out >= lo && out <= hi;
}
}   // namespace years_detail

// A broken file is refused with its reason (the row named); the caller then plays with a default Years: everything at full supply.
inline std::expected<Years, std::string> readYears(std::string_view text) {
    using namespace years_detail;
    const auto all = story_detail::parseFit(text);
    Years out;
    const auto* head = story_detail::find(all, "Constants");
    if (!head) return std::unexpected("[Constants] is missing");
    constexpr const char* targetKeys[4] = {"targetexperimental", "targetlimited", "targetfull", "targetout"};
    constexpr const char* halfKeys[4] = {"halfammo", "halfweapon", "halfequipment", "halfmech"};
    for (int i = 0; i < 4; ++i) {
        if (!numberIn(*head, targetKeys[i], 0, one, out.target[i])) return std::unexpected(std::string("[Constants]: ") + targetKeys[i] + " must be a number from 0 to 1000");
        if (!numberIn(*head, halfKeys[i], 1, 600, out.half[i])) return std::unexpected(std::string("[Constants]: ") + halfKeys[i] + " must be a number from 1 to 600");
    }
    int starts = 0;
    for (const auto& [name, sec] : all) {
        if (!name.starts_with("start")) continue;
        i64 year = 0, on = 0;
        if (!numberIn(sec, "year", 1, 9999, year) || !numberIn(sec, "on", 0, 1, on)) return std::unexpected("[" + name + "]: Year and On (0 or 1) must be given");
        if (on) { ++starts; out.startYear = static_cast<long>(year); }
    }
    if (starts != 1) return std::unexpected("exactly one [Start] row must be On");
    constexpr const char* stageKeys[4] = {"experimental", "limited", "full", "out"};
    constexpr const char* classNames[4] = {"ammo", "weapon", "equipment", "mech"};
    for (const auto& [name, sec] : all) {
        if (!name.starts_with("item")) continue;
        const auto fail = [&name, &sec](const std::string& why) { return std::unexpected("[" + name + "] " + story_detail::text(sec, "id") + ": " + why); };
        Item item;
        item.id = story_detail::text(sec, "id");
        if (item.id.empty()) return fail("Id is missing");
        if (out.find(item.id)) return fail("the Id stands twice");
        const std::string cls = story_detail::text(sec, "class");
        int c = 0;
        while (c < 4 && cls != classNames[c]) ++c;
        if (c == 4) return fail("Class must be ammo, weapon, equipment or mech");
        item.cls = static_cast<ItemClass>(c);
        item.maker = story_detail::text(sec, "maker");
        item.fault = story_detail::text(sec, "fault");
        long last = -1;
        for (int k = 0; k < 4; ++k) {
            const auto it = sec.find(stageKeys[k]);
            if (it == sec.end()) {
                if (sec.contains(std::string(stageKeys[k]) + "mark")) return fail(std::string(stageKeys[k]) + "Mark stands without its date");
                continue;
            }
            const auto month = parseMonth(it->second);
            if (!month) return fail(std::string(stageKeys[k]) + " must be YYYY-MM");
            if (*month <= last) return fail(std::string(stageKeys[k]) + " is not after the stage before it");
            const std::string mark = story_detail::text(sec, (std::string(stageKeys[k]) + "mark").c_str());
            if (mark != "book" && mark != "unsure" && mark != "rule") return fail(std::string(stageKeys[k]) + " needs a mark: book, unsure or rule");
            item.stage[k] = {true, *month, mark == "book" ? Mark::Book : mark == "unsure" ? Mark::Unsure : Mark::Rule};
            last = *month;
        }
        out.items.push_back(std::move(item));
    }
    return out;
}
}   // namespace mc2::career::years

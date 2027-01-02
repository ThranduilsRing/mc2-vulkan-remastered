// Threat level of a star system as pure rules (data/career/threat.fit): every side has a figure, the BV it puts into one mission on average,
// and the level is the mean of the two primary combatants. Whole numbers only (64-bit: a BV times a percent times a rate must not wrap).
// Every function that moves a figure also returns the terms that moved it, for the result page. Nothing here is stored or drawn;
// toRows/fromRows give the figures of one system as text rows.
#pragma once
#include "career_story.h"

#include <array>
#include <charconv>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::career::threat {

using Num = std::int64_t;

struct Step { Num from = 0; std::string name; };
struct Params {
    std::vector<Step> steps;                                        // ascending from
    Num scatterLow = 60, scatterMid = 100, scatterHigh = 150;       // percent of the opposing side's figure
    Num payTenthsPerPoint = 35, bonusMin = 80, bonusMax = 160;
    Num exhaustPercent = 50, exhaustMissions = 6;
    Num reinforceBelow = 60, reinforceAdd = 25, delayMin = 20, delayMax = 40;
    Num frontOver = 180, frontMonths = 2, frontCommitment = 20;
    Num growthPermille = 10, driftPermille = 20;
};

struct Side {
    Num power = 0;                  // the strength of its power this year
    Num figure = 0;                 // BV per mission
    Num commitment = 100;           // percent: how much of the power this system gets
    Num pendingDay = -1;            // absolute day the called-for reinforcements land; -1 none
    bool operator==(const Side&) const = default;
};
struct Sides {
    std::array<Side, 2> side;
    Num systemId = 0;
    Num lastMonth = -1;             // the month the monthly rules last ran for: a month is settled once
    Num leader = -1;                // the side over the front limit at the last settlement; -1 none
    Num farMonths = 0;              // consecutive settlements with that same side over the limit
    Num moved = 0;                  // 1 once the front has moved away
    bool operator==(const Sides&) const = default;
};
using Terms = std::vector<std::string>;

namespace detail {
// A whole number, decimal or 0x hex; nothing else in the value. Returns false when it is not one.
inline bool parseNum(std::string_view v, Num& out) {
    int base = 10;
    if (v.starts_with("0x") || v.starts_with("0X")) { v.remove_prefix(2); base = 16; }
    const auto r = std::from_chars(v.data(), v.data() + v.size(), out, base);
    return r.ec == std::errc() && r.ptr == v.data() + v.size();
}
inline const story_detail::Section& part(const story_detail::Sections& all, const char* name) {
    static const story_detail::Section none;
    const auto it = all.find(name);
    return it == all.end() ? none : it->second;
}
// A missing key keeps `value`; a present one that is not a whole number is an error.
inline bool read(const story_detail::Section& s, const char* key, Num& value, std::string& error) {
    const auto it = s.find(key);
    if (it == s.end()) return true;
    if (parseNum(it->second, value)) return true;
    error = std::string("threat: not a whole number: ") + key + " = " + it->second;
    return false;
}
inline std::string term(const char* what, Num side, Num change, const std::string& why) {
    return std::string(what) + ": side " + std::to_string(side) + (change < 0 ? " " : " +") + std::to_string(change) + " (" + why + ")";
}
inline std::uint64_t mix(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
}

inline std::expected<Params, std::string> readThreat(std::string_view text) {
    const auto all = story_detail::parseFit(text);
    Params p;
    std::string error;
    const auto& steps = detail::part(all, "steps");
    Num count = 0;
    if (!detail::read(steps, "count", count, error)) return std::unexpected(error);
    for (Num i = 1; i <= count; ++i) {
        const std::string key = "step" + std::to_string(i);
        const auto name = steps.find(key + "name");
        if (name == steps.end()) return std::unexpected("threat: missing " + key + "name");
        Step st{0, name->second};
        if (!detail::read(steps, (key + "from").c_str(), st.from, error)) return std::unexpected(error);
        if (!p.steps.empty() && st.from <= p.steps.back().from) return std::unexpected("threat: steps not ascending at " + key);
        p.steps.push_back(st);
    }
    if (p.steps.empty()) return std::unexpected("threat: no steps");
    const auto& sc = detail::part(all, "scatter");
    const auto& pay = detail::part(all, "pay");
    const auto& ex = detail::part(all, "exhaustion");
    const auto& re = detail::part(all, "reinforcements");
    const auto& fr = detail::part(all, "front");
    const auto& ti = detail::part(all, "time");
    if (!detail::read(sc, "lowpercent", p.scatterLow, error) || !detail::read(sc, "midpercent", p.scatterMid, error)
        || !detail::read(sc, "highpercent", p.scatterHigh, error) || !detail::read(pay, "tenthsperpoint", p.payTenthsPerPoint, error)
        || !detail::read(pay, "bonusminpercent", p.bonusMin, error) || !detail::read(pay, "bonusmaxpercent", p.bonusMax, error)
        || !detail::read(ex, "losssharepercent", p.exhaustPercent, error) || !detail::read(ex, "missions", p.exhaustMissions, error)
        || !detail::read(re, "belowpercent", p.reinforceBelow, error) || !detail::read(re, "addpercent", p.reinforceAdd, error)
        || !detail::read(re, "delaymindays", p.delayMin, error) || !detail::read(re, "delaymaxdays", p.delayMax, error)
        || !detail::read(fr, "overpercent", p.frontOver, error) || !detail::read(fr, "months", p.frontMonths, error)
        || !detail::read(fr, "commitmentpercent", p.frontCommitment, error)
        || !detail::read(ti, "growthpermilleperyear", p.growthPermille, error) || !detail::read(ti, "driftpermilleperday", p.driftPermille, error))
        return std::unexpected(error);
    const bool inRange = p.scatterLow >= 0 && p.scatterMid >= 0 && p.scatterHigh >= 0 && p.payTenthsPerPoint >= 0
        && p.bonusMin >= 0 && p.bonusMin <= p.bonusMax && p.exhaustPercent >= 0 && p.exhaustPercent <= 100 && p.exhaustMissions >= 1
        && p.reinforceBelow >= 0 && p.reinforceAdd >= 0 && p.delayMin >= 0 && p.delayMin <= p.delayMax
        && p.frontOver >= 100 && p.frontMonths >= 1 && p.frontCommitment >= 0 && p.frontCommitment <= 100
        && p.growthPermille >= 0 && p.driftPermille >= 0 && p.driftPermille <= 1000;
    if (!inRange) return std::unexpected("threat: a value is out of range");
    return p;
}

inline Num level(const Side& a, const Side& b) { return (a.figure + b.figure) / 2; }
inline Num level(const Sides& s) { return level(s.side[0], s.side[1]); }

inline const std::string& step(const Params& p, Num level) {
    std::size_t at = 0;
    for (std::size_t i = 0; i < p.steps.size(); ++i) if (level >= p.steps[i].from) at = i;
    return p.steps[at].name;
}

// A side lost `destroyedBv`: it carries that share of the loss over its next missions, taken from its figure.
inline Terms afterMission(Sides& s, Num destroyedBv, int ofSide, const Params& p) {
    Terms terms;
    const int i = ofSide ? 1 : 0;
    Side& side = s.side[i];
    const Num loss = destroyedBv > 0 ? destroyedBv * p.exhaustPercent / (100 * p.exhaustMissions) : 0;
    const Num taken = loss < side.figure ? loss : side.figure;
    if (taken > 0) {
        side.figure -= taken;
        terms.push_back(detail::term("exhaustion", i, -taken, std::to_string(p.exhaustPercent) + " percent of " + std::to_string(destroyedBv) + " lost, over " + std::to_string(p.exhaustMissions) + " missions"));
    }
    return terms;
}

// The day a call for help lands: 20 to 40 days later, fixed by the seed, the system and the side so that a second call gives the same day.
inline Num reinforceDelay(const Params& p, std::uint64_t seed, Num systemId, int ofSide) {
    const std::uint64_t h = detail::mix(detail::mix(seed) ^ (static_cast<std::uint64_t>(systemId) << 1 | (ofSide ? 1u : 0u)));
    return p.delayMin + static_cast<Num>(h % static_cast<std::uint64_t>(p.delayMax - p.delayMin + 1));
}

// Reinforcements whose day has come land, once; an overdue landing keeps its scheduled day in the term.
inline Terms arrivals(Sides& s, Num day, const Params& p) {
    Terms terms;
    for (int i = 0; i < 2; ++i) {
        Side& side = s.side[i];
        if (side.pendingDay < 0 || day < side.pendingDay) continue;
        const Num add = side.power * p.reinforceAdd / 100;
        side.figure += add;
        terms.push_back(detail::term("reinforcements", i, add, "landed, due day " + std::to_string(side.pendingDay)));
        side.pendingDay = -1;
    }
    return terms;
}

// A settlement on absolute `day` in month `month`. Arrivals run on every call; the rest (calls for help, the front check, yearly growth) runs
// once per month, so a second call in a month changes nothing more. The front dying down lowers the commitments; the holder is not touched.
inline Terms monthly(Sides& s, Num month, Num day, std::uint64_t seed, const Params& p) {
    Terms terms = arrivals(s, day, p);
    if (month <= s.lastMonth) return terms;
    const bool consecutive = month == s.lastMonth + 1;
    s.lastMonth = month;
    if (!s.moved) {
        for (int i = 0; i < 2; ++i) {
            Side& side = s.side[i];
            const Side& other = s.side[1 - i];
            if (side.pendingDay >= 0 || side.power <= 0 || side.figure * 100 >= other.figure * p.reinforceBelow) continue;
            side.pendingDay = day + reinforceDelay(p, seed, s.systemId, i);
            terms.push_back(detail::term("call for help", i, 0, "under " + std::to_string(p.reinforceBelow) + " percent, lands on day " + std::to_string(side.pendingDay)));
        }
        const Side& a = s.side[0];
        const Side& b = s.side[1];
        const Num leader = a.figure * 100 > b.figure * p.frontOver ? 0 : b.figure * 100 > a.figure * p.frontOver ? 1 : -1;
        s.farMonths = leader < 0 ? 0 : (leader == s.leader && consecutive ? s.farMonths + 1 : 1);
        s.leader = leader;
        if (leader >= 0 && s.farMonths >= p.frontMonths) {
            for (Side& side : s.side) side.commitment = p.frontCommitment;
            s.moved = 1;
            terms.push_back(detail::term("front moves away", leader, 0, "over " + std::to_string(p.frontOver) + " percent for " + std::to_string(s.farMonths) + " settlements"));
        }
    }
    if (month > 0 && month % 12 == 0) {
        for (int i = 0; i < 2; ++i) {
            const Num grow = s.side[i].power * p.growthPermille / 1000;
            s.side[i].power += grow;
            terms.push_back(detail::term("growth", i, grow, "a year"));
        }
    }
    return terms;
}

// With no fight, each figure drifts toward power x commitment, a part of the gap per day; a gap too small for a whole step closes by one,
// so the figure reaches its target.
inline Terms drift(Sides& s, Num days, const Params& p) {
    Terms terms;
    for (int i = 0; i < 2; ++i) {
        Side& side = s.side[i];
        const Num before = side.figure, target = side.power * side.commitment / 100;
        for (Num d = 0; d < days && side.figure != target; ++d) {
            const Num gap = target - side.figure;
            Num move = gap * p.driftPermille / 1000;
            if (move == 0 && p.driftPermille > 0) move = gap > 0 ? 1 : -1;
            side.figure += move;
        }
        if (side.figure != before) terms.push_back(detail::term("drift", i, side.figure - before, std::to_string(days) + " days toward " + std::to_string(target)));
    }
    return terms;
}

// The employer's side pays more the stronger its enemy is: the enemy's figure over the employer's, in percent, kept in bounds.
inline Num sideBonus(const Params& p, Num enemy, Num employer) {
    if (employer <= 0) return p.bonusMax;
    const Num pct = enemy * 100 / employer;
    return pct < p.bonusMin ? p.bonusMin : pct > p.bonusMax ? p.bonusMax : pct;
}
// C-bills for a target of `targetBv`; the bonus is a percent (100 = none).
inline Num pay(const Params& p, Num targetBv, Num bonusPercent) { return targetBv * p.payTenthsPerPoint * bonusPercent / 1000; }

// The three targets an offer list scatters around the opposing side's figure.
inline std::array<Num, 3> scatter(const Params& p, Num enemyFigure) {
    return {enemyFigure * p.scatterLow / 100, enemyFigure * p.scatterMid / 100, enemyFigure * p.scatterHigh / 100};
}

inline std::vector<std::string> toRows(const Sides& s) {
    std::vector<std::string> rows{"system " + std::to_string(s.systemId), "month " + std::to_string(s.lastMonth), "leader " + std::to_string(s.leader),
                                  "far " + std::to_string(s.farMonths), "moved " + std::to_string(s.moved)};
    for (int i = 0; i < 2; ++i) {
        const Side& x = s.side[i];
        rows.push_back("side" + std::to_string(i) + " " + std::to_string(x.power) + " " + std::to_string(x.figure) + " " + std::to_string(x.commitment) + " " + std::to_string(x.pendingDay));
    }
    return rows;
}
// Exactly one of each row, every field a whole number, nothing after it.
inline std::expected<Sides, std::string> fromRows(const std::vector<std::string>& rows) {
    Sides s;
    unsigned seen = 0;
    for (const std::string& row : rows) {
        std::vector<Num> f;
        std::string_view rest = row;
        const auto sp = rest.find(' ');
        const std::string_view name = rest.substr(0, sp);
        rest = sp == std::string_view::npos ? std::string_view() : rest.substr(sp + 1);
        while (!rest.empty()) {
            const auto cut = rest.find(' ');
            Num v = 0;
            if (!detail::parseNum(rest.substr(0, cut), v)) return std::unexpected("threat: bad row: " + row);
            f.push_back(v);
            rest = cut == std::string_view::npos ? std::string_view() : rest.substr(cut + 1);
        }
        unsigned bit = 0;
        std::size_t fields = 1;
        Num* one = nullptr;
        if (name == "system") { bit = 1; one = &s.systemId; }
        else if (name == "month") { bit = 2; one = &s.lastMonth; }
        else if (name == "leader") { bit = 4; one = &s.leader; }
        else if (name == "far") { bit = 8; one = &s.farMonths; }
        else if (name == "moved") { bit = 16; one = &s.moved; }
        else if (name == "side0" || name == "side1") { bit = name == "side0" ? 32 : 64; fields = 4; }
        else return std::unexpected("threat: unknown row: " + row);
        if ((seen & bit) || f.size() != fields) return std::unexpected("threat: duplicate or short row: " + row);
        seen |= bit;
        if (one) *one = f[0];
        else s.side[name == "side1" ? 1 : 0] = {f[0], f[1], f[2], f[3]};
    }
    if (seen != 127) return std::unexpected("threat: rows incomplete");
    return s;
}

}   // namespace mc2::career::threat

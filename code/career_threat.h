// Threat level of a star system as pure rules (data/career/threat.fit): every side has a figure, the BV it puts into one mission on average,
// and the level is the mean of the two primary combatants. Whole numbers only. Every function that moves a figure also returns the terms that
// moved it, for the result page. Nothing here is stored or drawn; toRows/fromRows give the figures of one system as text rows.
#pragma once
#include "career_story.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::career::threat {

struct Step { long from = 0; std::string name; };
struct Params {
    std::vector<Step> steps;                                        // ascending from
    long scatterLow = 60, scatterMid = 100, scatterHigh = 150;      // percent of the opposing side's figure
    long payTenthsPerPoint = 35, bonusMin = 80, bonusMax = 160;
    long exhaustPercent = 50, exhaustMissions = 6;
    long reinforceBelow = 60, reinforceAdd = 25, delayMin = 20, delayMax = 40;
    long frontOver = 180, frontMonths = 2, frontCommitment = 20;
    long growthPermille = 10, driftPermille = 20;
};

struct Side {
    long power = 0;                 // the strength of its power this year
    long figure = 0;                // BV per mission
    long commitment = 100;          // percent: how much of the power this system gets
    long pendingDay = -1;           // absolute day the called-for reinforcements land; -1 none
    bool operator==(const Side&) const = default;
};
struct Sides {
    std::array<Side, 2> side;
    long systemId = 0;
    long farMonths = 0;             // monthly settlements running with one side over the front limit
    bool operator==(const Sides&) const = default;
};
using Terms = std::vector<std::string>;

namespace detail {
inline long num(const story_detail::Section& s, const char* key, long fallback) {
    const auto it = s.find(key);
    return it == s.end() ? fallback : std::strtol(it->second.c_str(), nullptr, 10);
}
inline const story_detail::Section& part(const story_detail::Sections& all, const char* name) {
    static const story_detail::Section none;
    const auto it = all.find(name);
    return it == all.end() ? none : it->second;
}
inline std::string term(const char* what, long side, long change, const std::string& why) {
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
    const auto& steps = detail::part(all, "steps");
    const long count = detail::num(steps, "count", 0);
    for (long i = 1; i <= count; ++i) {
        const std::string key = "step" + std::to_string(i);
        const auto name = steps.find(key + "name");
        if (name == steps.end()) return std::unexpected("threat: missing " + key + "name");
        p.steps.push_back({detail::num(steps, (key + "from").c_str(), 0), name->second});
        if (i > 1 && p.steps[i - 1].from <= p.steps[i - 2].from) return std::unexpected("threat: steps not ascending at " + key);
    }
    if (p.steps.empty()) return std::unexpected("threat: no steps");
    const auto& sc = detail::part(all, "scatter");
    p.scatterLow = detail::num(sc, "lowpercent", p.scatterLow);
    p.scatterMid = detail::num(sc, "midpercent", p.scatterMid);
    p.scatterHigh = detail::num(sc, "highpercent", p.scatterHigh);
    const auto& pay = detail::part(all, "pay");
    p.payTenthsPerPoint = detail::num(pay, "tenthsperpoint", p.payTenthsPerPoint);
    p.bonusMin = detail::num(pay, "bonusminpercent", p.bonusMin);
    p.bonusMax = detail::num(pay, "bonusmaxpercent", p.bonusMax);
    const auto& ex = detail::part(all, "exhaustion");
    p.exhaustPercent = detail::num(ex, "losssharepercent", p.exhaustPercent);
    p.exhaustMissions = detail::num(ex, "missions", p.exhaustMissions);
    const auto& re = detail::part(all, "reinforcements");
    p.reinforceBelow = detail::num(re, "belowpercent", p.reinforceBelow);
    p.reinforceAdd = detail::num(re, "addpercent", p.reinforceAdd);
    p.delayMin = detail::num(re, "delaymindays", p.delayMin);
    p.delayMax = detail::num(re, "delaymaxdays", p.delayMax);
    const auto& fr = detail::part(all, "front");
    p.frontOver = detail::num(fr, "overpercent", p.frontOver);
    p.frontMonths = detail::num(fr, "months", p.frontMonths);
    p.frontCommitment = detail::num(fr, "commitmentpercent", p.frontCommitment);
    const auto& ti = detail::part(all, "time");
    p.growthPermille = detail::num(ti, "growthpermilleperyear", p.growthPermille);
    p.driftPermille = detail::num(ti, "driftpermilleperday", p.driftPermille);
    if (p.exhaustMissions < 1 || p.delayMax < p.delayMin || p.delayMin < 0) return std::unexpected("threat: bad exhaustion or delay values");
    return p;
}

inline long level(const Side& a, const Side& b) { return (a.figure + b.figure) / 2; }
inline long level(const Sides& s) { return level(s.side[0], s.side[1]); }

inline const std::string& step(const Params& p, long level) {
    std::size_t at = 0;
    for (std::size_t i = 0; i < p.steps.size(); ++i) if (level >= p.steps[i].from) at = i;
    return p.steps[at].name;
}

// A side lost `destroyedBv`: it carries that share of the loss over its next missions, taken from its figure.
inline Terms afterMission(Sides& s, long destroyedBv, int ofSide, const Params& p) {
    Terms terms;
    Side& side = s.side[ofSide ? 1 : 0];
    const long loss = destroyedBv > 0 ? destroyedBv * p.exhaustPercent / (100 * p.exhaustMissions) : 0;
    if (loss > 0) {
        side.figure -= loss;
        if (side.figure < 0) side.figure = 0;
        terms.push_back(detail::term("exhaustion", ofSide ? 1 : 0, -loss, std::to_string(p.exhaustPercent) + " percent of " + std::to_string(destroyedBv) + " lost, over " + std::to_string(p.exhaustMissions) + " missions"));
    }
    return terms;
}

// The day a call for help lands: 20 to 40 days later, fixed by the seed, the system and the side so that a second call gives the same day.
inline long reinforceDelay(const Params& p, std::uint64_t seed, long systemId, int ofSide) {
    const std::uint64_t h = detail::mix(detail::mix(seed) ^ (static_cast<std::uint64_t>(systemId) << 1 | (ofSide ? 1u : 0u)));
    return p.delayMin + static_cast<long>(h % static_cast<std::uint64_t>(p.delayMax - p.delayMin + 1));
}

// Reinforcements whose day has come land, once.
inline Terms arrivals(Sides& s, long day, const Params& p) {
    Terms terms;
    for (int i = 0; i < 2; ++i) {
        Side& side = s.side[i];
        if (side.pendingDay < 0 || day < side.pendingDay) continue;
        const long add = side.power * p.reinforceAdd / 100;
        side.figure += add;
        side.pendingDay = -1;
        terms.push_back(detail::term("reinforcements", i, add, "landed on day " + std::to_string(day)));
    }
    return terms;
}

// The monthly settlement on absolute `day` in month `month`: arrivals, then calls for help, then the front check, then the yearly growth.
// The front dying down lowers the commitments; the holder of the system is not touched.
inline Terms monthly(Sides& s, long month, long day, std::uint64_t seed, const Params& p) {
    Terms terms = arrivals(s, day, p);
    for (int i = 0; i < 2; ++i) {
        Side& side = s.side[i];
        const Side& other = s.side[1 - i];
        if (side.pendingDay >= 0 || side.power <= 0 || side.figure * 100 >= other.figure * p.reinforceBelow) continue;
        side.pendingDay = day + reinforceDelay(p, seed, s.systemId, i);
        terms.push_back(detail::term("call for help", i, 0, "under " + std::to_string(p.reinforceBelow) + " percent, lands on day " + std::to_string(side.pendingDay)));
    }
    const Side& a = s.side[0];
    const Side& b = s.side[1];
    if (a.figure * 100 > b.figure * p.frontOver || b.figure * 100 > a.figure * p.frontOver) {
        if (++s.farMonths >= p.frontMonths) {
            for (Side& side : s.side) side.commitment = p.frontCommitment;
            terms.push_back(detail::term("front moves away", 0, 0, "over " + std::to_string(p.frontOver) + " percent for " + std::to_string(s.farMonths) + " settlements"));
        }
    } else s.farMonths = 0;
    if (month > 0 && month % 12 == 0) {
        for (int i = 0; i < 2; ++i) {
            const long grow = s.side[i].power * p.growthPermille / 1000;
            s.side[i].power += grow;
            terms.push_back(detail::term("growth", i, grow, "a year"));
        }
    }
    return terms;
}

// With no fight, each figure drifts toward power x commitment, a part of the gap per day.
inline Terms drift(Sides& s, long days, const Params& p) {
    Terms terms;
    for (int i = 0; i < 2; ++i) {
        Side& side = s.side[i];
        const long before = side.figure, target = side.power * side.commitment / 100;
        for (long d = 0; d < days; ++d) side.figure += (target - side.figure) * p.driftPermille / 1000;
        if (side.figure != before) terms.push_back(detail::term("drift", i, side.figure - before, std::to_string(days) + " days toward " + std::to_string(target)));
    }
    return terms;
}

// The employer's side pays more the stronger its enemy is: the enemy's figure over the employer's, in percent, kept in bounds.
inline long sideBonus(const Params& p, long enemy, long employer) {
    if (employer <= 0) return p.bonusMax;
    const long pct = enemy * 100 / employer;
    return pct < p.bonusMin ? p.bonusMin : pct > p.bonusMax ? p.bonusMax : pct;
}
// C-bills for a target of `targetBv`; the bonus is a percent (100 = none).
inline long pay(const Params& p, long targetBv, long bonusPercent) { return targetBv * p.payTenthsPerPoint * bonusPercent / 1000; }

// The three targets an offer list scatters around the opposing side's figure.
inline std::array<long, 3> scatter(const Params& p, long enemyFigure) {
    return {enemyFigure * p.scatterLow / 100, enemyFigure * p.scatterMid / 100, enemyFigure * p.scatterHigh / 100};
}

inline std::vector<std::string> toRows(const Sides& s) {
    std::vector<std::string> rows{"system " + std::to_string(s.systemId), "far " + std::to_string(s.farMonths)};
    for (int i = 0; i < 2; ++i) {
        const Side& x = s.side[i];
        rows.push_back("side" + std::to_string(i) + " " + std::to_string(x.power) + " " + std::to_string(x.figure) + " " + std::to_string(x.commitment) + " " + std::to_string(x.pendingDay));
    }
    return rows;
}
inline std::expected<Sides, std::string> fromRows(const std::vector<std::string>& rows) {
    Sides s;
    int seen = 0;
    for (const std::string& row : rows) {
        const char* c = row.c_str();
        char* end = nullptr;
        if (row.starts_with("system ")) { s.systemId = std::strtol(c + 7, nullptr, 10); ++seen; }
        else if (row.starts_with("far ")) { s.farMonths = std::strtol(c + 4, nullptr, 10); ++seen; }
        else if (row.starts_with("side0 ") || row.starts_with("side1 ")) {
            Side& x = s.side[row[4] - '0'];
            x.power = std::strtol(c + 6, &end, 10);
            x.figure = std::strtol(end, &end, 10);
            x.commitment = std::strtol(end, &end, 10);
            x.pendingDay = std::strtol(end, &end, 10);
            ++seen;
        } else return std::unexpected("threat: unknown row: " + row);
    }
    if (seen != 4) return std::unexpected("threat: rows incomplete");
    return s;
}

}   // namespace mc2::career::threat

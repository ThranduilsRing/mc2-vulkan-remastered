#pragma once
// The offline check of the career's map catalogue: for every mission, which units the planner may change, how much battle value stands
// fixed, and the lowest and highest strength percent the planner can reach. Pure: the caller reads the files (code/career_catalog_check.cpp)
// and says what it could not find out; a missing battle value is reported as unknown and never put into a sum.
#include "career_catalog.h"
#include "career_remix.h"
#include "mission_facts.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace mc2::career::check {

// One mission to look at. text = nullopt: the file could not be read, readError says why.
struct Source {
    std::string pack, mission;   // pack "" = the base game
    std::optional<std::string> text;
    std::string readError;
    bool hasPak = true;
};

struct Ask {
    facts::Inputs inputs;
    std::optional<double> lightestOwned;   // tons of the lightest mech the company owns; none given = the own/lent column says so
    // The battle value of a part's mech as the calculator gives it; nullopt = not known offline.
    std::function<std::optional<std::uint32_t>(const facts::Unit&)> battleValue;
    std::vector<Candidate> candidates;     // what the planner may put in place of a free mech
};

struct Line {
    std::string pack, mission;
    bool listed = false;
    std::string why;   // why it is not listed
    bool read = false; // the facts below exist
    std::uint32_t free = 0, fixed = 0, unknown = 0;   // every part of the mission
    std::int64_t fixedBv = 0, eligibleBv = 0;          // known values only
    std::uint32_t unknownBv = 0;                       // enemy parts without a value: in no sum
    std::optional<std::int64_t> total, lowest, highest; // authored total and the reachable percent; none while a value is unknown
    std::string label;                                  // "closest possible" or "best found"
    std::string lance;                                  // own, lent or ?
};

inline std::int64_t percentOf(std::int64_t value, std::int64_t total) { return (value * 100 + total / 2) / total; }

inline Line checkOne(const Source& source, const Ask& ask) {
    Line line;
    line.pack = source.pack;
    line.mission = source.mission;
    if (!source.text) { line.why = "file cannot be read: " + source.readError; return line; }
    const MapFacts map = mapFacts(*source.text);
    line.why = mapRefusal(source.mission, map, source.hasPak);
    line.listed = line.why.empty();
    line.lance = !source.pack.empty() ? "lent" : !ask.lightestOwned ? "?" : map.dropLimit >= *ask.lightestOwned ? "own" : "lent";

    const facts::Facts f = facts::read(source.mission, *source.text, ask.inputs);
    line.read = true;
    std::vector<PlanUnit> units;
    for (const auto& u : f.units) {
        (u.verdict == facts::Verdict::Free ? line.free : u.verdict == facts::Verdict::Fixed ? line.fixed : line.unknown)++;
        PlanUnit p;
        p.unit = u;
        p.enemy = u.team != 0 && u.team != facts::kNone;
        if (const auto bv = ask.battleValue ? ask.battleValue(u) : std::nullopt) { p.battleValueKnown = true; p.battleValue = *bv; }
        p.combatMech = u.moverClass == facts::MoverClass::Mech;
        p.specialBrain = (u.bindings & static_cast<std::uint16_t>(facts::Binding::SpecialBrain)) != 0;
        p.capturable = (u.bindings & static_cast<std::uint16_t>(facts::Binding::Capturable)) != 0;
        p.dormantReinforcement = (u.bindings & static_cast<std::uint16_t>(facts::Binding::Dormant)) != 0 || !u.active;
        units.push_back(std::move(p));
    }
    const Plan low = plan(units, ask.candidates, 0), high = plan(units, ask.candidates, 100000);
    line.fixedBv = low.fixedBv + low.reinforcementBv;
    line.eligibleBv = low.eligibleBv;
    line.unknownBv = low.unknownParts;
    line.label = low.exhaustive && high.exhaustive ? "closest possible" : "best found";
    const std::int64_t total = line.fixedBv + line.eligibleBv;
    if (low.unknownParts == 0 && total > 0) {
        line.total = total;
        line.lowest = percentOf(low.achievedBv, total);
        line.highest = percentOf(high.achievedBv, total);
    }
    return line;
}

// A mission that cannot be read is a line of its own; the run goes on.
inline std::vector<Line> checkAll(std::span<const Source> sources, const Ask& ask) {
    std::vector<Line> lines;
    for (const auto& s : sources) lines.push_back(checkOne(s, ask));
    return lines;
}

inline std::string num(const std::optional<std::int64_t>& v) { return v ? std::to_string(*v) : std::string(); }

// One text row for a person.
inline std::string reportLine(const Line& l) {
    std::string s = (l.pack.empty() ? std::string("base") : l.pack) + "/" + l.mission + ": " + (l.listed ? "listed" : "not listed (" + l.why + ")");
    if (!l.read) return s;
    s += "; units free=" + std::to_string(l.free) + " fixed=" + std::to_string(l.fixed) + " unknown=" + std::to_string(l.unknown);
    s += "; bv fixed=" + std::to_string(l.fixedBv) + " eligible=" + std::to_string(l.eligibleBv) + " unknown-parts=" + std::to_string(l.unknownBv);
    s += l.lowest ? "; percent " + num(l.lowest) + ".." + num(l.highest) + " (" + l.label + ")" : "; percent unknown";
    return s + "; lance " + l.lance;
}

// The rows order 2400 reads: pack, mission, bv, lowest, highest; a number that is not known stays empty.
inline std::string tsvRow(const Line& l) {
    return l.pack + "\t" + l.mission + "\t" + num(l.total) + "\t" + num(l.lowest) + "\t" + num(l.highest) + "\n";
}

// The last line: how many missions can reach a strength, of those whose range is known.
inline std::string summaryLine(std::span<const Line> lines, std::int64_t lowTarget = 70, std::int64_t highTarget = 150) {
    std::size_t known = 0, low = 0, high = 0;
    for (const auto& l : lines) {
        if (!l.lowest || !l.highest) continue;
        ++known;
        if (*l.lowest <= lowTarget && lowTarget <= *l.highest) ++low;
        if (*l.lowest <= highTarget && highTarget <= *l.highest) ++high;
    }
    return "reach " + std::to_string(lowTarget) + "%: " + std::to_string(low) + ", reach " + std::to_string(highTarget) + "%: " + std::to_string(high) +
           " of " + std::to_string(known) + " missions with a known range (" + std::to_string(lines.size()) + " looked at)";
}

}   // namespace mc2::career::check

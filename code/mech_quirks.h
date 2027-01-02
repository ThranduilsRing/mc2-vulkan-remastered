// Mech quirks (data/career/mech_quirks.fit): every chassis has one good and one bad side, a few loadout lines one more pair, and a machine with a past
// a third. Engine-free and pure: whole numbers only, so two PCs agree. quirksOf adds the pairs up as signed integers in the unit of the effect's size
// and gives the two lines of the page; the battle value is corrected by the weights of the same pairs. Nothing in the fight reads this yet.
#pragma once
#include "career_story.h"

#include <charconv>
#include <cstdlib>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::mech_quirks {

// Positive = the effect's Up side (better aim, faster reload, sensors farther, falls less often, more heat room, thicker armour, more ammunition,
// torso farther, quicker and cheaper repair), negative = its Down side. Units are the effect's own: points, percent, heat, degrees.
struct Effects {
    int aimEnergy = 0, aimCannon = 0, aimMissile = 0, aimNear = 0, aimMid = 0, aimFar = 0, aimRunning = 0;
    int reloadEnergy = 0, reloadCannon = 0, reloadMissile = 0;
    int sensor = 0, fall = 0, heat = 0;
    int armourHead = 0, armourChest = 0, armourArms = 0, armourLegs = 0;
    int ammunition = 0, torso = 0, repair = 0;
    bool operator==(const Effects&) const = default;
};

struct Quirks {
    Effects effects;
    int battleTenths = 0;   // battle value correction in tenths of a percent
    std::string line;       // the chassis' own saying ("Come closer. Closer."), empty without a type
    std::string words;      // "better up close · worse at long range", a pair of the loadout line after a "; "
    bool operator==(const Quirks&) const = default;
};

struct EffectDef {
    std::string id, up, down;
    int size = 0, weight = 0, worth = 0;   // weight and worth in tenths of a percent of battle value
    int Effects::* field = nullptr;
};
struct Pair { int good = -1, bad = -1; };   // indices into Table::effects
struct ChassisRow { std::string file, line; Pair pair; };
struct VariantRow { std::string name, chassis; Pair pair; };
struct PastRow { std::string name; std::vector<Pair> pairs; };
struct PastId { int history = 0, pair = 0; };

using Log = std::function<void(const std::string&)>;

struct Table {
    std::vector<EffectDef> effects;
    std::vector<ChassisRow> chassis;
    std::vector<VariantRow> variants;
    std::vector<PastRow> pasts;
};

namespace detail {
inline constexpr std::pair<std::string_view, int Effects::*> kFields[] = {
    {"aimE", &Effects::aimEnergy}, {"aimB", &Effects::aimCannon}, {"aimM", &Effects::aimMissile}, {"near", &Effects::aimNear},
    {"mid", &Effects::aimMid}, {"far", &Effects::aimFar}, {"run", &Effects::aimRunning}, {"loadE", &Effects::reloadEnergy},
    {"loadB", &Effects::reloadCannon}, {"loadM", &Effects::reloadMissile}, {"eye", &Effects::sensor}, {"feet", &Effects::fall},
    {"heat", &Effects::heat}, {"shots", &Effects::ammunition}, {"torso", &Effects::torso}, {"head", &Effects::armourHead},
    {"chest", &Effects::armourChest}, {"arms", &Effects::armourArms}, {"legs", &Effects::armourLegs}, {"fix", &Effects::repair}};

inline std::string stem(std::string_view file) {   // "data/objects/BloodAsp.csv" -> "bloodasp"
    if (const auto slash = file.find_last_of("/\\"); slash != std::string_view::npos) file.remove_prefix(slash + 1);
    std::string out = mc2::career::story_detail::lower(std::string(file));
    if (out.size() > 4 && out.ends_with(".csv")) out.resize(out.size() - 4);
    return out;
}
inline std::optional<int> number(const mc2::career::story_detail::Section& s, const char* key) {
    const auto it = s.find(key);
    if (it == s.end()) return std::nullopt;
    int v = 0;
    const auto [end, ec] = std::from_chars(it->second.data(), it->second.data() + it->second.size(), v);
    if (ec != std::errc{} || end != it->second.data() + it->second.size()) return std::nullopt;
    return v;
}
inline int indexOf(const Table& t, const std::string& id) {
    for (std::size_t i = 0; i < t.effects.size(); ++i)
        if (t.effects[i].id == id) return static_cast<int>(i);
    return -1;
}
// The pair a section names under `good` and `bad`; false when an effect is unknown or both are the same one.
inline bool pairOf(const Table& t, const mc2::career::story_detail::Section& s, const std::string& good, const std::string& bad, Pair& out) {
    out = {indexOf(t, mc2::career::story_detail::text(s, good.c_str())), indexOf(t, mc2::career::story_detail::text(s, bad.c_str()))};
    return out.good >= 0 && out.bad >= 0 && out.good != out.bad;
}
inline std::string read(const std::string& text, Table& t) {
    namespace sd = mc2::career::story_detail;
    const sd::Sections all = sd::parseFit(text);
    const auto section = [&all](const std::string& name) -> const sd::Section* {
        const auto it = all.find(name);
        return it == all.end() ? nullptr : &it->second;
    };
    for (int i = 0; const sd::Section* s = section("effect" + std::to_string(i)); ++i) {
        EffectDef e;
        e.id = sd::text(*s, "id");
        e.up = sd::text(*s, "up");
        e.down = sd::text(*s, "down");
        for (const auto& [name, field] : kFields) if (name == e.id) e.field = field;
        const auto size = number(*s, "size"), weight = number(*s, "weight"), worth = number(*s, "worth");
        if (!e.field || !size || !weight || !worth || *size <= 0 || e.up.empty() || e.down.empty()) return "[Effect" + std::to_string(i) + "]: Id, Size, Weight, Worth, Up and Down must be given and the Id known";
        if (indexOf(t, e.id) >= 0) return "[Effect" + std::to_string(i) + "]: the Id " + e.id + " stands twice";
        e.size = *size; e.weight = *weight; e.worth = *worth;
        t.effects.push_back(std::move(e));
    }
    if (t.effects.empty()) return "no [Effect0]";
    for (int i = 0; const sd::Section* s = section("chassis" + std::to_string(i)); ++i) {
        ChassisRow c;
        c.file = stem(sd::text(*s, "file"));
        c.line = sd::text(*s, "line");
        if (c.file.empty() || !pairOf(t, *s, "good", "bad", c.pair)) return "[Chassis" + std::to_string(i) + "]: File, and a Good and a Bad that are two known effects";
        for (const ChassisRow& other : t.chassis) if (other.file == c.file) return "[Chassis" + std::to_string(i) + "]: " + c.file + " stands twice";
        t.chassis.push_back(std::move(c));
    }
    if (t.chassis.empty()) return "no [Chassis0]";
    for (int i = 0; const sd::Section* s = section("variant" + std::to_string(i)); ++i) {
        VariantRow v;
        v.name = sd::text(*s, "name");
        v.chassis = stem(sd::text(*s, "chassis"));
        bool known = false;
        for (const ChassisRow& c : t.chassis) known = known || c.file == v.chassis;
        if (v.name.empty() || !known || !pairOf(t, *s, "good", "bad", v.pair)) return "[Variant" + std::to_string(i) + "]: Name, a Chassis of the table, and a Good and a Bad that are two known effects";
        t.variants.push_back(std::move(v));
    }
    for (int i = 0; const sd::Section* s = section("past" + std::to_string(i)); ++i) {
        PastRow p;
        p.name = sd::text(*s, "name");
        for (int j = 0; s->contains("good" + std::to_string(j)); ++j) {
            Pair pair;
            if (!pairOf(t, *s, "good" + std::to_string(j), "bad" + std::to_string(j), pair)) return "[Past" + std::to_string(i) + "]: Good" + std::to_string(j) + " and Bad" + std::to_string(j) + " must be two known effects";
            p.pairs.push_back(pair);
        }
        if (p.name.empty() || p.pairs.empty()) return "[Past" + std::to_string(i) + "]: Name and at least one pair";
        t.pasts.push_back(std::move(p));
    }
    return {};
}
}  // namespace detail

// A bad file gives an empty table (no quirks) and one line to `log`.
inline Table readTable(std::string_view text, const Log& log) {
    Table t;
    if (const std::string why = detail::read(std::string(text), t); !why.empty()) {
        t = {};
        if (log) log("mech_quirks.fit: " + why + "; no mech has quirks");
    }
    return t;
}

// The sum of the type of `chassisFile` (a stock name, with or without directory and ".csv"), the loadout line named `variantName` of that chassis,
// and the past, if any. A past that repeats an effect already held is not applied: the file keeps its pairs apart, so it only happens by mistake.
inline Quirks quirksOf(const Table& t, std::string_view chassisFile, std::string_view variantName, std::optional<PastId> past = std::nullopt) {
    Quirks q;
    std::vector<int> held;
    const auto add = [&](const Pair& p) {
        const EffectDef& g = t.effects[static_cast<std::size_t>(p.good)];
        const EffectDef& b = t.effects[static_cast<std::size_t>(p.bad)];
        q.effects.*(g.field) += g.size;
        q.effects.*(b.field) -= b.size;
        q.battleTenths += g.weight - b.weight;
        if (!q.words.empty()) q.words += "; ";
        q.words += g.up + " \xC2\xB7 " + b.down;
        held.push_back(p.good);
        held.push_back(p.bad);
    };
    const std::string file = detail::stem(chassisFile);
    for (const ChassisRow& c : t.chassis)
        if (c.file == file) { add(c.pair); q.line = c.line; }
    for (const VariantRow& v : t.variants)
        if (v.chassis == file && v.name == variantName) add(v.pair);
    if (past && past->history >= 0 && static_cast<std::size_t>(past->history) < t.pasts.size()) {
        const PastRow& h = t.pasts[static_cast<std::size_t>(past->history)];
        if (past->pair >= 0 && static_cast<std::size_t>(past->pair) < h.pairs.size()) {
            const Pair& p = h.pairs[static_cast<std::size_t>(past->pair)];
            bool clash = false;
            for (int e : held) clash = clash || e == p.good || e == p.bad;
            if (!clash) add(p);
        }
    }
    return q;
}

// value x (1 + good - bad), rounded to the nearest whole number; no quirks gives the value back.
inline int corrected(int value, const Quirks& q) {
    const long long scaled = static_cast<long long>(value) * q.battleTenths;
    return value + static_cast<int>((scaled + (scaled >= 0 ? 500 : -500)) / 1000);
}

}  // namespace mc2::mech_quirks

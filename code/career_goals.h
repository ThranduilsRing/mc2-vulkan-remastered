// Pilot goals as data (data/career/goals.fit) and counters: what a settlement adds to one pilot's goal, when the pilot gives notice and when
// the goal ends with a choice. Engine-free and only counting: the caller fills PilotFacts from the roster and the contract, nothing here is
// stored or drawn. toRows/fromRows give one pilot's goal as text rows for a save block.
#pragma once
#include "career_story.h"

#include <algorithm>
#include <charconv>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mc2::career::goals {

enum class Count { mechKills, kills, missions, pay, standing, against, flownClass, streakNoDeath, salvage, winsHard, medals, funds, together };
enum class Stage { open = 0, warned = 1, ended = 2 };

struct Goal {
    std::string id, title, effect, end, line0, lineEnd;
    Count count = Count::missions;
    long target = 1, warnAt = 100, min = 0;     // min: the contract level (wins_hard) or the rank (medals) from which the count applies
    std::vector<std::string> choices, dislikes;
};

// The plain numbers a settlement knows of one pilot. Totals are what the game records of the pilot; "this contract" fields are zero for a
// pilot who did not fly it.
struct PilotFacts {
    long kills = 0, mechKills = 0, missions = 0, rank = 0, medals = 0, payReceived = 0, daysServed = 0;
    long mechKillLead = 0;          // the pilot's mech kills minus the best other pilot's in the company
    bool dead = false, flew = false, won = false;
    long level = 0;                 // level of the settled contract
    long opponent = -1;             // power id fought; -1 unknown
    long homeStanding = 0;          // standingPercent() of the standing with the pilot's home power
    long flownClass = 0;            // heaviest class flown this contract, 0 light .. 3 assault
    long companyDeaths = 0;         // pilots the company lost in this contract
    long funds = 0;                 // the company's C-bills after the settlement
    long salvage = 0;               // wrecks claimed this contract
    long partner = -1;              // id of the pilot flown beside, -1 none
    bool partnerGone = false;       // the goal's partner died or was dismissed
};

struct Progress {
    long value = 0, partner = -1;   // partner: the partner pilot (together) or the power fought (against); -1 not yet known
    Stage stage = Stage::open;
    bool lost = false;              // the partner is gone
};

struct Ending { bool done = false; std::string kind; std::vector<std::string> choices; };

// 2032 keeps standing from -5 to +5; the goal's 100 scale counts only the good side: +1 is 20, +5 is 100.
inline long standingPercent(long standing) { return std::clamp(standing, 0L, 5L) * 20; }

namespace detail {
inline std::vector<std::string> split(std::string_view s) {
    std::vector<std::string> out;
    while (!s.empty()) {
        const auto cut = s.find(',');
        const std::string_view one = story_detail::trim(s.substr(0, cut));
        if (!one.empty()) out.emplace_back(one);
        s = cut == std::string_view::npos ? std::string_view() : s.substr(cut + 1);
    }
    return out;
}
inline bool number(std::string_view s, long& v) {
    s = story_detail::trim(s);
    return !s.empty() && std::from_chars(s.data(), s.data() + s.size(), v).ec == std::errc{} ;
}
inline std::optional<Count> countOf(std::string_view n) {
    static constexpr std::pair<std::string_view, Count> names[] = {
        {"mechkills", Count::mechKills}, {"kills", Count::kills}, {"missions", Count::missions}, {"pay", Count::pay},
        {"standing", Count::standing}, {"against", Count::against}, {"class", Count::flownClass}, {"streak_nodeath", Count::streakNoDeath},
        {"salvage", Count::salvage}, {"wins_hard", Count::winsHard}, {"medals", Count::medals}, {"funds", Count::funds}, {"together", Count::together}};
    for (const auto& [name, c] : names) if (name == n) return c;
    return std::nullopt;
}
}

// A broken file is refused whole, with the block named: pilots then have no goal.
inline std::expected<std::vector<Goal>, std::string> readGoals(std::string_view text) {
    const auto all = story_detail::parseFit(text);
    std::vector<Goal> out;
    for (const auto& [name, s] : all) {
        if (!name.starts_with("goal")) continue;
        const auto get = [&](const char* k) { const auto it = s.find(k); return it == s.end() ? std::string() : it->second; };
        Goal g;
        g.id = get("id");
        g.title = get("title");
        g.effect = get("effect");
        g.end = get("end");
        g.line0 = get("line0");
        g.lineEnd = get("lineend");
        g.choices = detail::split(get("choices"));
        g.dislikes = detail::split(get("dislikes"));
        if (g.id.empty()) return std::unexpected(name + ": no Id");
        const auto c = detail::countOf(get("count"));
        if (!c) return std::unexpected(name + ": unknown Count \"" + get("count") + "\"");
        g.count = *c;
        if (!detail::number(get("target"), g.target) || g.target < 1) return std::unexpected(name + ": bad Target");
        if (!detail::number(get("warnat"), g.warnAt) || g.warnAt < 1 || g.warnAt > 100) return std::unexpected(name + ": bad WarnAt");
        if (s.contains("min") && !detail::number(get("min"), g.min)) return std::unexpected(name + ": bad Min");
        if (g.end != "stay" && g.end != "leave" && g.end != "ask" && g.end != "retire") return std::unexpected(name + ": unknown End \"" + g.end + "\"");
        for (const Goal& other : out) if (other.id == g.id) return std::unexpected(name + ": Id \"" + g.id + "\" used twice");
        out.push_back(std::move(g));
    }
    return out;
}

// True from the settlement before the end on (WarnAt percent of the target), and whenever the partner is gone. Never once the goal has ended.
inline bool warning(const Goal& g, const Progress& p) {
    return p.stage != Stage::ended && (p.lost || p.value * 100 >= g.warnAt * g.target);
}

// One settlement. A dead pilot counts nothing. The end needs a notice first: a settlement that jumps past the target gives the notice, and
// the choice comes with the next settlement.
inline void advance(const Goal& g, Progress& p, const PilotFacts& f) {
    if (f.dead || p.stage == Stage::ended) return;
    long v = p.value;
    switch (g.count) {
    case Count::mechKills: v = f.mechKills; if (f.mechKillLead <= 0) v = std::min(v, g.target - 1); break;
    case Count::kills: v = f.kills; break;
    case Count::missions: v = f.missions; break;
    case Count::pay: v = f.payReceived; break;
    case Count::standing: v = f.homeStanding; break;
    case Count::against:
        if (f.flew && f.opponent >= 0) {
            if (p.partner < 0) p.partner = f.opponent;
            if (f.opponent == p.partner) ++v;
        }
        break;
    case Count::flownClass: v = std::max(v, f.flownClass); break;
    case Count::streakNoDeath: if (f.flew) v = f.companyDeaths == 0 ? v + 1 : 0; break;
    case Count::salvage: v += f.salvage; break;
    case Count::winsHard: if (f.flew && f.won && f.level >= g.min) ++v; break;
    case Count::medals: v = f.medals; if (f.rank < g.min) v = std::min(v, g.target - 1); break;
    case Count::funds: v = std::max(v, f.funds); break;
    case Count::together:
        if (p.partner < 0) p.partner = f.partner;
        if (f.partnerGone) p.lost = true;
        else if (f.flew && f.partner >= 0 && f.partner == p.partner) ++v;
        break;
    }
    p.value = v;
    const bool due = v >= g.target || p.lost;
    if (due) p.stage = p.stage == Stage::open ? Stage::warned : Stage::ended;
    else p.stage = warning(g, p) ? Stage::warned : Stage::open;
}

inline Ending ended(const Goal& g, const Progress& p) {
    return p.stage == Stage::ended ? Ending{true, g.end, g.choices} : Ending{};
}

using Rows = std::vector<std::pair<std::string, std::string>>;
struct PilotGoal { std::string id; Progress progress; };

inline Rows toRows(const PilotGoal& x) {
    return {{"GoalId", x.id}, {"GoalProgress", std::to_string(x.progress.value)}, {"GoalStage", std::to_string(static_cast<int>(x.progress.stage))},
            {"GoalPartner", std::to_string(x.progress.partner)}, {"GoalLost", x.progress.lost ? "1" : "0"}};
}
// nullopt on a duplicate key, a malformed number, a stage outside 0..2 or no GoalId; a missing number is its default; other keys are not ours.
inline std::optional<PilotGoal> fromRows(const Rows& rows) {
    PilotGoal x;
    bool seen[5] = {};
    for (const auto& [key, text] : rows) {
        static constexpr std::string_view names[5] = {"GoalId", "GoalProgress", "GoalStage", "GoalPartner", "GoalLost"};
        for (int i = 0; i < 5; ++i) {
            if (key != names[i]) continue;
            if (seen[i]) return std::nullopt;
            seen[i] = true;
            if (i == 0) { x.id = text; continue; }
            long v = 0;
            if (text.empty() || std::from_chars(text.data(), text.data() + text.size(), v).ec != std::errc{} || std::string_view(text).find_first_not_of("-0123456789") != std::string_view::npos) return std::nullopt;
            if (i == 1) x.progress.value = v;
            else if (i == 2) { if (v < 0 || v > 2) return std::nullopt; x.progress.stage = static_cast<Stage>(v); }
            else if (i == 3) x.progress.partner = v;
            else { if (v < 0 || v > 1) return std::nullopt; x.progress.lost = v == 1; }
        }
    }
    if (x.id.empty()) return std::nullopt;
    return x;
}

}

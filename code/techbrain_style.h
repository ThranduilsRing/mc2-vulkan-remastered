#pragma once
// Unit AI styles: how one GROUP of computer-led units fights. Pure and engine free so the unit tests include it.
//
// WHAT: a style is a small set of values laid over the TechBrain layer (code/techbrain_layer.h). The layer's LEVEL says how well a unit
//   decides, its KIND what the machine can do, the STYLE what its side prefers: the range it keeps, whom it shoots first, whether it
//   joins fire on one target, how soon it loses heart, which tactics it favours and whether it fights one against one.
// WHERE: data/defs/ai/unit_styles.fit, our own file. One [Style.<name>] block each; a mod may add or replace blocks.
// WHO CHOOSES: a mission ([UnitAI] block: `st Team1 = "kurita"`) or, later, the career. No choice = the built-in style "default", whose
//   every value leaves the layer's decision exactly as it was. A style never changes a unit's stats.
// CREDIT: the idea of a doctrine per power and per Clan set as named presets of switches, the switches PreferredRange, FocusFire /
//   AvoidFocusFire, TargetHighValue, UseZellbrigen, BreakIfCheated and the tactic-weight table are Methuselas's design
//   (MC2R Brain & AI System 2.14, sections 5.1, 5.5, 5.7, 5.12, 6.2). The values and this reduced form are ours.
#include <cstdint>
#include <istream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "techbrain_layer.h"

namespace mc2::techbrain {

// The range a unit tries to hold. The numbers are the game's FireRangeType (code/tacordr.h); Keep leaves the order's own range alone.
enum class KeptRange : std::int8_t { Keep = -5, Optimal = -1, Short = 0, Medium = 1, Long = 2 };
// Whom a unit shoots first. Level = what its TechBrain level says; Spread = the enemy the fewest teammates already attack.
enum class StyleTarget : std::uint8_t { Level, Nearest, Weakest, Focus, Threat, Spread };

struct Style {
	std::string name = "default";
	KeptRange range = KeptRange::Keep;
	StyleTarget target = StyleTarget::Level;
	bool joinFire = true;          // false: never takes over the lance leader's or a neighbour's target
	float moraleLoss = 1.0f;       // x the level's morale loss: 0.5 holds twice as long, 0 never breaks
	float tactics[kTacticCount] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};   // x the level's tactic weights, tactic_table.h order
	bool duel = false;             // one against one (order 2102); read and kept, not yet acted on
};

inline constexpr int kMaxStyles = 32;
inline constexpr const char* kTacticKeys[kTacticCount] = {"None", "FlankLeft", "FlankRight", "FlankRear", "StopAndFire", "Turret", "Joust",
	"Indirect", "HullDown", "FightingWithdraw", "Pursue", "HitAndRun"};

// The level's target mode under a style. Spread has no level mode: the caller picks with pickSpread.
constexpr TargetMode targetMode(StyleTarget s, TargetMode level) {
	return s == StyleTarget::Nearest ? TargetMode::Nearest : s == StyleTarget::Weakest ? TargetMode::Weakest :
	       s == StyleTarget::Focus ? TargetMode::Focus : s == StyleTarget::Threat ? TargetMode::Threat : level;
}

// Spread: among the candidates within twice the nearest one's distance, the one the fewest teammates attack; ties keep the nearer.
inline int pickSpread(std::span<const Candidate> c) {
	const int n = static_cast<int>(c.size());
	if (n <= 0) return kNoTarget;
	const float reach = std::max(c[0].distance, 1.0f) * 2.0f;
	int best = 0;
	for (int i = 1; i < n && c[i].distance <= reach; ++i)
		if (c[i].attackers < c[best].attackers) best = i;
	return best;
}

inline int pickTargetStyled(std::span<const Candidate> c, TargetMode level, const Style& s) {
	return s.target == StyleTarget::Spread ? pickSpread(c) : pickTarget(c, targetMode(s.target, level));
}

// The level's tactic weights under a style, before the kind mask (maskWeights keeps StopAndFire when nothing is left).
inline void styleWeights(const float* level, const Style& s, float* out) {
	for (int i = 0; i < kTacticCount; ++i) out[i] = level[i] * s.tactics[i];
}

// ---- the data file -----------------------------------------------------------------------------------------------------------------------
// FIT text, one block per style:
//   [Style.kurita]
//   st Range = "short"            keep | optimal | short | medium | long
//   st Target = "weakest"         level | nearest | weakest | focus | threat | spread
//   b JoinFire = TRUE
//   f MoraleLoss = 0.7            0 .. 3
//   f Tactic.Joust = 2.0          0 .. 8, any of kTacticKeys
//   b Duel = FALSE
// A key that is not named keeps the default. Any unknown key, bad value, duplicate name or more than kMaxStyles blocks rejects the whole
// file with a message naming the line, so a typing error is never a silently different enemy.
struct StyleFile {
	std::vector<Style> styles;
	std::string error;   // empty = good
};

inline StyleFile readStyles(std::istream& input) {
	StyleFile out;
	const auto fail = [&](int lineNo, const std::string& why) { out.styles.clear(); out.error = "line " + std::to_string(lineNo) + ": " + why; return out; };
	std::string line;
	Style* cur = nullptr;
	int lineNo = 0;
	while (std::getline(input, line)) {
		++lineNo;
		if (const auto comment = line.find("//"); comment != std::string::npos) line.resize(comment);
		std::istringstream row(line);
		std::string type, key, equals, value, extra;
		if (!(row >> type) || type == "FITini" || type == "FITend") continue;
		if (type.front() == '[') {
			if (type.size() < 9 || type.compare(0, 7, "[Style.") != 0 || type.back() != ']') return fail(lineNo, "a block must be [Style.<name>]");
			const std::string name = type.substr(7, type.size() - 8);
			for (const Style& s : out.styles) if (s.name == name) return fail(lineNo, "style \"" + name + "\" is defined twice");
			if (static_cast<int>(out.styles.size()) >= kMaxStyles) return fail(lineNo, "more than 32 styles");
			out.styles.emplace_back();
			cur = &out.styles.back();
			cur->name = name;
			continue;
		}
		if (!cur) return fail(lineNo, "a value before the first [Style.<name>] block");
		if (!(row >> key >> equals >> value) || equals != "=" || (row >> extra)) return fail(lineNo, "expected: <type> <Key> = <value>");
		if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
		const auto real = [&](float lo, float hi) -> std::optional<float> {
			std::istringstream v(value); float f = 0; char rest = 0;
			if (!(v >> f) || (v >> rest) || !(f >= lo && f <= hi)) return std::nullopt;
			return f;
		};
		const auto flag = [&]() -> std::optional<bool> {
			if (value == "TRUE" || value == "true") return true;
			if (value == "FALSE" || value == "false") return false;
			return std::nullopt;
		};
		if (key == "Range" && type == "st") {
			if (value == "keep") cur->range = KeptRange::Keep; else if (value == "optimal") cur->range = KeptRange::Optimal;
			else if (value == "short") cur->range = KeptRange::Short; else if (value == "medium") cur->range = KeptRange::Medium;
			else if (value == "long") cur->range = KeptRange::Long; else return fail(lineNo, "Range must be keep, optimal, short, medium or long");
		} else if (key == "Target" && type == "st") {
			if (value == "level") cur->target = StyleTarget::Level; else if (value == "nearest") cur->target = StyleTarget::Nearest;
			else if (value == "weakest") cur->target = StyleTarget::Weakest; else if (value == "focus") cur->target = StyleTarget::Focus;
			else if (value == "threat") cur->target = StyleTarget::Threat; else if (value == "spread") cur->target = StyleTarget::Spread;
			else return fail(lineNo, "Target must be level, nearest, weakest, focus, threat or spread");
		} else if (key == "JoinFire" && type == "b") {
			const auto b = flag(); if (!b) return fail(lineNo, "JoinFire must be TRUE or FALSE"); cur->joinFire = *b;
		} else if (key == "Duel" && type == "b") {
			const auto b = flag(); if (!b) return fail(lineNo, "Duel must be TRUE or FALSE"); cur->duel = *b;
		} else if (key == "MoraleLoss" && type == "f") {
			const auto f = real(0.0f, 3.0f); if (!f) return fail(lineNo, "MoraleLoss must be 0 to 3"); cur->moraleLoss = *f;
		} else if (key.compare(0, 7, "Tactic.") == 0 && type == "f") {
			int slot = -1;
			for (int i = 0; i < kTacticCount; ++i) if (key.compare(7, std::string::npos, kTacticKeys[i]) == 0) slot = i;
			const auto f = real(0.0f, 8.0f);
			if (slot < 0) return fail(lineNo, "unknown tactic in \"" + key + "\"");
			if (!f) return fail(lineNo, key + " must be 0 to 8");
			cur->tactics[slot] = *f;
		} else {
			return fail(lineNo, "unknown key \"" + type + " " + key + "\"");
		}
	}
	return out;
}

// ---- engine side (code/techbrain_layer.cpp; not part of the pure tests) ------------------------------------------------------------------
// The style of a team for this mission; "default" when none was chosen or the name is unknown (logged once).
const Style& teamStyle(int team);
// Chooses a team's style by name. False when the name is not in the loaded file (the team keeps "default").
bool setTeamStyle(int team, std::string_view name);
// Mission start: every team back to "default".
void clearTeamStyles();

}  // namespace mc2::techbrain

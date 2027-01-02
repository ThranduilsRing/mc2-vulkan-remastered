#pragma once
// Unit AI tables: every number of the TechBrain layer's judgement in four named tables (sense, judge, choose, act), one data file and one
// digest. Pure and engine free so the unit tests include it.
//
// WHAT: the layer (code/techbrain_layer.h/.cpp) still uses its own constants; nothing calls these tables yet. A mod, a tuning program and a
//   learning program need the numbers as data, and two PCs of one match need one number that says "same tables": digest().
// FILE: data/defs/ai/unit_ai_tables.fit, 13 blocks: [Sense] [Judge] [Choose] [Level.0..3] [Kind.<name>] (five) [Act]. A key not named keeps
//   the built-in value; an unknown block or key, a value outside the range stated in forEachField, a key or block twice, a malformed or
//   non-finite number or a value of the wrong type rejects the whole file with the line number and leaves the caller's tables untouched.
// NOT TABLE VALUES (algorithmic bounds, fallbacks, hash inputs): the 8 candidate slots and 64 ally slots (array sizes; `candidates` only
//   lowers the first), the 1.0e9 "no enemy" distance, the 1.0e-3 length below which retreatPoint uses a fixed direction, the focus board's
//   64 notes, the spread window of 2.0 in techbrain_style.h (a style's own number), the tactic StopAndFire fallback of maskWeights, and
//   the tactic index order (tactic_table.h).
// SHARED: Sense::supportAlarm and Sense::noteAge are also read outside the layer body (kSupportAlarm by supportWithdraws, FocusBoard::kMaxAge
//   by the focus board and the save): the layer keeps reading its own constants until the wiring.
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cctype>
#include <cstring>
#include <istream>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include "tactic_table.h"
#include "techbrain_layer.h"

namespace mc2::techbrain {

struct SenseTable {
	float cluster = 600.0f;         // teammates within this range form the lance cluster
	int candidates = 8;             // enemy contacts considered per decision
	float attackerMemory = 5.0f;    // seconds an attacker of this unit stays a contact the layer may tune against
	float nearRadius = 800.0f;      // enemies within this range count as near for morale
	float noteAge = FocusBoard::kMaxAge;   // seconds a focus note stays valid
	float supportAlarm = kSupportAlarm;    // a threat within this range sends a support unit back to its post
};

struct JudgeTable {
	float steadyToShaken = 0.55f;       // Steady falls to Shaken below this morale
	float shakenToRetreat = 0.35f;      // Shaken falls to Retreating below this
	float shakenToSteady = 0.65f;       // Shaken rallies to Steady above this
	float retreatToRout = 0.15f;        // Retreating falls to Routed below this
	float retreatToShaken = 0.50f;      // Retreating rallies to Shaken above this
	float routToRetreat = 0.25f;        // Routed rallies to Retreating above this
	float leaderLoss = 0.25f;           // instant morale loss when the lance leader dies
	float mateLoss = 0.08f;             // instant morale loss per teammate destroyed
	float oddsPerHead = 0.1f;           // ceiling drop per enemy more than allies near
	float oddsMax = 0.3f;               // largest odds drop
	float ceilingBase = 0.25f;          // morale ceiling at zero effectiveness
	float ceilingSlope = 0.75f;         // ceiling gain per unit of effectiveness
	float courageStep = 0.02f;          // ceiling change per courage point away from the midpoint
	int courageMid = 5;                 // courage (0..10) that leaves the ceiling alone
	float fall = 0.5f;                  // morale lost per second while above the ceiling
	float recovery = 0.03f;             // morale gained per second while below it
	float recoveryPerCourage = 0.1f;    // recovery grows by this fraction per courage point
	float leaderPerSkill = 25.0f;       // leader score per gunnery plus piloting skill point
	float supportFleeMorale = 0.3f;     // a support unit's morale while a threat is near
	float supportCalmMorale = 1.0f;     // and while none is
};

struct ChooseTable {
	LevelParams level[kLevelCount] = {};
	KindPolicy kind[kKindCount] = {};
	float windowWide = 1.5f;         // Weakest and Focus look at candidates up to nearest x (1 + this)
	float windowThreat = 2.0f;       // Threat looks farther
	float weakerBy = 0.05f;          // Weakest needs this much less health to change the pick
	float threatHealthBase = 1.5f;   // Threat score = threat x (this - health)
	float distanceFloor = 1.0f;      // nearest distance is never taken below this in the window
};

struct ActTable {
	float routDistance = 500.0f;   // how far a retreating or routed unit runs from the threat
	float reorderSec = 4.0f;       // a retreat order is repeated after this
	float reactPollSec = 0.25f;    // a unit still waiting to react asks again after this
	float combatRange = 500.0f;    // enemy within this: the level's think period
	float alertRange = 1200.0f;    // enemy within this: alertFactor x the period
	float alertFactor = 2.0f;
	float idleFactor = 5.0f;       // beyond alertRange
};

struct Tables {
	SenseTable sense;
	JudgeTable judge;
	ChooseTable choose;
	ActTable act;
};

inline Tables builtIn() {
	Tables t;
	for (int i = 0; i < kLevelCount; ++i) t.choose.level[i] = kLevels[i];
	for (int i = 0; i < kKindCount; ++i) t.choose.kind[i] = kKinds[i];
	return t;
}

// Every field once, in declared order: the file keys, their ranges and the digest all come from this list.
// v(block, key, field, lo, hi): field is float&, int&, bool& or TargetMode& (const when T is const); lo and hi are ignored for bool and TargetMode.
template <class T, class V>
void forEachField(T& t, V&& v) {
	const auto f = [&](const std::string& b, const char* k, auto& x, float lo, float hi) { v(b, std::string(k), x, lo, hi); };
	f("Sense", "Cluster", t.sense.cluster, 0.0f, 5000.0f);
	f("Sense", "Candidates", t.sense.candidates, 1.0f, 8.0f);
	f("Sense", "AttackerMemory", t.sense.attackerMemory, 0.0f, 60.0f);
	f("Sense", "NearRadius", t.sense.nearRadius, 0.0f, 5000.0f);
	f("Sense", "NoteAge", t.sense.noteAge, 0.0f, 60.0f);
	f("Sense", "SupportAlarm", t.sense.supportAlarm, 0.0f, 5000.0f);
	f("Judge", "SteadyToShaken", t.judge.steadyToShaken, 0.0f, 1.0f);
	f("Judge", "ShakenToRetreat", t.judge.shakenToRetreat, 0.0f, 1.0f);
	f("Judge", "ShakenToSteady", t.judge.shakenToSteady, 0.0f, 1.0f);
	f("Judge", "RetreatToRout", t.judge.retreatToRout, 0.0f, 1.0f);
	f("Judge", "RetreatToShaken", t.judge.retreatToShaken, 0.0f, 1.0f);
	f("Judge", "RoutToRetreat", t.judge.routToRetreat, 0.0f, 1.0f);
	f("Judge", "LeaderLoss", t.judge.leaderLoss, 0.0f, 1.0f);
	f("Judge", "MateLoss", t.judge.mateLoss, 0.0f, 1.0f);
	f("Judge", "OddsPerHead", t.judge.oddsPerHead, 0.0f, 1.0f);
	f("Judge", "OddsMax", t.judge.oddsMax, 0.0f, 1.0f);
	f("Judge", "CeilingBase", t.judge.ceilingBase, 0.0f, 1.0f);
	f("Judge", "CeilingSlope", t.judge.ceilingSlope, 0.0f, 1.0f);
	f("Judge", "CourageStep", t.judge.courageStep, 0.0f, 0.2f);
	f("Judge", "CourageMid", t.judge.courageMid, 0.0f, 10.0f);
	f("Judge", "Fall", t.judge.fall, 0.0f, 10.0f);
	f("Judge", "Recovery", t.judge.recovery, 0.0f, 10.0f);
	f("Judge", "RecoveryPerCourage", t.judge.recoveryPerCourage, 0.0f, 1.0f);
	f("Judge", "LeaderPerSkill", t.judge.leaderPerSkill, 0.0f, 1000.0f);
	f("Judge", "SupportFleeMorale", t.judge.supportFleeMorale, 0.0f, 1.0f);
	f("Judge", "SupportCalmMorale", t.judge.supportCalmMorale, 0.0f, 1.0f);
	f("Choose", "WindowWide", t.choose.windowWide, 0.0f, 10.0f);
	f("Choose", "WindowThreat", t.choose.windowThreat, 0.0f, 10.0f);
	f("Choose", "WeakerBy", t.choose.weakerBy, 0.0f, 1.0f);
	f("Choose", "ThreatHealthBase", t.choose.threatHealthBase, 0.0f, 4.0f);
	f("Choose", "DistanceFloor", t.choose.distanceFloor, 0.001f, 1000.0f);
	for (int i = 0; i < kLevelCount; ++i) {
		auto& l = t.choose.level[i];
		const std::string b = "Level." + std::to_string(i);
		f(b, "ReactionSec", l.reactionSec, 0.0f, 30.0f);
		f(b, "Target", l.target, 0.0f, 0.0f);
		f(b, "CoordRadius", l.coordRadius, 0.0f, 5000.0f);
		f(b, "ThinkSec", l.thinkSec, 0.05f, 60.0f);
		f(b, "TacticRerollSec", l.tacticRerollSec, 0.0f, 120.0f);
		f(b, "MoraleScale", l.moraleScale, 0.0f, 3.0f);
		f(b, "CommandRadius", l.commandRadius, 0.0f, 5000.0f);
		for (int k = 0; k < kTacticCount; ++k) f(b, (std::string("Tactic.") + tactic_table::name(k)).c_str(), l.weights[k], 0.0f, 8.0f);
	}
	for (int i = 0; i < kKindCount; ++i) {
		auto& p = t.choose.kind[i];
		const std::string b = std::string("Kind.") + kKinds[i].name;
		f(b, "Attacks", p.attacks, 0.0f, 0.0f);
		f(b, "HoldsGround", p.holdsGround, 0.0f, 0.0f);
		f(b, "ReactionScale", p.reactionScale, 0.0f, 8.0f);
		f(b, "CoordScale", p.coordScale, 0.0f, 8.0f);
		for (int k = 0; k < kTacticCount; ++k) f(b, (std::string("Mask.") + tactic_table::name(k)).c_str(), p.tacticMask[k], 0.0f, 8.0f);
	}
	f("Act", "RoutDistance", t.act.routDistance, 0.0f, 5000.0f);
	f("Act", "ReorderSec", t.act.reorderSec, 0.0f, 60.0f);
	f("Act", "ReactPollSec", t.act.reactPollSec, 0.01f, 10.0f);
	f("Act", "CombatRange", t.act.combatRange, 0.0f, 5000.0f);
	f("Act", "AlertRange", t.act.alertRange, 0.0f, 10000.0f);
	f("Act", "AlertFactor", t.act.alertFactor, 1.0f, 20.0f);
	f("Act", "IdleFactor", t.act.idleFactor, 1.0f, 100.0f);
}

// nextState with the table's thresholds; equal to the layer's nextState for the built-in table.
inline MoraleState nextState(const JudgeTable& j, MoraleState s, float v) {
	switch (s) {
		case MoraleState::Steady:     return v < j.steadyToShaken ? MoraleState::Shaken : s;
		case MoraleState::Shaken:     return v < j.shakenToRetreat ? MoraleState::Retreating : v > j.shakenToSteady ? MoraleState::Steady : s;
		case MoraleState::Retreating: return v < j.retreatToRout ? MoraleState::Routed : v > j.retreatToShaken ? MoraleState::Shaken : s;
		case MoraleState::Routed:     return v > j.routToRetreat ? MoraleState::Retreating : s;
	}
	return s;
}

// ---- the digest -------------------------------------------------------------------------------------------------------------------------
inline constexpr std::uint64_t kFnvBasis = 14695981039346656037ull, kFnvPrime = 1099511628211ull;

inline std::uint64_t fnv1a(std::uint64_t h, const std::uint8_t* p, std::size_t n) {
	for (std::size_t i = 0; i < n; ++i) { h ^= p[i]; h *= kFnvPrime; }
	return h;
}

// FNV-1a over every field in declared order, little-endian bytes: floats by their 32 bits (-0 as +0), ints as 32 bits, flags and modes as
// one byte. Names are not included, so a renamed key or block keeps the number.
inline std::uint64_t digest(const Tables& t) {
	std::uint64_t h = kFnvBasis;
	const auto put = [&](std::uint32_t bits, int bytes) {
		std::uint8_t b[4];
		for (int i = 0; i < 4; ++i) b[i] = static_cast<std::uint8_t>(bits >> (8 * i));
		h = fnv1a(h, b, static_cast<std::size_t>(bytes));
	};
	forEachField(t, [&](const std::string&, const std::string&, const auto& x, float, float) {
		using X = std::remove_cvref_t<decltype(x)>;
		if constexpr (std::is_same_v<X, float>) {
			std::uint32_t bits;
			std::memcpy(&bits, &x, 4);
			put(x == 0.0f ? 0u : bits, 4);
		} else if constexpr (std::is_same_v<X, int>) {
			put(static_cast<std::uint32_t>(x), 4);
		} else {
			put(static_cast<std::uint32_t>(x), 1);
		}
	});
	return h;
}

// ---- the data file ----------------------------------------------------------------------------------------------------------------------
// FIT text: `[Sense]`, `f Cluster = 600`, `l Candidates = 8`, `b Attacks = TRUE`, `st Target = "focus"`, `f Tactic.Joust = 0.2`, `f Mask.Joust = 0`.
// Comments start with //. The line splitting is this file's own: techbrain_style.h keeps its tokenizer inside readStyles.
namespace detail {

inline bool parseFloat(std::string_view s, float& out) {
	float f = 0;
	const auto r = std::from_chars(s.data(), s.data() + s.size(), f);   // locale independent
	if (r.ec != std::errc() || r.ptr != s.data() + s.size() || !std::isfinite(f)) return false;
	out = f;
	return true;
}

inline bool parseTarget(std::string_view s, TargetMode& m) {
	if (s == "nearest") m = TargetMode::Nearest; else if (s == "weakest") m = TargetMode::Weakest;
	else if (s == "focus") m = TargetMode::Focus; else if (s == "threat") m = TargetMode::Threat; else return false;
	return true;
}

}  // namespace detail

inline bool readTables(std::istream& input, Tables& out, std::string& error) {
	Tables t = builtIn();
	const Tables known = builtIn();
	std::set<std::string> blocks, keys;
	const auto fail = [&](int lineNo, const std::string& why) { error = "line " + std::to_string(lineNo) + ": " + why; return false; };
	std::string line, block;
	int lineNo = 0;
	while (std::getline(input, line)) {
		++lineNo;
		if (const auto c = line.find("//"); c != std::string::npos) line.resize(c);
		std::vector<std::string> tok;
		for (std::size_t i = 0; i < line.size();) {
			while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
			std::size_t j = i;
			while (j < line.size() && !std::isspace(static_cast<unsigned char>(line[j]))) ++j;
			if (j > i) tok.push_back(line.substr(i, j - i));
			i = j;
		}
		if (tok.empty() || (tok.size() == 1 && (tok[0] == "FITini" || tok[0] == "FITend"))) continue;
		if (tok[0].front() == '[') {
			if (tok.size() != 1 || tok[0].size() < 3 || tok[0].back() != ']') return fail(lineNo, "a block line must be [<Block>] alone");
			block = tok[0].substr(1, tok[0].size() - 2);
			bool isKnown = false;
			forEachField(known, [&](const std::string& b, const std::string&, const auto&, float, float) { isKnown = isKnown || b == block; });
			if (!isKnown) return fail(lineNo, "unknown block [" + block + "]");
			if (!blocks.insert(block).second) return fail(lineNo, "block [" + block + "] is defined twice");
			continue;
		}
		if (block.empty()) return fail(lineNo, "a value before the first block");
		if (tok.size() != 4 || tok[2] != "=") return fail(lineNo, "expected: <type> <Key> = <value>");
		const std::string& type = tok[0];
		const std::string& key = tok[1];
		std::string value = tok[3];
		bool keyFound = false, typeOk = false, valueOk = false;
		forEachField(t, [&](const std::string& b, const std::string& k, auto& x, float lo, float hi) {
			if (b != block || k != key) return;
			keyFound = true;
			using X = std::remove_cvref_t<decltype(x)>;
			if constexpr (std::is_same_v<X, float>) {
				typeOk = type == "f";
				float f = 0;
				if (typeOk && detail::parseFloat(value, f) && f >= lo && f <= hi) { x = f; valueOk = true; }
			} else if constexpr (std::is_same_v<X, int>) {
				typeOk = type == "l";
				float f = 0;
				if (typeOk && detail::parseFloat(value, f) && f == std::floor(f) && f >= lo && f <= hi) { x = static_cast<int>(f); valueOk = true; }
			} else if constexpr (std::is_same_v<X, bool>) {
				typeOk = type == "b";
				if (typeOk && (value == "TRUE" || value == "true")) { x = true; valueOk = true; }
				else if (typeOk && (value == "FALSE" || value == "false")) { x = false; valueOk = true; }
			} else {
				typeOk = type == "st";
				if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
				valueOk = typeOk && detail::parseTarget(value, x);
			}
		});
		if (!keyFound) return fail(lineNo, "unknown key \"" + key + "\" in [" + block + "]");
		if (!typeOk) return fail(lineNo, "wrong type \"" + type + "\" for " + key);
		if (!valueOk) return fail(lineNo, "bad value or out of range: " + key + " = " + tok[3]);
		if (!keys.insert(block + "/" + key).second) return fail(lineNo, key + " is set twice in [" + block + "]");
	}
	out = t;
	error.clear();
	return true;
}

}  // namespace mc2::techbrain

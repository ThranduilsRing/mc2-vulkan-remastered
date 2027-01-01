#pragma once
#include <span>
// TechBrain layer: the player-selected AI option "TechBrain" (GameRules::ai >= 2). Pure and engine free so the unit tests include it.
//
// WHAT: one deterministic decision layer over the stock ABL warriors. A TechBrain difficulty level scales how fast a unit reacts to a
//   contact, how it chooses its target, how far it coordinates with its team, which tactics it draws from and how well it holds together
//   under fire. No level changes a unit's stats (armor, damage, speed, heat, the pilot's own gunnery): "harder" means better decisions only.
// LEVELS (GameRules::ai = 2 + level; 0 and 1 are Stock and Magic Enhanced and never reach this file):
//   0 Stock Enhanced  tunes an authored attack after a short pause, using the nearest local threat.
//   1 Veteran         faster reaction, prefers the weaker of the near targets, shares a target with nearby allies, mixes Joust/flanks.
//   2 Elite           fast reaction, focus fire on what allies already attack, flanking tactics.
//   3 Legend          near-instant reaction, threat-first targeting, wide coordination, rear flanks, hit-and-run, pursuit.
// COMMAND: the best-ranked living unit of a cluster of teammates is its lance leader; subordinates near it adopt its target. When the leader
//   dies the next best takes over (succession) and the lance takes a morale hit.
// MORALE: 0..1 per unit. Steady -> Shaken (fights on) -> Retreating (ordered withdrawal to its post) -> Routed (flees alone, takes no
//   orders). A unit rallies back when its morale recovers.
// SCHEDULER: a unit thinks often in combat, less when an enemy is only near, rarely when idle.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace mc2::techbrain {

inline constexpr int kLevelCount = 4;
inline constexpr int kTacticCount = 12;   // tactic_table.h values 0..11

enum class TargetMode : std::uint8_t { Nearest, Weakest, Focus, Threat };

struct LevelParams {
	const char* name;
	float reactionSec;    // time from first sighting of a contact to the first order against it
	TargetMode target;
	float coordRadius;    // allies within this range of a unit share its target; 0 = every unit decides alone
	float thinkSec;       // minimum time between two decisions of one unit in combat
	float tacticRerollSec;
	float weights[kTacticCount];   // tactic_table.h order: None, FlankL, FlankR, FlankRear, StopAndFire, Turret, Joust, Indirect, HullDown, FightingWithdraw, Pursue, HitAndRun
	float moraleScale;    // multiplier on every morale loss: higher levels hold together longer
	float commandRadius;  // a subordinate within this range of its lance leader adopts the leader's target
};

inline constexpr LevelParams kLevels[kLevelCount] = {
	{"Stock Enhanced", 1.5f, TargetMode::Nearest, 0.0f,   1.0f,  12.0f, {0, 0,     0,     0,    1.0f,  0, 0,     0, 0,    0, 0,    0},    1.0f,  300.0f},
	{"Veteran",        1.0f, TargetMode::Weakest, 300.0f, 0.75f, 10.0f, {0, 0.1f,  0.1f,  0,    0.5f,  0, 0.2f,  0, 0.1f, 0, 0,    0},    0.85f, 400.0f},
	{"Elite",          0.5f, TargetMode::Focus,   500.0f, 0.5f,  8.0f,  {0, 0.2f,  0.2f,  0.1f, 0.25f, 0, 0.15f, 0, 0,    0, 0,    0.1f}, 0.7f,  500.0f},
	{"Legend",         0.2f, TargetMode::Threat,  700.0f, 0.35f, 6.0f,  {0, 0.15f, 0.15f, 0.2f, 0.1f,  0, 0.1f,  0, 0,    0, 0.1f, 0.2f}, 0.55f, 600.0f},
};

// The AI rule value for a TechBrain level: -1 when the rule is Stock or Magic Enhanced.
inline constexpr long kAiStock = 0, kAiMagicEnhanced = 1, kAiTechBrainBase = 2;
constexpr int levelFromAi(long ai) { return ai < kAiTechBrainBase ? -1 : static_cast<int>(std::min<long>(ai - kAiTechBrainBase, kLevelCount - 1)); }
constexpr const LevelParams& params(int level) { return kLevels[std::clamp(level, 0, kLevelCount - 1)]; }

// A unit that is shut down, shutting down or starting up is left to its mission script. Owner 11-28 (mc2_02 UrbanMech): a
// scripted ambusher powers up only on its first TARGETED/ATTACK_ORDER event with no current target; a TechBrain attack order
// given while it was still powered down set that target first, so the power-up never ran and the unit stood inactive.
constexpr bool thinksWhile(bool poweredUp) { return poweredUp; }

// Test command lance_brain (MC2_TEST_SPAWN): the layer also decides for the player's own side, in single player only. Never saved.
// The command touches neither the AI rule nor the brain policy (so nothing of it is saved or carries to another mission): it holds its own
// level, valid only for the brain generation it was given in (a mission load bumps the generation and ends it).
struct LaneBrain { bool on = false; int level = 0; std::uint32_t generation = 0; };
inline LaneBrain laneBrain{};
// False (and no change) outside the test gate and in any network mode: lockstep, legacy multiplayer.
inline bool laneBrainCommand(bool testGate, bool networked, bool on, int level, std::uint32_t generation) {
	if (!testGate || networked) return false;
	laneBrain = {on, std::clamp(level, 0, kLevelCount - 1), generation};
	return true;
}
inline bool laneBrainActive(std::uint32_t generation) { return laneBrain.on && laneBrain.generation == generation; }
// The one place that says whether the layer runs and at which level, whatever the AI rule (Stock, Magic Enhanced or TechBrain): an active
// lance_brain reaches it under every rule; without it only the TechBrain rules do. Used by the call site and by the layer.
constexpr bool layerReached(long ai, bool laneActive) { return laneActive || ai >= kAiTechBrainBase; }
constexpr int layerLevel(long ai, bool laneActive, int laneLevel) { return laneActive ? laneLevel : levelFromAi(ai); }
// Only the home commander's own units are newly admitted; another commander's units on the home team stay as before.
constexpr bool layerDecidesFor(bool homeTeam, bool homeCommander, bool laneBrainActive, bool networked) {
	return !homeTeam || (homeCommander && laneBrainActive && !networked);
}
// A lance unit is the layer's while it stands (no order) or follows the layer's own attack order; a player or commander order stays in force.
constexpr bool lanceUnitFree(bool noOrder, bool ownAttack) { return noOrder || ownAttack; }

constexpr bool canTuneAttack(bool authoredPursuit, bool ownContact, bool recentAttacker) {
	return authoredPursuit && (ownContact || recentAttacker);
}

struct Candidate {
	std::uint64_t wid;
	float distance;
	float health;      // 0..1 remaining effectiveness
	int   attackers;   // teammates currently attacking it
	float threat;      // relative combat value
};

// Index of the chosen candidate, -1 for none. Candidates are in ascending distance (the engine's contact sort); ties keep the nearer.
inline constexpr int kNoTarget = -1;
inline int pickTarget(std::span<const Candidate> c, TargetMode mode) {
	const int n = static_cast<int>(c.size());
	if (n <= 0) return kNoTarget;
	const float window = mode == TargetMode::Nearest ? 0.0f : mode == TargetMode::Threat ? 2.0f : 1.5f;
	const float reach = std::max(c[0].distance, 1.0f) * (1.0f + window);
	int best = 0;
	for (int i = 1; i < n; ++i) {
		if (mode == TargetMode::Nearest || c[i].distance > reach) break;
		const bool better =
			mode == TargetMode::Weakest ? c[i].health < c[best].health - 0.05f :
			mode == TargetMode::Focus   ? c[i].attackers > c[best].attackers :
			                              c[i].threat * (1.5f - c[i].health) > c[best].threat * (1.5f - c[best].health);
		if (better) best = i;
	}
	return best;
}

// A unit reacts once the pause since it first saw a contact has passed.
constexpr bool reacted(float now, float seenAt, int level) { return seenAt >= 0.0f && now - seenAt >= params(level).reactionSec; }

// ---- scheduler -------------------------------------------------------------------------------------------------------------------------
// Seconds until a unit thinks again: combat (an enemy within 500 m) uses the level's period, alert (within 1200 m) twice that, idle five times.
constexpr float thinkPeriod(float nearestEnemy, int level) {
	const float base = params(level).thinkSec;
	return nearestEnemy <= 500.0f ? base : nearestEnemy <= 1200.0f ? base * 2.0f : base * 5.0f;
}

// ---- command ---------------------------------------------------------------------------------------------------------------------------
struct Rank { std::uint64_t wid; float score; bool alive; };
// Lance leader of a cluster: best score among the living, the lower wid on a tie; 0 when none lives.
inline std::uint64_t pickLeader(std::span<const Rank> r) {
	const int n = static_cast<int>(r.size());
	std::uint64_t best = 0; float bestScore = 0;
	for (int i = 0; i < n; ++i) {
		if (!r[i].alive) continue;
		if (!best || r[i].score > bestScore || (r[i].score == bestScore && r[i].wid < best)) { best = r[i].wid; bestScore = r[i].score; }
	}
	return best;
}

// ---- morale ----------------------------------------------------------------------------------------------------------------------------
enum class MoraleState : std::uint8_t { Steady, Shaken, Retreating, Routed };

struct Morale {
	float value = 1.0f;
	MoraleState state = MoraleState::Steady;
};

struct MoraleInputs {
	float dt = 0;               // seconds since the last update
	float effectiveness = 1.0f; // own remaining effectiveness 0..1
	int   alliesNear = 0;
	int   enemiesNear = 0;
	bool  leaderLost = false;   // the lance leader died since the last update
	int   alliesLost = 0;       // teammates within sight destroyed since the last update
	int   courage = 5;          // pilot courage 0..10
};

// Thresholds with hysteresis: a unit falls through Shaken, Retreating and Routed on the way down and rallies on the way up.
inline MoraleState nextState(MoraleState s, float v) {
	switch (s) {
		case MoraleState::Steady:     return v < 0.55f ? MoraleState::Shaken : s;
		case MoraleState::Shaken:     return v < 0.35f ? MoraleState::Retreating : v > 0.65f ? MoraleState::Steady : s;
		case MoraleState::Retreating: return v < 0.15f ? MoraleState::Routed : v > 0.50f ? MoraleState::Shaken : s;
		case MoraleState::Routed:     return v > 0.25f ? MoraleState::Retreating : s;
	}
	return s;
}

// One morale step. Losses are instant (leader, comrades), the ceiling follows the unit's own condition and the odds, and the value
// recovers toward the ceiling. A routed unit that is no longer pressed recovers too, which is the rally.
inline void updateMorale(Morale& m, const MoraleInputs& in, float scale) {
	const float odds = std::clamp(0.1f * static_cast<float>(in.enemiesNear - in.alliesNear), 0.0f, 0.3f);
	const float ceiling = std::clamp(0.25f + 0.75f * in.effectiveness - odds * scale + 0.02f * static_cast<float>(in.courage - 5), 0.0f, 1.0f);
	m.value -= scale * ((in.leaderLost ? 0.25f : 0.0f) + 0.08f * static_cast<float>(in.alliesLost));
	if (m.value > ceiling) m.value = std::max(ceiling, m.value - 0.5f * in.dt);
	else m.value = std::min(ceiling, m.value + 0.03f * (1.0f + 0.1f * static_cast<float>(in.courage)) * in.dt);
	m.value = std::clamp(m.value, 0.0f, 1.0f);
	m.state = nextState(m.state, m.value);
}

struct Point { float x, y; };
// Where a unit that is not steady goes. Retreating: back to its post (ordered, with the lance). Routed: straight away from the threat.
inline Point retreatPoint(Point self, Point threat, Point post, MoraleState s) {
	float dx = self.x - threat.x, dy = self.y - threat.y;
	const float len = std::sqrt(dx * dx + dy * dy);
	if (len > 0.001f) { dx /= len; dy /= len; } else { dx = 1.0f; dy = 0.0f; }
	if (s == MoraleState::Retreating) {
		// The post is only a refuge when it is farther from the threat than the unit; otherwise fall back along the escape line.
		const float pdx = post.x - threat.x, pdy = post.y - threat.y;
		if (pdx * pdx + pdy * pdy > len * len) return post;
	}
	return {self.x + dx * 500.0f, self.y + dy * 500.0f};
}

// ---- shared focus ----------------------------------------------------------------------------------------------------------------------
// Which teammates attack which target: one note per unit, stale notes expire. Saved with the mission (TBR1 section) so a loaded game
// decides exactly as the uninterrupted one would.
class FocusBoard {
public:
	static constexpr int kSlots = 64;
	static constexpr float kMaxAge = 3.0f;
	void clear() { notes_.fill({}); }
	template <class Archive> void serialize(Archive& a) { for (Note& n : notes_) a(n.unit, n.target, n.at); }
	void note(std::uint64_t unit, std::uint64_t target, float now) {
		Note* free = nullptr;
		for (Note& n : notes_) {
			if (n.unit == unit) { n = {unit, target, now}; return; }
			if (!free && (n.unit == 0 || now - n.at > kMaxAge)) free = &n;
		}
		if (free) *free = {unit, target, now};
	}
	int attackers(std::uint64_t target, std::uint64_t self, float now) const {
		int count = 0;
		for (const Note& n : notes_) count += n.unit && n.unit != self && n.target == target && now - n.at <= kMaxAge;
		return count;
	}
	// The target a unit selected by `accept` currently attacks, 0 when none.
	template <class Accept>
	std::uint64_t targetOf(Accept&& accept, float now) const {
		for (const Note& n : notes_)
			if (n.unit && n.target && now - n.at <= kMaxAge && accept(n.unit)) return n.target;
		return 0;
	}
private:
	struct Note { std::uint64_t unit = 0, target = 0; float at = 0; };
	std::array<Note, kSlots> notes_{};
};

// Per-warrior TechBrain state. Saved with the mission (TBR1 section); a save without the section loads fresh state.
struct UnitState {
	float seenAt = -1.0f;            // when the current contact run began, -1 = none seen
	float nextThink = 0.0f;
	float tacticAt = -1.0e9f;
	float lastThink = -1.0f;
	std::uint64_t target = 0;
	int tactic = 0;
	Morale morale;
	std::uint64_t leader = 0;        // lance leader at the last think
	int lastAlliesAlive = -1;
	float post[2] = {0, 0};
	bool postSet = false;
	MoraleState ordered = MoraleState::Steady;   // the morale state whose movement order is currently in force
	// A unit the layer has never thought for (or placed a post for) is the default state and is not saved.
	bool touched() const { return lastThink >= 0.0f || postSet; }
};

// One field list for both directions (save_archive.h Archive); a state value outside its enum rejects the record.
template <class Archive> void serializeUnitState(Archive& a, UnitState& u) {
	auto morale = static_cast<std::uint8_t>(u.morale.state), ordered = static_cast<std::uint8_t>(u.ordered);
	a(u.seenAt, u.nextThink, u.tacticAt, u.lastThink, u.target, u.tactic, u.morale.value, morale, u.leader, u.lastAlliesAlive,
	  u.post[0], u.post[1], u.postSet, ordered);
	if (!a.reading() || !a.good()) return;
	if (morale > static_cast<std::uint8_t>(MoraleState::Routed) || ordered > static_cast<std::uint8_t>(MoraleState::Routed) ||
	    u.tactic < 0 || u.tactic >= kTacticCount) { a.reject("techbrain_unit"); return; }
	u.morale.state = static_cast<MoraleState>(morale);
	u.ordered = static_cast<MoraleState>(ordered);
}

// ---- unit kinds ------------------------------------------------------------------------------------------------------------------------
// The same layer drives every enemy unit; the kind only reshapes its decisions (never its stats): which tactics it draws from, how fast it
// reacts, how far it coordinates, whether it fights at all and whether it can be broken.
//   Mech      the baseline above.
//   Vehicle   ground vehicles: no Joust (no torso twist), no HullDown, no Indirect.
//   Infantry  quick to see a contact, small coordination radius, goes to ground (HullDown) and flanks, holds its ground: never retreats or routes.
//   Air       reacts first, wide coordination, strikes and breaks off: flanks, HitAndRun and Pursue only.
//   Support   engineers, repair and logistics trucks: never engage; a threat within kSupportAlarm sends them back to their post.
enum class UnitKind : std::uint8_t { Mech, Vehicle, Infantry, Air, Support };
inline constexpr int kKindCount = 5;
inline constexpr float kSupportAlarm = 900.0f;

struct KindPolicy {
	const char* name;
	bool attacks;           // false: never engages, withdraws from a threat
	bool holdsGround;       // true: morale never takes it past Shaken
	float reactionScale;    // x LevelParams::reactionSec
	float coordScale;       // x LevelParams::coordRadius
	float tacticMask[kTacticCount];   // x level weights, same order as LevelParams::weights
};

inline constexpr KindPolicy kKinds[kKindCount] = {
	{"Mech",     true,  false, 1.0f, 1.0f, {1, 1, 1, 1, 1,    1, 1, 1, 1, 1, 1, 1}},
	{"Vehicle",  true,  false, 1.0f, 1.0f, {1, 1, 1, 1, 1,    1, 0, 0, 0, 1, 1, 1}},
	{"Infantry", true,  true,  0.7f, 0.6f, {1, 1, 1, 0.5f, 1, 1, 0, 0, 2, 0, 0, 0}},
	{"Air",      true,  false, 0.5f, 1.5f, {1, 1, 1, 1, 0.25f, 0, 0, 0, 0, 1, 1, 2}},
	{"Support",  false, false, 0.5f, 0.0f, {0, 0, 0, 0, 0,    0, 0, 0, 0, 0, 0, 0}},
};
constexpr const KindPolicy& policy(UnitKind k) { return kKinds[static_cast<int>(k)]; }

// The level's tactic weights reshaped by the kind. A kind whose mask removes every weighted tactic keeps StopAndFire.
inline void maskWeights(const float* level, UnitKind k, float* out) {
	const KindPolicy& p = policy(k);
	float sum = 0.0f;
	for (int i = 0; i < kTacticCount; ++i) { out[i] = level[i] * p.tacticMask[i]; sum += out[i]; }
	if (sum <= 0.0f) { for (int i = 0; i < kTacticCount; ++i) out[i] = 0.0f; out[4] = 1.0f; }
}

constexpr bool reactedKind(float now, float seenAt, int level, UnitKind k) {
	return seenAt >= 0.0f && now - seenAt >= params(level).reactionSec * policy(k).reactionScale;
}

// A unit that holds its ground is never broken: morale stops at Shaken. Returns the state to use.
constexpr MoraleState constrainMorale(MoraleState s, UnitKind k) {
	return policy(k).holdsGround && (s == MoraleState::Retreating || s == MoraleState::Routed) ? MoraleState::Shaken : s;
}

// A support unit's whole decision: withdraw while an enemy is within kSupportAlarm, otherwise stay put.
constexpr bool supportWithdraws(float nearestEnemy) { return nearestEnemy <= kSupportAlarm; }

}  // namespace mc2::techbrain

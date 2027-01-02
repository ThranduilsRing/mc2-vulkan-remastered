#pragma once
// TechBrain agent: what a unit knows (Percept), what it decides (Decision) and the pure step between them (think). Engine free: the
// caller reads the game into a Percept and carries the Decision out; nothing here touches an object, a pointer or the log.
#include "techbrain_layer.h"
#include "warrior_ai_rules.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace mc2::techbrain {

inline constexpr int kMaxAllies = 64;
inline constexpr int kMaxCands = 8;
inline constexpr int kTacticFightingWithdraw = 9;
inline constexpr float kReactPollSec = 0.25f;     // poll again soon while the unit has not reacted yet
inline constexpr float kRetreatReorderSec = 4.0f; // a unit still withdrawing is sent to its point again after this long

// Every fact one think reads. Filled by the caller from the game; ids are the unit's and contacts' watch ids.
struct Percept {
	std::uint64_t self = 0;
	float now = 0.0f;
	int level = 0;
	UnitKind kind = UnitKind::Mech;
	Point pos{0.0f, 0.0f};
	bool existsAndAwake = true;
	bool lance = false;              // the unit is on the home team (lance_brain test command)
	bool authoredPursuit = false;
	bool withdrawing = false;        // the layer's own retreat mark: UnitState::ordered is Retreating or Routed
	bool ownMoveOrder = false;
	bool ownAttack = false;
	bool noOrder = false;
	bool orderPending = false;       // not in the general order state, or a new general, player or alarm order is waiting
	bool curIsAttack = false;        // the current order is an attack order
	std::uint64_t curTarget = 0;     // its target
	int curTactic = 0;               // its tactic
	float effectiveness = 1.0f;      // own, clamped to 0..1
	int courage10 = 5;               // pilot courage 0..10, see courage10Of
	int alliesAlive = 0;
	int enemiesNear = 0;             // contacts within 800
	bool prevLeaderDead = false;     // the leader of the last think is dead
	std::uint64_t leader = 0;        // lance leader of the cluster now
	float leaderDistance = 1.0e9f;   // 1e9 when the leader is not among the allies
	int allyCount = 0;
	std::array<std::uint64_t, kMaxAllies> allyWid{};
	std::array<float, kMaxAllies> allyDistance{};
	int n = 0;                       // candidates, nearest first, at most eight
	std::array<Candidate, kMaxCands> cands{};
	std::array<Point, kMaxCands> candPos{};
	int drawnTactic = 0;             // the weighted draw for this unit and time; only a target change or reroll takes it
};

enum class Act : std::uint8_t { None, Attack, Retreat, Rout };
enum class Why : std::uint8_t {
	NotEngaged, OrderPending, NotDue, NothingSeen, Reacting, LeaderTarget, MateTarget, OwnNearest, OwnWeakest, OwnFocus, OwnThreat,
	SameOrder, Rallied, OwnDamage, Odds, LeaderLost, MatesLost, SupportAlarm,
	Unset   // moraleWhy when the state did not change
};

constexpr const char* whyKey(Why w) {
	switch (w) {
		case Why::NotEngaged:   return "not_engaged";
		case Why::OrderPending: return "order_pending";
		case Why::NotDue:       return "not_due";
		case Why::NothingSeen:  return "nothing_seen";
		case Why::Reacting:     return "reacting";
		case Why::LeaderTarget: return "leader_target";
		case Why::MateTarget:   return "mate_target";
		case Why::OwnNearest:   return "own_nearest";
		case Why::OwnWeakest:   return "own_weakest";
		case Why::OwnFocus:     return "own_focus";
		case Why::OwnThreat:    return "own_threat";
		case Why::SameOrder:    return "same_order";
		case Why::Rallied:      return "rallied";
		case Why::OwnDamage:    return "own_damage";
		case Why::Odds:         return "odds";
		case Why::LeaderLost:   return "leader_lost";
		case Why::MatesLost:    return "mates_lost";
		case Why::SupportAlarm: return "support_alarm";
		case Why::Unset:        return "unset";
	}
	return "?";
}

struct Decision {
	Act act = Act::None;
	Why why = Why::NotEngaged;
	Why moraleWhy = Why::Unset;       // largest loss of this step, set only when the morale state changed
	std::uint64_t target = 0;
	int tactic = 0;
	Point to{0.0f, 0.0f};             // withdraw point (Retreat, Rout)
	int runnerUp = -1;                // second best candidate under the same mode, -1 for none
	bool write = false;               // false: the unit keeps its order
	bool freshAttack = false;         // the attack order is built new, not copied from the current one
	MoraleState moraleBefore = MoraleState::Steady;
	MoraleState moraleAfter = MoraleState::Steady;
	bool morale = false;              // a morale step ran this think (moraleBefore and moraleAfter are valid)
	bool rallied = false;             // the withdrawal mark ended this step
};

// ---- rules the body wrote out inline ---------------------------------------------------------------------------------------------------
// Stored courage is a 0..100 percentage; the morale formula takes 0..10.
constexpr int courage10Of(int raw) { return std::clamp((raw + 5) / 10, 0, 10); }
// The unit is the layer's to decide for: a lance unit while it stands or follows the layer's attack, or the withdrawal of its own move order.
constexpr bool layerEngaged(bool lance, bool authoredPursuit, bool withdrawing, bool ownMoveOrder, bool ownAttack, bool noOrder) {
	return lance ? lanceUnitFree(noOrder, ownAttack) || (withdrawing && ownMoveOrder)
	             : warrior_ai::techBrainEngaged(authoredPursuit, withdrawing, ownMoveOrder, noOrder);
}
constexpr bool leaderLostRule(bool prevLeaderDead, std::uint64_t prevLeader, std::uint64_t self) { return prevLeaderDead && prevLeader != self; }
constexpr int alliesLostRule(int lastAlliesAlive, int alliesAlive, bool leaderLost) { return lastAlliesAlive > alliesAlive && !leaderLost ? lastAlliesAlive - alliesAlive : 0; }

// The largest of the four losses of one morale step, for the record only. Ties go in this order: leader, mates, own damage, odds.
// Own damage and odds lower a shared ceiling; their losses are that ceiling's share of each.
inline Why moraleCause(const MoraleInputs& in, float scale) {
	const float odds = std::clamp(0.1f * static_cast<float>(in.enemiesNear - in.alliesNear), 0.0f, 0.3f);
	const float loss[4] = {in.leaderLost ? 0.25f * scale : 0.0f, 0.08f * static_cast<float>(in.alliesLost) * scale,
	                       0.75f * (1.0f - in.effectiveness), odds * scale};
	constexpr Why why[4] = {Why::LeaderLost, Why::MatesLost, Why::OwnDamage, Why::Odds};
	int best = -1;
	for (int i = 0; i < 4; ++i) if (loss[i] > 0.0f && (best < 0 || loss[i] > loss[best])) best = i;
	return best < 0 ? Why::Unset : why[best];
}

// The best remaining candidate once `pick` is set aside, by the same mode and window; -1 for none.
inline int runnerUpOf(std::span<const Candidate> c, int pick, TargetMode mode) {
	std::array<Candidate, kMaxCands> rest;
	std::array<int, kMaxCands> index;
	int m = 0;
	for (int i = 0; i < static_cast<int>(c.size()) && i < kMaxCands; ++i)
		if (i != pick) { rest[m] = c[i]; index[m] = i; ++m; }
	const int r = pickTarget(std::span<const Candidate>(rest.data(), static_cast<std::size_t>(m)), mode);
	return r < 0 ? -1 : index[r];
}

constexpr Why ownWhy(TargetMode m) {
	switch (m) {
		case TargetMode::Nearest: return Why::OwnNearest;
		case TargetMode::Weakest: return Why::OwnWeakest;
		case TargetMode::Focus:   return Why::OwnFocus;
		case TargetMode::Threat:  return Why::OwnThreat;
	}
	return Why::OwnNearest;
}

// One think of one unit, after the caller's gates (level, team, status, authored runtime). It changes the unit state and the board where the
// layer always did, in the same order, and returns what the caller is to do. The states it keeps after the order is written (target,
// tacticAt, the withdrawal mark) are set here too: writing an order cannot fail.
inline Decision think(const Percept& p, UnitState& st, FocusBoard& board) {
	Decision d;
	const float now = p.now;
	const bool engaged = layerEngaged(p.lance, p.authoredPursuit, p.withdrawing, p.ownMoveOrder, p.ownAttack, p.noOrder);
	if (!p.existsAndAwake || !engaged) {
		// Another order replaced the layer's retreat and the unit has recovered: the mark must not keep the goal plan quiet.
		const bool broken = st.morale.state == MoraleState::Retreating || st.morale.state == MoraleState::Routed;
		if (warrior_ai::dropsWithdrawMark(p.withdrawing, engaged, broken)) st.ordered = MoraleState::Steady;
		st.seenAt = -1.0f;
		st.target = 0;
		st.lastThink = -1.0f;
		st.nextThink = now;
		d.why = Why::NotEngaged;
		return d;
	}
	if (p.orderPending) { d.why = Why::OrderPending; return d; }
	if (now < st.nextThink) { d.why = Why::NotDue; return d; }
	const float dt = st.lastThink < 0.0f ? 0.0f : now - st.lastThink;
	st.lastThink = now;
	const LevelParams& lp = params(p.level);
	const KindPolicy& kp = policy(p.kind);
	if (!st.postSet) { st.post[0] = p.pos.x; st.post[1] = p.pos.y; st.postSet = true; }

	const int n = std::clamp(p.n, 0, kMaxCands);
	if (!warrior_ai::techBrainMoraleStepRuns(n, p.withdrawing)) {
		st.seenAt = -1.0f;
		st.target = 0;
		st.lastThink = -1.0f;
		st.nextThink = now + thinkPeriod(1.0e9f, p.level);
		d.why = Why::NothingSeen;
		return d;
	}

	// Morale.
	MoraleInputs in;
	in.dt = dt;
	in.effectiveness = p.effectiveness;
	in.alliesNear = p.alliesAlive;
	in.enemiesNear = p.enemiesNear;
	in.leaderLost = leaderLostRule(p.prevLeaderDead, st.leader, p.self);
	in.alliesLost = alliesLostRule(st.lastAlliesAlive, p.alliesAlive, in.leaderLost);
	in.courage = p.courage10;
	const MoraleState before = st.morale.state;
	Why cause = Why::Unset;
	if (kp.attacks) {
		updateMorale(st.morale, in, lp.moraleScale);
		st.morale.state = constrainMorale(st.morale.state, p.kind);
		cause = moraleCause(in, lp.moraleScale);
	} else {   // support: the threat itself is the morale
		const bool withdraw = n > 0 && supportWithdraws(p.cands[0].distance);
		st.morale.value = withdraw ? 0.3f : 1.0f;
		st.morale.state = withdraw ? MoraleState::Retreating : MoraleState::Steady;
		cause = withdraw ? Why::SupportAlarm : Why::Unset;
	}
	st.lastAlliesAlive = p.alliesAlive;
	st.leader = p.leader;
	d.morale = true;
	d.moraleBefore = before;
	d.moraleAfter = st.morale.state;
	if (st.morale.state != before) d.moraleWhy = cause;

	const float nearest = n > 0 ? p.cands[0].distance : 1.0e9f;
	st.nextThink = now + thinkPeriod(nearest, p.level);

	// Retreat or rout: withdraw together to the post, or flee alone; no orders from the lance, no engagement.
	if (st.morale.state == MoraleState::Retreating || st.morale.state == MoraleState::Routed) {
		d.act = st.morale.state == MoraleState::Routed ? Act::Rout : Act::Retreat;
		d.why = cause == Why::Unset ? Why::OwnDamage : cause;
		if (st.ordered != st.morale.state || n > 0) {
			const Point threat = n > 0 ? p.candPos[0] : p.pos;
			d.to = retreatPoint(p.pos, threat, {st.post[0], st.post[1]}, st.morale.state);
			if (st.ordered != st.morale.state || now - st.tacticAt > kRetreatReorderSec) {
				d.write = true;
				st.tacticAt = now;
				st.target = 0;
			}
			st.ordered = st.morale.state;
		}
		return d;
	}
	if (st.ordered == MoraleState::Retreating || st.ordered == MoraleState::Routed) {
		// Rallied: engage again. Under its own retreat order the mark stays until the attack order below replaces that order.
		if (p.authoredPursuit || !kp.attacks) st.ordered = MoraleState::Steady;
		st.target = 0;
		d.rallied = true;
	}

	if (!kp.attacks || n == 0) { d.why = d.rallied ? Why::Rallied : Why::NothingSeen; return d; }
	if (st.seenAt < 0.0f) st.seenAt = now;
	if (!reactedKind(now, st.seenAt, p.level, p.kind)) { st.nextThink = now + kReactPollSec; d.why = Why::Reacting; return d; }

	// Target: the lance leader's target for a subordinate in command range, else a teammate's within coordination range, else own choice.
	int pick = -1;
	Why why = Why::NothingSeen;
	const std::span<const Candidate> cands(p.cands.data(), static_cast<std::size_t>(n));
	if (p.leader && p.leader != p.self && p.leaderDistance <= lp.commandRadius) {
		const std::uint64_t t = board.targetOf([&](std::uint64_t u) { return u == p.leader; }, now);
		for (int i = 0; t && i < n; ++i) if (cands[i].wid == t) { pick = i; why = Why::LeaderTarget; break; }
	}
	if (pick < 0 && lp.coordRadius * kp.coordScale > 0.0f) {
		const std::uint64_t t = board.targetOf([&](std::uint64_t u) {
			for (int i = 0; i < p.allyCount; ++i) if (p.allyWid[i] == u) return p.allyDistance[i] <= lp.coordRadius * kp.coordScale;
			return false;
		}, now);
		for (int i = 0; t && i < n; ++i) if (cands[i].wid == t) { pick = i; why = Why::MateTarget; break; }
	}
	if (pick < 0) { pick = pickTarget(cands, lp.target); why = ownWhy(lp.target); }
	if (pick < 0) { d.why = Why::NothingSeen; return d; }
	d.runnerUp = runnerUpOf(cands, pick, lp.target);

	// Tactic: the caller's draw per target change or reroll period; a shaken unit fights from a withdrawing posture.
	const std::uint64_t targetWID = cands[pick].wid;
	const bool targetChanged = targetWID != st.target;
	if (targetChanged || now - st.tacticAt >= lp.tacticRerollSec) {
		st.tactic = p.drawnTactic;
		st.tacticAt = now;
	}
	const int tactic = st.morale.state == MoraleState::Shaken ? kTacticFightingWithdraw : st.tactic;
	board.note(p.self, targetWID, now);
	d.act = Act::Attack;
	d.target = targetWID;
	d.tactic = tactic;
	if (!targetChanged && p.curIsAttack && p.curTarget == targetWID && p.curTactic == tactic) { d.why = Why::SameOrder; return d; }
	d.write = true;
	d.why = why;
	d.freshAttack = !p.authoredPursuit;   // rallied from the layer's own withdrawal: pursue again
	if (d.freshAttack) st.ordered = MoraleState::Steady;
	st.target = targetWID;
	return d;
}

}  // namespace mc2::techbrain

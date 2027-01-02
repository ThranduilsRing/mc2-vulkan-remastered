// TechBrain layer glue (see techbrain_layer.h): the per-warrior decision step for the player's TechBrain AI option.
#include "unit_order_desk.h"
#include <algorithm>
#include <memory>
#include "warrior_internal.h"

#include <array>
#include <cmath>

#include "brain_execution_policy.h"
#include "brain_tactic_select.h"
#include "contact.h"
#include "game_rules.h"
#include "mc2fmt.h"
#include "comndr.h"
#include "multplyr.h"
#include "net/runtime.h"
#include "save_archive.h"
#include "save_brain_section.h"
#include "tactic_table.h"
#include "techbrain_layer.h"
#include "warrior_ai_rules.h"

extern float scenarioTime;

namespace tb = mc2::techbrain;

namespace {

tb::FocusBoard g_board;
std::uint32_t g_boardGeneration = 0;

float flatDistance(const glm::vec3& a, const glm::vec3& b) {
	const float dx = a.x - b.x, dy = a.y - b.y;
	return std::sqrt(dx * dx + dy * dy);
}

struct Ally {
	MechWarrior* warrior;
	std::uint64_t wid;
	float distance;
	bool alive;
};

// Which decision profile a unit uses (code/techbrain_layer.h, unit kinds): chosen from the object, never from its stats.
tb::UnitKind kindOf(MoverPtr me) {
	if (me->getMoveType() == MOVETYPE_AIR) return tb::UnitKind::Air;
	switch (me->getObjectClass()) {
		case ELEMENTAL:     return tb::UnitKind::Infantry;
		case GROUNDVEHICLE: return me->isRefit() || me->isRecover() ? tb::UnitKind::Support : tb::UnitKind::Vehicle;
		default:            return tb::UnitKind::Mech;
	}
}

}  // namespace

void MechWarrior::techBrainThink() {
	const bool laneOn = tb::laneBrainActive(mc2::brainpolicy::generation());   // test command lance_brain, this mission only
	const int level = tb::layerLevel(mc2::rules::current().ai, laneOn, tb::laneBrain.level);
	MoverPtr me = getVehicle();
	if (level < 0 || (!laneOn && !mc2::brainpolicy::techBrain()) || !me || !me->getExistsAndAwake() || me->isDisabled() || me->isDestroyed()) return;
	const bool homeTeam = me->getTeam() == Team::home;
	const bool homeCommander = Commander::home && me->getCommanderId() == Commander::home->getId();
	if (!tb::layerDecidesFor(homeTeam, homeCommander, laneOn, MPlayer != nullptr || mc2::net::active())) return;   // the player's side stays under the player
	const bool lance = homeTeam;   // decided for by the test command lance_brain only
	if (!tb::thinksWhile(me->getStatus() == OBJECT_STATUS_NORMAL)) return;
	// A unit with an authored Brain{} runtime is driven by its OPORDs, not by this layer.
	if (brainRuntime && brainRuntime->mode != BrainRuntimeMode::Legacy) return;
	if (g_boardGeneration != mc2::brainpolicy::generation()) { g_board.clear(); g_boardGeneration = mc2::brainpolicy::generation(); }

	const float now = scenarioTime;
	tb::UnitState& st = techState;
	const bool authoredPursuit = curTacOrder.code == TACTICAL_ORDER_ATTACK_OBJECT &&
		curTacOrder.attackParams.pursue && curTacOrder.attackParams.method == ATTACKMETHOD_RANGED;
	// The layer's own retreat order (or its end at the post) keeps it thinking, so morale can recover and the unit rally.
	const bool withdrawing = st.ordered == tb::MoraleState::Retreating || st.ordered == tb::MoraleState::Routed;
	const bool ownMoveOrder = curTacOrder.code == TACTICAL_ORDER_MOVETO_POINT && curTacOrder.origin == ORDER_ORIGIN_SELF;
	// ABL and the stock alarms release guards, patrols and scripted holds. A new order takes precedence.
	const bool ownAttack = curTacOrder.code == TACTICAL_ORDER_ATTACK_OBJECT && curTacOrder.origin == ORDER_ORIGIN_SELF;
	const bool engaged = lance ? tb::lanceUnitFree(curTacOrder.code == TACTICAL_ORDER_NONE, ownAttack) || (withdrawing && ownMoveOrder)
		: mc2::warrior_ai::techBrainEngaged(authoredPursuit, withdrawing, ownMoveOrder, curTacOrder.code == TACTICAL_ORDER_NONE);
	if (!me->getExistsAndAwake() || !engaged) {
		// Another order replaced the layer's retreat and the unit has recovered: the mark must not keep the goal plan quiet.
		if (mc2::warrior_ai::dropsWithdrawMark(withdrawing, engaged, st.morale.state == tb::MoraleState::Retreating || st.morale.state == tb::MoraleState::Routed))
			st.ordered = tb::MoraleState::Steady;
		st.seenAt = -1.0f;
		st.target = 0;
		st.lastThink = -1.0f;
		st.nextThink = now;
		return;
	}
	if (orderState != ORDERSTATE_GENERAL || newTacOrderReceived[ORDERSTATE_GENERAL] ||
	    newTacOrderReceived[ORDERSTATE_PLAYER] || newTacOrderReceived[ORDERSTATE_ALARM]) return;
	if (now < st.nextThink) return;
	const float dt = st.lastThink < 0.0f ? 0.0f : now - st.lastThink;
	st.lastThink = now;
	const tb::LevelParams& lp = tb::params(level);
	const tb::UnitKind kind = kindOf(me);
	const tb::KindPolicy& kp = tb::policy(kind);
	const glm::vec3 pos = me->getPosition();
	if (!st.postSet) { st.post[0] = pos.x; st.post[1] = pos.y; st.postSet = true; }

	// Teammates in the lance cluster (leader election and morale) and every teammate for the lance-leader loss test.
	constexpr float kCluster = 600.0f;
	std::array<Ally, 64> allies;
	std::array<tb::Rank, 65> ranks;
	int allyCount = 0, rankCount = 0, alliesAlive = 0;
	bool prevLeaderDead = false;
	ranks[rankCount++] = {static_cast<std::uint64_t>(vehicleWID), static_cast<float>(me->getThreatRating()) + 25.0f * static_cast<float>(skills[MWS_GUNNERY] + skills[MWS_PILOTING]), true};
	for (int i = 1; i <= MechWarrior::numWarriors && i < MAX_WARRIORS; ++i) {
		MechWarrior* w = MechWarrior::warriorList[i];
		MoverPtr v = w && w != this ? w->getVehicle() : nullptr;
		if (!v || v->getTeam() != me->getTeam()) continue;
		const bool alive = !v->isDestroyed() && !v->isDisabled();
		const float d = flatDistance(pos, v->getPosition());
		if (st.leader && w->vehicleWID == st.leader && !alive) prevLeaderDead = true;
		if (!alive || d > kCluster) continue;
		++alliesAlive;
		if (allyCount < 64) allies[allyCount++] = {w, static_cast<std::uint64_t>(w->vehicleWID), d, true};
		if (rankCount < 65)
			ranks[rankCount++] = {static_cast<std::uint64_t>(w->vehicleWID), static_cast<float>(v->getThreatRating()) + 25.0f * static_cast<float>(w->skills[MWS_GUNNERY] + w->skills[MWS_PILOTING]), true};
	}
	const std::uint64_t leader = tb::pickLeader(std::span<const tb::Rank>(ranks.data(), static_cast<std::size_t>(rankCount)));

	// The engine returns team contacts here. Only the mover's own contacts and recent attackers may influence its orders.
	SensorSystem* sensor = me->getSensorSystem();
	std::array<int, MAX_CONTACTS_PER_TEAM> contacts;
	const long contactCount = me->getContacts(contacts.data(), CONTACT_CRITERIA_ENEMY | CONTACT_CRITERIA_NOT_DISABLED, CONTACT_SORT_DISTANCE);
	std::array<tb::Candidate, 8> cands;
	std::array<GameObjectPtr, 8> candObjs;
	int n = 0, enemiesNear = 0;
	for (long i = 0; i < contactCount && n < 8; ++i) {
		GameObjectPtr obj = ObjectManager->get(contacts[i]);
		if (!obj || !obj->isMover()) continue;
		MoverPtr m = static_cast<MoverPtr>(obj);
		const auto* attacker = getAttackerInfo(obj->getWatchID());
		if (!tb::canTuneAttack(lance || mc2::warrior_ai::techBrainCountsContacts(authoredPursuit, withdrawing), sensor && sensor->isContact(m), attacker && now - attacker->lastTime <= 5.0f))
			continue;
		const float d = flatDistance(pos, obj->getPosition());
		if (d <= 800.0f) ++enemiesNear;
		const float health = std::clamp(m->getTotalEffectiveness(), 0.0f, 1.0f);
		const float threat = static_cast<float>(m->getThreatRating()) + 1.0f;
		cands[n] = {static_cast<std::uint64_t>(obj->getWatchID()), d, health, g_board.attackers(static_cast<std::uint64_t>(obj->getWatchID()), static_cast<std::uint64_t>(vehicleWID), now), threat};
		candObjs[n] = obj;
		++n;
	}
	// A withdrawing unit keeps its morale step with no enemy in sight: that is how it steadies and rallies.
	if (!mc2::warrior_ai::techBrainMoraleStepRuns(n, withdrawing)) {
		st.seenAt = -1.0f;
		st.target = 0;
		st.lastThink = -1.0f;
		st.nextThink = now + tb::thinkPeriod(1.0e9f, level);
		return;
	}

	// Morale.
	tb::MoraleInputs in;
	in.dt = dt;
	in.effectiveness = std::clamp(me->getTotalEffectiveness(), 0.0f, 1.0f);
	in.alliesNear = alliesAlive;
	in.enemiesNear = enemiesNear;
	in.leaderLost = prevLeaderDead && st.leader != static_cast<std::uint64_t>(vehicleWID);
	in.alliesLost = st.lastAlliesAlive > alliesAlive && !in.leaderLost ? st.lastAlliesAlive - alliesAlive : 0;
	{   // Stored courage is a 0..100 percentage (default 40, as in applyPilotModulation); the morale formula takes 0..10.
		const int raw = static_cast<int>(static_cast<unsigned char>(courage));
		in.courage = std::clamp((raw + 5) / 10, 0, 10);
	}
	const tb::MoraleState before = st.morale.state;
	if (kp.attacks) {
		tb::updateMorale(st.morale, in, lp.moraleScale);
		st.morale.state = tb::constrainMorale(st.morale.state, kind);
	} else {   // support: the threat itself is the morale
		const bool withdraw = n > 0 && tb::supportWithdraws(cands[0].distance);
		st.morale.value = withdraw ? 0.3f : 1.0f;
		st.morale.state = withdraw ? tb::MoraleState::Retreating : tb::MoraleState::Steady;
	}
	st.lastAlliesAlive = alliesAlive;
	st.leader = leader;
	if (st.morale.state != before && mc2_diag::tagRequested("SMARTER_AI"))
		mc2::fmt::print_err("[SMARTER_AI] morale wid={} level={} {}->{} value={:.2f}\n", vehicleWID, mc2::fmt::as_i32(level), mc2::fmt::as_i32(static_cast<int>(before)), mc2::fmt::as_i32(static_cast<int>(st.morale.state)), static_cast<double>(st.morale.value));

	const float nearest = n > 0 ? cands[0].distance : 1.0e9f;
	st.nextThink = now + tb::thinkPeriod(nearest, level);

	// Retreat or rout: withdraw together to the post, or flee alone; no orders from the lance, no engagement.
	if (st.morale.state == tb::MoraleState::Retreating || st.morale.state == tb::MoraleState::Routed) {
		if (st.ordered != st.morale.state || n > 0) {
			const glm::vec3 threatPos = n > 0 ? candObjs[0]->getPosition() : pos;
			const tb::Point to = tb::retreatPoint({pos.x, pos.y}, {threatPos.x, threatPos.y}, {st.post[0], st.post[1]}, st.morale.state);
			if (st.ordered != st.morale.state || now - st.tacticAt > 4.0f) {
				LocationNode node;
				node.location = glm::vec3(to.x, to.y, 0.0f);
				node.location.z = land ? land->getTerrainElevation(node.location) : 0.0f;
				node.run = true;
				node.next = nullptr;
				TacticalOrder order;
				order.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_MOVETO_POINT, false);
				order.initWayPath(&node);
				order.moveParams.wait = false;
				order.moveParams.wayPath.mode[0] = TRAVEL_MODE_FAST;
				order.pack(nullptr, nullptr);
				{ mc2::order_desk::SourceScope src_("techlayer_201"); setGeneralTacOrder(order, mc2::order_desk::OrderWriter::LayerRetreat); }
				st.tacticAt = now;
				st.target = 0;
				if (mc2_diag::tagRequested("SMARTER_AI")) mc2::fmt::print_err("[SMARTER_AI] {} wid={} to=({:.0f},{:.0f})\n", mc2::fmt::safe(st.morale.state == tb::MoraleState::Routed ? "rout" : "retreat"), vehicleWID, static_cast<double>(to.x), static_cast<double>(to.y));
			}
			st.ordered = st.morale.state;
		}
		return;
	}
	if (st.ordered == tb::MoraleState::Retreating || st.ordered == tb::MoraleState::Routed) {
		// Rallied: engage again. Under its own retreat order the mark stays until the attack order below replaces that order.
		if (authoredPursuit || !kp.attacks) st.ordered = tb::MoraleState::Steady;
		st.target = 0;
		if (before != tb::MoraleState::Steady && before != tb::MoraleState::Shaken && mc2_diag::tagRequested("SMARTER_AI")) mc2::fmt::print_err("[SMARTER_AI] rally wid={} value={:.2f}\n", vehicleWID, static_cast<double>(st.morale.value));
	}

	if (!kp.attacks || n == 0) return;   // a support unit only withdraws; nothing in sight to attack
	if (st.seenAt < 0.0f) st.seenAt = now;
	if (!tb::reactedKind(now, st.seenAt, level, kind)) { st.nextThink = now + 0.25f; return; }

	// Target: the lance leader's target for a subordinate in command range, else a teammate's within coordination range, else own choice.
	int pick = -1;
	if (leader && leader != static_cast<std::uint64_t>(vehicleWID)) {
		float leaderDistance = 1.0e9f;
		for (int i = 0; i < allyCount; ++i) if (allies[i].wid == leader) leaderDistance = allies[i].distance;
		if (leaderDistance <= lp.commandRadius) {
			const std::uint64_t t = g_board.targetOf([&](std::uint64_t u) { return u == leader; }, now);
			for (int i = 0; t && i < n; ++i) if (cands[i].wid == t) { pick = i; break; }
		}
	}
	if (pick < 0 && lp.coordRadius * kp.coordScale > 0.0f) {
		const std::uint64_t t = g_board.targetOf([&](std::uint64_t u) {
			for (int i = 0; i < allyCount; ++i) if (allies[i].wid == u) return allies[i].distance <= lp.coordRadius * kp.coordScale;
			return false;
		}, now);
		for (int i = 0; t && i < n; ++i) if (cands[i].wid == t) { pick = i; break; }
	}
	if (pick < 0) pick = tb::pickTarget(std::span<const tb::Candidate>(cands.data(), static_cast<std::size_t>(n)), lp.target);
	if (pick < 0) return;

	// Tactic: a weighted pick per target change or reroll period; a shaken unit fights from a withdrawing posture.
	const std::uint64_t targetWID = cands[pick].wid;
	const bool targetChanged = targetWID != st.target;
	if (targetChanged || now - st.tacticAt >= lp.tacticRerollSec) {
		float wEff[tb::kTacticCount] = {};
		float kindWeights[tb::kTacticCount];
		const float* weights = lp.weights;
		if (mc2::rules::current().combatMovement && mc2::gate::get<"MC2_TACTIC_WEIGHTS">()) {
			if (level == 0 && kind == tb::UnitKind::Mech) weights = kDefaultCombatTacticWeights;
			if (brainRuntime && (brainRuntime->weightsNormalized || hasTacticWeights(brainRuntime->tacticWeights)))
				weights = brainRuntime->tacticWeights;
		}
		tb::maskWeights(weights, kind, kindWeights);
		const TeamPtr myTeam = getTeam();   // ACCESS-12 EnemyAggression assist: hostile pilots only
		const float aggressionScale = Team::home && myTeam && myTeam->isEnemy(Team::home) ? mc2::rules::assistAggressionScale(mc2::rules::current().enemyAggression) : 1.0f;
		applyPilotModulation(kindWeights, wEff, tb::kTacticCount, static_cast<int>(static_cast<unsigned char>(skills[MWS_GUNNERY])),
			static_cast<int>(static_cast<unsigned char>(aggressiveness)), static_cast<int>(static_cast<unsigned char>(courage)), aggressionScale);
		const std::uint32_t bucket = static_cast<std::uint32_t>(std::clamp(now, 0.0f, 1.0e9f) / std::max(lp.tacticRerollSec, 1.0f));
		st.tactic = selectTactic(wEff, tb::kTacticCount, tacticWang(static_cast<int>(vehicleWID), bucket, 0xDEADBEEFu));
		st.tacticAt = now;
	}
	const int tactic = st.morale.state == tb::MoraleState::Shaken ? TACTIC_FIGHTING_WITHDRAW : st.tactic;
	g_board.note(vehicleWID, targetWID, now);
	if (!targetChanged && curTacOrder.code == TACTICAL_ORDER_ATTACK_OBJECT && curTacOrder.targetWID == targetWID &&
	    static_cast<int>(curTacOrder.attackParams.tactic) == tactic)
		return;
	TacticalOrder order = curTacOrder;
	if (!authoredPursuit) {   // rallied from the layer's own withdrawal: pursue again
		order.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_ATTACK_OBJECT, false);
		order.attackParams.type = ATTACK_TO_DESTROY;
		order.attackParams.method = ATTACKMETHOD_RANGED;
		order.attackParams.range = FIRERANGE_OPTIMAL;
		order.attackParams.pursue = true;
		order.moveParams.wayPath.mode[0] = TRAVEL_MODE_FAST;
		st.ordered = tb::MoraleState::Steady;
	}
	order.targetWID = static_cast<decltype(order.targetWID)>(targetWID);
	order.attackParams.tactic = static_cast<TacticType>(tactic);
	{ mc2::order_desk::SourceScope src_("techlayer_279"); setGeneralTacOrder(order, mc2::order_desk::OrderWriter::LayerAttack); }
	st.target = targetWID;
	if (mc2_diag::tagRequested("SMARTER_AI"))
		mc2::fmt::print_err("[SMARTER_AI] attack wid={} target={} level={} tactic={} morale={:.2f} t={:.2f}\n", vehicleWID, targetWID, mc2::fmt::as_i32(level), mc2::fmt::safe(tactic_table::name(tactic)), static_cast<double>(st.morale.value), static_cast<double>(now));
}

// TBR1 save section: the focus board and every touched warrior's unit state. Absent in older saves (fresh state), empty when the layer never ran.
namespace mc2::save {

Bytes saveTechBrainSection() {
	std::vector<std::uint32_t> ids;
	for (std::uint32_t i = 0; i < MAX_WARRIORS; ++i) {
		MechWarrior* w = MechWarrior::warriorList[i];
		if (w && w->isUsed() && w->techStateRef().touched()) ids.push_back(i);
	}
	if (ids.empty()) return {};
	Archive a;
	g_board.serialize(a);
	auto n = static_cast<std::uint32_t>(ids.size());
	a(n);
	for (std::uint32_t id : ids) {
		a(id);
		tb::serializeUnitState(a, MechWarrior::warriorList[id]->techStateRef());
	}
	return a.good() ? a.bytes() : Bytes{};
}

bool restoreTechBrainSection(std::span<const std::uint8_t> payload, std::uint32_t) {
	if (tb::levelFromAi(mc2::rules::current().ai) < 0) return true;   // optional data must not wake the layer in a Stock or Magic mission
	Archive a(payload);
	tb::FocusBoard board;
	board.serialize(a);
	std::uint32_t n = 0;
	a(n);
	if (a.good() && n > MAX_WARRIORS) a.reject("techbrain_count");
	struct Staged { std::uint32_t id = 0; tb::UnitState state; };
	std::vector<Staged> staged;
	for (std::uint32_t i = 0; a.good() && i < n; ++i) {
		Staged s;
		a(s.id);
		if (!a.good()) break;
		if (s.id >= MAX_WARRIORS || !MechWarrior::warriorList[s.id] || !MechWarrior::warriorList[s.id]->isUsed()) { a.reject("techbrain_warrior"); break; }
		tb::serializeUnitState(a, s.state);
		staged.push_back(s);
	}
	if (!a.finish()) return false;
	g_board = board;
	g_boardGeneration = mc2::brainpolicy::generation();   // the restored board is this session's: the next think must not clear it
	for (const auto& s : staged) MechWarrior::warriorList[s.id]->techStateRef() = s.state;
	return true;
}

}  // namespace mc2::save

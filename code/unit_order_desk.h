// The table that says who may write a unit's general order: today's rules (warrior_brain.cpp:292-299, warrior_alarms.cpp:206,
// warrior_ai_rules.h) as one function. Header only; nothing in the game calls it yet.
#pragma once

#include <cstdint>

#include "warrior_ai_rules.h"

namespace mc2::order_desk {

// The numbers are fixed for good (they go into saves later): new writers only before Count.
enum class OrderWriter : std::uint8_t {
	Unknown = 0, Script, Ingress, PilotLance, GoalPlan, EnhancedHold, TechScriptVerb, MagicRule, LayerRetreat, LayerAttack,
	Reissue,   // an order that is carried out or re-sent writes itself again (tacordr.cpp, warrior.cpp)
	GameRule,  // engine rules and test fixtures (link-up, mission update, warrior_combat)
	Count
};

constexpr const char* name(OrderWriter w) {
	switch (w) {
		case OrderWriter::Unknown:        return "Unknown";
		case OrderWriter::Script:         return "Script";
		case OrderWriter::Ingress:        return "Ingress";
		case OrderWriter::PilotLance:     return "PilotLance";
		case OrderWriter::GoalPlan:       return "GoalPlan";
		case OrderWriter::EnhancedHold:   return "EnhancedHold";
		case OrderWriter::TechScriptVerb: return "TechScriptVerb";
		case OrderWriter::MagicRule:      return "MagicRule";
		case OrderWriter::LayerRetreat:   return "LayerRetreat";
		case OrderWriter::LayerAttack:    return "LayerAttack";
		case OrderWriter::Reissue:        return "Reissue";
		case OrderWriter::GameRule:       return "GameRule";
		case OrderWriter::Count:          break;
	}
	return "";
}

constexpr bool valid(std::uint8_t w) { return w < static_cast<std::uint8_t>(OrderWriter::Count); }

struct Facts {
	bool routeOwned = false, techBrain = false, sameCode = false, sameTarget = false, sameWayPoint = false;
	bool layerWithdraws = false;  // the caller computes it (layerWithdrawsUnit); the desk does not call it
	bool curIsWithdraw = false, planIsMove = false;
};

enum class Verdict : std::uint8_t { Admit, AbsorbedByRoute, DropRepeat, DropLayerHolds, DropKeepsWithdraw };

constexpr Verdict admits(OrderWriter w, const Facts& f) {
	if (w == OrderWriter::GoalPlan) {
		if (!warrior_ai::goalPlanWritesOrder(f.techBrain, f.sameCode, f.sameTarget, f.sameWayPoint, f.layerWithdraws))
			return f.layerWithdraws ? Verdict::DropLayerHolds : Verdict::DropRepeat;
		if (warrior_ai::goalPlanMoveKeepsWithdraw(f.curIsWithdraw, f.planIsMove))
			return Verdict::DropKeepsWithdraw;
	}
	if (f.routeOwned)
		return Verdict::AbsorbedByRoute;
	return Verdict::Admit;
}

constexpr bool admitted(Verdict v) { return v == Verdict::Admit; }

// Who is applying an order right now. Set where an order is applied, put back on every way out; one value per thread (a simulation
// worker runs the step), so a scope never outlives the call that opened it.
inline thread_local OrderWriter t_currentWriter = OrderWriter::Unknown;

inline OrderWriter current() { return t_currentWriter; }

struct WriterScope {
	explicit WriterScope(OrderWriter w) : earlier_(t_currentWriter) { t_currentWriter = w; }
	~WriterScope() { t_currentWriter = earlier_; }
	WriterScope(const WriterScope&) = delete;
	WriterScope& operator=(const WriterScope&) = delete;
private:
	OrderWriter earlier_;
};

// Names a writer that has no door yet; only read for the ORDER_DESK diagnostic line.
inline thread_local const char* t_fixedSource = nullptr;

struct SourceScope {
	explicit SourceScope(const char* s) : earlier_(t_fixedSource) { t_fixedSource = s; }
	~SourceScope() { t_fixedSource = earlier_; }
	SourceScope(const SourceScope&) = delete;
	SourceScope& operator=(const SourceScope&) = delete;
private:
	const char* earlier_;
};

// Called every simulation step: with the tag on, registers the line at process exit.
void arm();
// One write that reached the general-order setter. `absorbed` = the route check refused it.
void countWrite(bool absorbed, OrderWriter writer, int orderCode, unsigned unitId, const void* caller);
// Prints the writers line (tag ORDER_DESK on) and starts the next mission's counts at zero.
void missionEnd();

}  // namespace mc2::order_desk

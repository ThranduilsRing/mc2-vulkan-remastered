// Trigger: code/unit_order_desk.h (who may write a unit's general order).
#include "doctest.h"

#include "unit_order_desk.h"

#include <cstring>

using namespace mc2::order_desk;
using mc2::warrior_ai::goalPlanMoveKeepsWithdraw;
using mc2::warrior_ai::goalPlanWritesOrder;

static constexpr int kWriters = static_cast<int>(OrderWriter::Count);

static Facts bits(int m) {  // the seven facts other than routeOwned
	Facts f;
	f.techBrain = m & 1; f.sameCode = m & 2; f.sameTarget = m & 4; f.sameWayPoint = m & 8;
	f.layerWithdraws = m & 16; f.curIsWithdraw = m & 32; f.planIsMove = m & 64;
	return f;
}

TEST_CASE("order desk: the route owns the order, every writer asks it") {
	Facts f; f.routeOwned = true;
	for (int w = 0; w < kWriters; ++w)
		if (static_cast<OrderWriter>(w) != OrderWriter::GoalPlan)
			CHECK(admits(static_cast<OrderWriter>(w), f) == Verdict::AbsorbedByRoute);
	CHECK(admits(OrderWriter::GoalPlan, f) == Verdict::AbsorbedByRoute);
}

TEST_CASE("order desk: only the goal plan is held by the unit rules") {
	for (int m = 0; m < 128; ++m) {
		Facts f = bits(m);
		for (int w = 0; w < kWriters; ++w)
			if (static_cast<OrderWriter>(w) != OrderWriter::GoalPlan)
				CHECK(admits(static_cast<OrderWriter>(w), f) == Verdict::Admit);
		CHECK(admitted(admits(OrderWriter::GoalPlan, f)) ==
			(goalPlanWritesOrder(f.techBrain, f.sameCode, f.sameTarget, f.sameWayPoint, f.layerWithdraws) &&
			 !goalPlanMoveKeepsWithdraw(f.curIsWithdraw, f.planIsMove)));
	}
}

TEST_CASE("order desk: the goal plan's own rules are asked before the route, and name their reason") {
	Facts f; f.techBrain = true; f.layerWithdraws = true; f.routeOwned = true;
	CHECK(admits(OrderWriter::GoalPlan, f) == Verdict::DropLayerHolds);
	f = Facts(); f.curIsWithdraw = true; f.planIsMove = true;
	CHECK(admits(OrderWriter::GoalPlan, f) == Verdict::DropKeepsWithdraw);
	f = Facts(); f.techBrain = f.sameCode = f.sameTarget = f.sameWayPoint = true;
	CHECK(admits(OrderWriter::GoalPlan, f) == Verdict::DropRepeat);
}

TEST_CASE("order desk: writer names and numbers") {
	for (int a = 0; a < kWriters; ++a) {
		CHECK(*name(static_cast<OrderWriter>(a)) != '\0');
		for (int b = a + 1; b < kWriters; ++b)
			CHECK(std::strcmp(name(static_cast<OrderWriter>(a)), name(static_cast<OrderWriter>(b))) != 0);
	}
	static_assert(!valid(static_cast<std::uint8_t>(OrderWriter::Count)) && !valid(255) && valid(0));
	static_assert(static_cast<int>(OrderWriter::GameRule) == 11 && static_cast<int>(OrderWriter::Count) == 12);
}

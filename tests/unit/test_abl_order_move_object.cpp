// The real ordermovetoobject binding body (code/ablmc2_orders.cpp) against scripted arguments:
// a valid target with no current pilot fails the order instead of reporting success.
#include "doctest.h"

#include <deque>

namespace abl_order_move_to_object_slice {

inline constexpr long TACORDER_FAILURE = 0;
inline constexpr long MIN_UNIT_PART_ID = 1;
inline constexpr long MAX_UNIT_PART_ID = 100;
inline constexpr int ORDER_ORIGIN_COMMANDER = 1;

struct GameObject {};
using GameObjectPtr = GameObject*;

struct MechWarrior {
	long orderMoveToObject(bool, bool, int, GameObjectPtr, int, int, bool) { ++calls; return TACORDER_FAILURE; }
	int calls = 0;
};

MechWarrior* CurWarrior = nullptr;
GameObject validTarget;
std::deque<int> integerArgs;
bool skipOrder = false;
long pushedResult = -1;

GameObjectPtr getObject(long id) { return id == 1000 ? &validTarget : nullptr; }
long ABLi_popInteger() {
	const long value = integerArgs.front();
	integerArgs.pop_front();
	return value;
}
bool ABLi_popBoolean() { return false; }
bool ABLi_getSkipOrder() { return skipOrder; }
void ABLi_pushInteger(long value) { pushedResult = value; }

#include "order_move_to_object.inc"

}  // namespace

TEST_CASE("ordermovetoobject with a valid target and no current pilot fails") {
	using namespace abl_order_move_to_object_slice;
	CurWarrior = nullptr;
	skipOrder = false;
	integerArgs = {1000};
	pushedResult = -1;
	execOrderMoveToObject();
	CHECK(pushedResult == TACORDER_FAILURE);
	CHECK(integerArgs.empty());
}

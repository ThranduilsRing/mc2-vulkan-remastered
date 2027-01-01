// TechScript bridge (order 1986): the table against the real registry, who may call, the arguments, the queue.
#include "doctest.h"
#include "ablmc2_internal.h"
#include "brain_order_intent.h"
#include "brain_special_internal.h"
#include "techscript_bridge.h"
#include <string>
#include <vector>

using namespace techscript;

namespace {

struct Registry {
	Registry () { initABL(); }
	~Registry () { ABLi_close(); }
};

// A stand-in for "a unit Special": prepare only tests the pointer, a queued call is stored, not run.
MechWarrior* fakeUnit () { return reinterpret_cast<MechWarrior*>(static_cast<uintptr_t>(0x10)); }

Outcome prepare (const char* line, const BridgeCaller& who, std::string& why) {
	BridgeCall call;
	return bridgePrepare(line, who, call, why);
}

}  // namespace

TEST_CASE("bridge: the table equals the registry, and a removed or changed row fails the check") {
	Registry registry;
	CHECK(bridgeRows().size() == 336);
	CHECK(bridgeSelfCheck().empty());
	std::vector<BridgeRow> rows(bridgeRows().begin(), bridgeRows().end());
	rows.erase(rows.begin() + 5);
	CHECK(bridgeSelfCheck(rows).find("has no row in the table") != std::string::npos);
	rows = std::vector<BridgeRow>(bridgeRows().begin(), bridgeRows().end());
	rows[5].params = "ZZ";
	CHECK(bridgeSelfCheck(rows).find("the script command takes") != std::string::npos);
}

TEST_CASE("bridge: who may call, which arguments") {
	Registry registry;
	BridgeCaller unit;
	unit.unit = fakeUnit();
	BridgeCaller mission;
	mission.missionRunner = true;
	std::string why;

	const uint32_t before = bridgeEntries();
	CHECK(prepare("Object.Objectexists 999999", BridgeCaller{}, why) == Outcome::RunNow);
	CHECK(why.empty());
	CHECK(bridgeEntries() == before + 1);

	BridgeCall move;
	CHECK(bridgePrepare("Unit.OrderMoveTo 2112 1002 0 TRUE", unit, move, why) == Outcome::Queue);
	CHECK(bridgeRows()[move.row].name == std::string("ordermoveto"));
	MechBrainRuntime runtime;
	CHECK(emitBrainBridgeIntent(&runtime, 7, move));
	CHECK(runtime.pendingIntentCount == 1);
	CHECK(runtime.pendingIntents[0].kind == BrainIntentKind::BRIDGE);

	CHECK(prepare("Unit.OrderMoveTo 2112 TRUE", unit, why) == Outcome::Refused);
	CHECK(why.find("argument 1 of Unit.OrderMoveTo needs three numbers") == 0);
	CHECK(prepare("Mission.AddMoney 5000", unit, why) == Outcome::Refused);
	CHECK(why.find("only a mission Special may call this") != std::string::npos);
	CHECK(prepare("Mission.AddMoney 5000", mission, why) == Outcome::RunNow);
	CHECK(prepare("Unit.SetPilotState 3", unit, why) == Outcome::Refused);
	CHECK(why.find("belongs to the old script system") != std::string::npos);
	CHECK(prepare("Camera.SetCameraposition 0 NaN 0", unit, why) == Outcome::Refused);
	CHECK(prepare("Unit.OrderMoveTo 0 99999999999 0 TRUE", unit, why) == Outcome::Refused);
	CHECK(prepare("Unit.OrderMoveTo 1 2 3", BridgeCaller{}, why) == Outcome::Refused);	// no unit
	CHECK(prepare("Timer.SetTimer 1 1", mission, why) == Outcome::Refused);	// stops the game on a bad timer
	CHECK(prepare("Camera.SetCameraposition 1 2 3 4", unit, why) == Outcome::Refused);
	CHECK(prepare("Unit.Orderwoveto 1 2 3 TRUE", unit, why) == Outcome::Refused);
	CHECK(why.find("nearest: ordermoveto") != std::string::npos);
	CHECK(prepare("Unit.OrderWithdraw", unit, why) == Outcome::Queue);
}

TEST_CASE("bridge: a unit's selection is its own for the call and restored after") {
	GameObjectPtr saved = CurObject;
	CurObject = reinterpret_cast<GameObjectPtr>(static_cast<uintptr_t>(0x20));
	{
		BridgeUnitScope scope(nullptr);
		CHECK(CurObject == nullptr);
	}
	CHECK(CurObject == reinterpret_cast<GameObjectPtr>(static_cast<uintptr_t>(0x20)));
	CurObject = saved;
}

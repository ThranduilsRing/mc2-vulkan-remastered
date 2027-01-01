// TechScript bridge (order 1986): the table against the real registry, who may call, the arguments, the queue.
#include "doctest.h"
#include "ablmc2_internal.h"
#include "brain_order_intent.h"
#include "brain_special_internal.h"
#include "mech_brain_runtime.h"
#include "save_brain_section.h"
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

TEST_CASE("bridge: a class says what the command does (a read that consumes or writes is not a read)") {
	Registry registry;
	auto classOf = [](const char* name) { return bridgeFind(name) ? bridgeFind(name)->cls : BridgeClass::Vm; };
	for (const char* name : {"getobjectivesuccess", "getobjectivefailed", "getenemydestroyed", "getfriendlydestroyed", "setrevealed"})
		CHECK(classOf(name) == BridgeClass::World);	// they clear a flag or scan the sensors
	CHECK(classOf("getnextpilotevent") == BridgeClass::Self);	// it removes the event
	CHECK(classOf("iscontact") == BridgeClass::Self);	// it selects the contact
	CHECK(classOf("setbismsg") == BridgeClass::Show);	// text on the screen, no game state
	std::string why;
	CHECK(prepare("Mission.GetEnemyDestroyed", BridgeCaller{}, why) == Outcome::Refused);	// a unit or Read caller may not consume it
}

TEST_CASE("bridge: a unit read after a queued call queues too, so it sees what the call set") {
	Registry registry;
	BridgeCaller unit;
	unit.unit = fakeUnit();
	std::string why;
	CHECK(prepare("Unit.GetTarget 1", unit, why) == Outcome::RunNow);
	CHECK(prepare("Unit.HasMoveGoal", unit, why) == Outcome::RunNow);
	unit.afterQueued = true;
	CHECK(prepare("Unit.HasMoveGoal", unit, why) == Outcome::Queue);
	// every class, not only unit reads: a -1 argument reads the selection the queued call makes
	CHECK(prepare("Unit.SetRadio -1 FALSE", unit, why) == Outcome::Queue);
	CHECK(prepare("Unit.PlaySpeech -1 5", unit, why) == Outcome::Queue);
	CHECK(prepare("Debug.SetDebugString -1 0 \"target\"", unit, why) == Outcome::Queue);
	CHECK(prepare("Object.Objectexists 999999", unit, why) == Outcome::Queue);
	unit.afterQueued = false;
	CHECK(prepare("Object.Objectexists 999999", unit, why) == Outcome::RunNow);
	unit.unit = nullptr;
	unit.afterQueued = true;
	CHECK(prepare("Object.Objectexists 999999", unit, why) == Outcome::RunNow);	// a mission Special has no unit queue
}

TEST_CASE("bridge bookkeeping is isolated from script variables") {
	MechBrainRuntime runtime;
	MechBrainRuntime other;
	// a script clears or pre-sets a marker word (first and last) before its line runs: refused, nothing is suppressed or repeated
	for (const char* key : {"__bridge.0", "__bridge.7"}) {
		handleVarSet(key, "0", 0, &runtime.varStore, 4);
		handleVarSet(key, "4294967295", 0, &runtime.varStore, 4);
	}
	for (unsigned idx : {0u, 1u, 31u, 224u, 255u}) CHECK_FALSE(bridgeLineFired(runtime.varStore, idx));
	CHECK(runtime.varStore.count == 0);
	// a line runs and is marked; a script then clears it: still fired, also after save and load
	bridgeLineMarkFired(runtime.varStore, 0);
	bridgeLineMarkFired(runtime.varStore, 255);
	handleVarSet("__bridge.0", "0", 0, &runtime.varStore, 4);
	handleVarSet("__bridge.7", "0", 0, &runtime.varStore, 4);
	CHECK(bridgeLineFired(runtime.varStore, 0));
	CHECK(bridgeLineFired(runtime.varStore, 255));
	mc2::save::Archive writer;
	mc2::save::serializeBrainRuntime(writer, runtime);
	REQUIRE(writer.good());
	mc2::save::Archive reader(writer.bytes());
	MechBrainRuntime loaded;
	mc2::save::serializeBrainRuntime(reader, loaded);
	REQUIRE(reader.finish());
	CHECK(bridgeLineFired(loaded.varStore, 0));
	CHECK(bridgeLineFired(loaded.varStore, 255));
	CHECK_FALSE(bridgeLineFired(loaded.varStore, 1));
	// ordinary variables still work, in the unit store; a mission-scope write never reaches the markers; another unit is separate
	handleVarSet("bridge_probe", "5", 0, &runtime.varStore, 4);
	CHECK(std::string(runtime.varStore.get("bridge_probe", VarScope::Unit)) == "5");
	handleVarSet("__bridge.0", "0", 1, &runtime.varStore, 4);
	CHECK(bridgeLineFired(runtime.varStore, 0));
	CHECK_FALSE(bridgeLineFired(other.varStore, 0));
}

TEST_CASE("bridge: an accepted once-only line stays fired across save and load, past 16 lines") {
	MechBrainRuntime runtime;
	for (unsigned idx : {0u, 15u, 16u, 31u, 32u, 200u, 255u}) {
		CHECK_FALSE(bridgeLineFired(runtime.varStore, idx));
		REQUIRE(bridgeLineCanRecord(runtime.varStore, idx));
		bridgeLineMarkFired(runtime.varStore, idx);
	}
	mc2::save::Archive writer;
	mc2::save::serializeBrainRuntime(writer, runtime);
	REQUIRE(writer.good());
	MechBrainRuntime loaded;
	mc2::save::Archive reader(writer.bytes());
	mc2::save::serializeBrainRuntime(reader, loaded);
	REQUIRE(reader.finish());
	for (unsigned idx : {0u, 15u, 16u, 31u, 32u, 200u, 255u}) CHECK(bridgeLineFired(loaded.varStore, idx));
	CHECK_FALSE(bridgeLineFired(loaded.varStore, 1));
	CHECK_FALSE(bridgeLineFired(loaded.varStore, 254));
	CHECK_FALSE(bridgeLineCanRecord(loaded.varStore, 256));	// beyond the body cap: does not run
	MechBrainRuntime other;
	CHECK_FALSE(bridgeLineFired(other.varStore, 16));	// another unit keeps its own bits
}

TEST_CASE("bridge: each argument keeps its type, its value and its place") {
	Registry registry;
	BridgeCaller mission;
	mission.missionRunner = true;
	std::string why;
	BridgeCall c;
	CHECK(bridgePrepare("Debug.MCPrint 1.5", mission, c, why) == Outcome::RunNow);
	CHECK(c.kind[0] == 1);
	CHECK(bridgePrepare("Debug.MCPrint TRUE", mission, c, why) == Outcome::RunNow);
	CHECK(c.kind[0] == 2);
	CHECK(c.value[0] == 1);
	CHECK(bridgePrepare("Debug.MCPrint FALSE", mission, c, why) == Outcome::RunNow);
	CHECK(c.kind[0] == 2);
	CHECK(c.value[0] == 0);
	CHECK(bridgePrepare("Screen.SetTextMsg 1 \"\" 3", mission, c, why) == Outcome::RunNow);
	CHECK(c.kind[1] == 3);	// the empty text still holds its place
	CHECK(c.value[2] == 3);
	CHECK(bridgePrepare("Debug.AblPrint \"hi\" 2147483647", mission, c, why) == Outcome::RunNow);
	CHECK(c.kind[1] == 0);
	CHECK(c.value[1] == 2147483647);	// not the old sentinel
}

TEST_CASE("bridge: a whole-number sum that leaves 32 bits is refused") {
	Registry registry;
	BridgeCaller mission;
	mission.missionRunner = true;
	std::string why;
	CHECK(prepare("Mission.AddMoney 2147483647+1", mission, why) == Outcome::Refused);
	CHECK(prepare("Mission.AddMoney -2147483647+-2", mission, why) == Outcome::Refused);
	CHECK(prepare("Mission.AddMoney 2147483646+1", mission, why) == Outcome::RunNow);
}

TEST_CASE("bridge: a batch keeps one selection for a unit's calls and gives it back") {
	CurContact = nullptr;
	{
		BridgeBatch batch(nullptr);
		CurContact = reinterpret_cast<GameObjectPtr>(static_cast<uintptr_t>(0x30));	// as selectcontact does
		BridgeUnitScope inner(nullptr);	// what bridgeRun opens for the next call
		CHECK(CurContact == reinterpret_cast<GameObjectPtr>(static_cast<uintptr_t>(0x30)));
	}
	CHECK(CurContact == nullptr);
	{
		BridgeUnitScope alone(nullptr);	// no batch: every call starts clean
		CurContact = reinterpret_cast<GameObjectPtr>(static_cast<uintptr_t>(0x30));
		{
			BridgeUnitScope next(nullptr);
			CHECK(CurContact == nullptr);
		}
	}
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

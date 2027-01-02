// 2237: the game's order functions as recorders, for test_brain_dispatch_rows.cpp, which runs the real brain_special_dispatch.cpp.
#ifdef MC2_BRAIN_ROWS   // set for a selected build of test_brain_dispatch_rows only: the full program has other definitions of some of these
#include "brain_execution_policy.h"
#include "brain_order_intent.h"
#include "techscript_bridge.h"
#include "gameobj.h"
#include "mover.h"
#include "team.h"
#include "terrain.h"
#include "warrior.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace brainrows {
struct Order { TacticalOrderCode code; long targetWID; float point[3]; };
std::vector<Order> orders;
int clearMoves = 0;
int priorityWrites = 0;
Team* warriorTeam = nullptr;
uint32_t timeMs = 0;
int armor = 100;
}  // namespace brainrows

void MechWarrior::setGeneralTacOrder(TacticalOrder order, mc2::order_desk::OrderWriter) {
    brainrows::Order o{order.code, static_cast<long>(order.targetWID), {}};
    if (order.code == TACTICAL_ORDER_MOVETO_POINT && order.moveParams.wayPath.numPoints > 0)
        for (int i = 0; i < 3; ++i) o.point[i] = order.moveParams.wayPath.points[i];
    brainrows::orders.push_back(o);
}
void MechWarrior::clearMoveOrders() { ++brainrows::clearMoves; }
long MechWarrior::setTargetPriority(long, long, long, long, long) { ++brainrows::priorityWrites; return 0; }
TeamPtr MechWarrior::getTeam() { return brainrows::warriorTeam; }

void TacticalOrder::init(OrderOriginType origin_, TacticalOrderCode code_, bool unitOrder_) {
    origin = origin_;
    code = code_;
    unitOrder = unitOrder_;
    targetWID = 0;
    moveParams.wayPath.numPoints = 0;
}
void TacticalOrder::initWayPath(LocationNodePtr path) {
    moveParams.wayPath.numPoints = 1;
    moveParams.wayPath.curPoint = 0;
    moveParams.wayPath.points[0] = path->location.x;
    moveParams.wayPath.points[1] = path->location.y;
    moveParams.wayPath.points[2] = path->location.z;
}
unsigned long GameObject::getWatchID(bool) { return watchID; }   // the fake targets of the rows carry theirs
long TacticalOrder::pack(MoverGroupPtr, MoverPtr) { return 0; }

uint32_t getBrainTickIndex() { return 0; }
uint32_t getBrainTimeMs() { return brainrows::timeMs; }

namespace mc2::brainpolicy {
Policy g_policy = Policy::TechBrain;
std::uint32_t g_generation = 1;
bool networkMatch() { return false; }
}  // namespace mc2::brainpolicy

// The bridge has no interpreter here: a bridge word is unknown, as before the bridge existed, except two reads that the
// 1988 rows use (`getid` is 7, `getarmorpts` is brainrows::armor, set by the pass).
namespace techscript {
namespace {
const BridgeRow kFakeRows[] = {
    {"getarmorpts", "i", 'i', BridgeClass::Read, 0, 0, {0, 0, 0}},
    {"getid", "", 'i', BridgeClass::ReadSelf, 0, 0, {0, 0, 0}},
    {"setintegermemory", "ii", 0, BridgeClass::Self, 0, 0, {0, 0, 0}},   // queued: writes mem[] when commitBrainIntents runs it
    {"getintegermemory", "i", 'i', BridgeClass::ReadSelf, 0, 0, {0, 0, 0}},
    {"selectobject", "i", 0, BridgeClass::Self, 0, 0, {0, 0, 0}},
};
int mem[8];
}  // namespace
std::span<const BridgeRow> bridgeRows() { return kFakeRows; }
const BridgeRow* bridgeFind(const char* word) {
    std::string name(word ? word : "");
    name.resize(std::min(name.size(), name.find_first_of(" \t")));
    name = name.substr(name.rfind('.') == std::string::npos ? 0 : name.rfind('.') + 1);
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const BridgeRow& row : kFakeRows)
        if (name == row.name) return &row;
    return nullptr;
}
std::string bridgeNearest(const char*) { return {}; }
uint32_t bridgeEntries() { return 0; }
Outcome bridgePrepare(const char* line, const BridgeCaller& who, BridgeCall& call, std::string& why) {
    const BridgeRow* row = bridgeFind(line);
    if (!row) { why = "no bridge here"; return Outcome::Refused; }
    call = {};
    call.row = static_cast<uint16_t>(row - kFakeRows);
    const char* args = std::strpbrk(line, " 	");
    if (args) std::sscanf(args, "%d %d", &call.value[0], &call.value[1]);
    if (row->cls == BridgeClass::Self) return Outcome::Queue;
    return who.unit && who.afterQueued ? Outcome::Queue : Outcome::RunNow;   // as the real bridge: every unit call after a queued one
}
BridgeResult bridgeRun(const BridgeCall& call, MechWarrior*) {
    BridgeResult r;
    if (call.row == 2) { mem[call.value[0] & 7] = call.value[1]; return r; }
    r.type = 'i';
    r.integer = call.row == 0 ? brainrows::armor : call.row == 3 ? mem[call.value[0] & 7] : 7;
    return r;
}
void bridgeReport(const char* where, const char* reason) { std::fprintf(stderr, "[TECHSCRIPT_BRIDGE] %s: %s\n", where ? where : "", reason); }
BridgeUnitScope::BridgeUnitScope(MechWarrior*) {}
BridgeUnitScope::~BridgeUnitScope() {}
BridgeBatch::BridgeBatch(MechWarrior* unit) : scope_(unit), prev_(nullptr), prevOpen_(false) {}
BridgeBatch::~BridgeBatch() {}
}  // namespace techscript

// What the player-intent and patrol code of the same file reaches; the rows never run it.
long TacticalOrder::status(MechWarrior*) { return 0; }
MoverPtr MechWarrior::getVehicle() { return nullptr; }
void MechWarrior::setBrainRuntimeMode(BrainRuntimeMode) {}
MovePath* MechWarrior::getMovePath() { return nullptr; }
int Mover::ammoReachable(long) { return 0; }
TriggerAreaManager* Mover::triggerAreaMgr = nullptr;
GameObjectPtr GameObjectManager::get(int) { return nullptr; }
MoverPtr Team::getMover(long) { return nullptr; }
bool Team::teamLineOfSight(glm::vec3, float) { return false; }
glm::vec3 Terrain::mapTopLeft3d;
TeamPtr Team::home = nullptr;
#endif  // MC2_BRAIN_ROWS

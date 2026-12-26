#include "save_field_probe.h"
#include "warrior_pilot_codec.h"
#include <iterator>
#include <string>

namespace {
// Independent declaration census. Structured binding arity catches additions
// even when they fit inside old padding. Never generate this from the codec.
#define CENSUS(T, ...) auto census(T& value) { \
    auto& [__VA_ARGS__] = value; return std::tie(__VA_ARGS__); }
CENSUS(RadioLog, lastUnderFire, weaponsIneffective, weaponsOut, lastContact,
    lastMessageType, lastMessage, lastMessageTime)
CENSUS(AttackerRec, WID, lastTime)
CENSUS(PilotAlarm, code, numTriggers, trigger)
CENSUS(TargetPriority, type, params)
CENSUS(TargetPriorityList, size, list)
CENSUS(WayPath, numPoints, curPoint, points, mode)
CENSUS(TacOrderMoveParams, wayPath, faceObject, wait, mode, escapeTile, jump,
    fromArea, keepMoving)
CENSUS(TacOrderAttackParams, type, method, range, tactic, aimLocation, pursue,
    obliterate, alpha, targetPoint)
CENSUS(TacticalOrder, id, time, delayedTime, lastTime, unitOrder, subOrder,
    origin, code, moveParams, attackParams, targetWID, targetObjectClass,
    selectionIndex, stage, statusCode, lastMoveGoal, pointLocalMoverId, groupFlags, data)
CENSUS(QueuedTacOrder, id, point, packedData, tactic, marker, moveMode)
CENSUS(PathStep, cell, distanceToGoal, destination, direction, area)
CENSUS(MovePath, goal, target, numSteps, numStepsWhenNotPaused, curStep, cost,
    stepList, marked, globalStep)
CENSUS(GlobalPathStep, startDoor, thruArea, goalDoor, start, goal, goalCell, costToGoal)
CENSUS(SaveableMoveOrders, time, origin, speedType, speedVelocity, speedState,
    speedThrottle, goalType, goalObjectWID, goalObjectPosition, goalLocation,
    nextUpdate, newGoal, wayPath, numWayPts, curWayPt, curWayDir, pathType,
    originalGlobalGoal, globalGoalLocation, globalPath, numGlobalSteps,
    curGlobalStep, path, timeOfLastStep, moveState, moveStateGoal, twisting,
    yieldTime, yieldState, waitForPointTime, run)
CENSUS(AttackOrders, time, origin, type, targetWID, targetPoint, aimLocation,
    pursue, tactic, targetTime)
CENSUS(SituationOrders, time, mode, defFormation, curFormation, openFire,
    uponFireOnly, fireRange, fireOdds, guardObjectWID)
CENSUS(MechWarriorData, used, name, callsign, videoStr, audioStr, brainStr,
    index, paintScheme, photoIndex, rank, skills, professionalism,
    professionalismModifier, decorum, decorumModifier, aggressiveness, courage,
    baseCourage, wounds, health, status, escapesThruEjection, radioLog, notMineYet,
    teamId, vehicleWID, numSkillUses, numSkillSuccesses, numMechKills,
    numPhysicalAttacks, skillRank, skillPoints, originalSkills, startingSkills,
    specialtySkills, killed, numKilled, descID, nameIndex, timeOfLastOrders,
    attackers, numAttackers, attackRadius, memory, debugStrings, brainUpdate,
    combatUpdate, movementUpdate, weaponsStatus, weaponsStatusResult,
    useGoalPlan, mainGoalAction, mainGoalObjectWID, mainGoalLocation,
    mainGoalControlRadius, lastGoalPathSize, lastGoalPath, newTacOrderReceived,
    tacOrder, lastTacOrder, curTacOrder, alarm, alarmHistory, alarmPriority,
    curPlayerOrderFromQueue, tacOrderQueueLocked, tacOrderQueueExecuting,
    tacOrderQueueLooping, numTacOrdersQueued, tacOrderQueue, tacOrderQueueIndex,
    nextTacOrderId, lastTacOrderId, coreScanTargetWID, coreAttackTargetWID,
    coreMoveTargetWID, targetPriorityList, brainState, willHelp, moveOrders,
    attackOrders, situationOrders, lastTargetWID, lastTargetTime,
    lastTargetObliterate, lastTargetFriendly, lastTargetConserveAmmo, keepMoving,
    orderState, debugFlags, oldPilot, warriorBrainHandle)
#undef CENSUS

template<class T> void pattern(T& v, unsigned& seed) {
    if constexpr (std::is_array_v<T>) for (auto& item : v) pattern(item, seed);
    else if constexpr (requires { census(v); })
        std::apply([&](auto&... fields) { (pattern(fields, seed), ...); }, census(v));
    else if constexpr (std::is_same_v<T, MemoryCell>)
        v = std::bit_cast<MemoryCell>(0x7fc12345u); // union payload is not a numeric float
    else if constexpr (std::is_same_v<T, glm::vec3>) {
        pattern(v.x, seed); pattern(v.y, seed); pattern(v.z, seed);
    } else if constexpr (std::is_pointer_v<T>) v = reinterpret_cast<T>(uintptr_t(1));
    else if constexpr (std::is_enum_v<T> && requires { enum_in_domain(T{}, int32_t{}); }) {
        // Order enums are range-checked on decode (LG14 0fae150de): an out-of-domain pattern value drops the whole order.
        int32_t bits = 1;
        for (int tries = 0; tries < 31; ++tries) {
            bits = static_cast<int32_t>(1 + seed++ % 31);
            if (enum_in_domain(T{}, bits)) break;
        }
        v = static_cast<T>(bits);
    }
    else v = static_cast<T>(1 + seed++ % 31);
}
template<class T> void clear(T& v) {
    if constexpr (std::is_array_v<T>) for (auto& item : v) clear(item);
    else if constexpr (requires { census(v); })
        std::apply([](auto&... fields) { (clear(fields), ...); }, census(v));
    else if constexpr (std::is_same_v<T, MemoryCell>) v.integer = 0;
    else v = T{};
}
template<class T> bool same(T& a, T& b) {
    if constexpr (std::is_array_v<T>) {
        for (size_t i=0; i<std::size(a); ++i) if (!same(a[i], b[i])) return false;
        return true;
    } else if constexpr (requires { census(a); }) {
        auto left = census(a), right = census(b);
        return [&]<size_t... I>(std::index_sequence<I...>) {
            return (same(std::get<I>(left), std::get<I>(right)) && ...);
        }(std::make_index_sequence<std::tuple_size_v<decltype(left)>>{});
    } else if constexpr (std::is_same_v<T, MemoryCell>)
        return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
    else return a == b;
}
void fillAll(MechWarriorData& v) {
    unsigned seed = 1;
    pattern(v, seed);
    v.lastGoalPathSize = MAX_SAVED_GLOBAL_PATH;
    v.moveOrders.numGlobalSteps = MAX_SAVED_GLOBAL_PATH;
    v.moveOrders.numWayPts = MAX_WAYPTS;
    v.targetPriorityList.size = MAX_TARGET_PRIORITIES;
    v.numTacOrdersQueued = MAX_QUEUED_TACORDERS_PER_WARRIOR;
    // Counts index killed[], attackers[] and trigger[] on use; canonicalizeWarrior refuses a pattern value past the array.
    v.numKilled = static_cast<int>(std::size(v.killed));
    v.numAttackers = static_cast<int>(std::size(v.attackers));
    for (auto& al : v.alarm) al.numTriggers = static_cast<decltype(al.numTriggers)>(std::size(al.trigger));
    for (auto& al : v.alarmHistory) al.numTriggers = static_cast<decltype(al.numTriggers)>(std::size(al.trigger));
    for (auto& p : v.moveOrders.path) p.numSteps = p.numStepsWhenNotPaused = MAX_STEPS_PER_MOVEPATH;
    for (auto& t : v.tacOrder) t.moveParams.wayPath.numPoints = MAX_WAYPTS;
    v.lastTacOrder.moveParams.wayPath.numPoints = MAX_WAYPTS;
    v.curTacOrder.moveParams.wayPath.numPoints = MAX_WAYPTS;
    for (auto& t : v.tacOrder) { t.attackParams.method = ATTACKMETHOD_RANGED; t.attackParams.alpha = true; }
    v.lastTacOrder.attackParams.method = v.curTacOrder.attackParams.method = ATTACKMETHOD_RANGED;
    v.lastTacOrder.attackParams.alpha = v.curTacOrder.attackParams.alpha = true;
}
}

TEST_CASE("save fields: MechWarriorData independent recursive census") {
    MechWarriorData sample{}, decoded{};
    fillAll(sample);
    REQUIRE(mc2::save::canonicalizeWarrior(sample));
    clear(decoded); // independent zeroing prevents default values hiding omissions
    SavedQueueTargets targets, restored;
    targets.targets.assign(MAX_QUEUED_TACORDERS_PER_WARRIOR, 19);
    auto bytes = mc2::save::encodeWarriorRecord({sample, targets});
    REQUIRE_FALSE(bytes.empty());
    REQUIRE(mc2::save::decodeWarriorRecord(bytes, decoded, restored));
    CHECK(same(sample, decoded));
    CHECK(restored.targets == targets.targets);
    // A missing scalar, nested scalar, union or array element must be caught.
    decoded.health = 0; CHECK_FALSE(same(sample, decoded)); decoded.health = sample.health;
    decoded.tacOrder[1].statusCode = 0; CHECK_FALSE(same(sample, decoded));
    decoded.tacOrder[1].statusCode = sample.tacOrder[1].statusCode;
    decoded.moveOrders.path[1].stepList[199].area = 0; CHECK_FALSE(same(sample, decoded));
    decoded.moveOrders.path[1].stepList[199].area = sample.moveOrders.path[1].stepList[199].area;
    decoded.memory[59].integer = 0; CHECK_FALSE(same(sample, decoded));
    bytes.pop_back();
    CHECK_FALSE(mc2::save::decodeWarriorRecord(bytes, decoded, restored));
}

TEST_CASE("save fields: single-destination move orders retain their implicit waypoint") {
    MechWarriorData sample{}, restored{};
    fillAll(sample);
    auto& order = sample.curTacOrder;
    order.code = TACTICAL_ORDER_MOVETO_POINT;
    auto& path = order.moveParams.wayPath;
    path.numPoints = 0;
    path.points[0] = -3392.0f;
    path.points[1] = 234.0f;
    path.mode[0] = TRAVEL_MODE_FAST;

    REQUIRE(mc2::save::canonicalizeWarrior(sample));
    SavedQueueTargets targets, restoredTargets;
    targets.targets.assign(MAX_QUEUED_TACORDERS_PER_WARRIOR, 19);
    auto bytes = mc2::save::encodeWarriorRecord({sample, targets});
    REQUIRE(bytes.size() > 8);
    CHECK(bytes[4] == 2);
    REQUIRE(mc2::save::decodeWarriorRecord(bytes, restored, restoredTargets));
    const auto& loaded = restored.curTacOrder.moveParams.wayPath;
    CHECK(loaded.numPoints == 0);
    CHECK(loaded.points[0] == -3392.0f);
    CHECK(loaded.points[1] == 234.0f);
    CHECK(loaded.mode[0] == TRAVEL_MODE_FAST);
    CHECK(loaded.points[3] == 0.0f);
}

TEST_CASE("save fields: a zero-waypoint withdraw order keeps its destination") {
    MechWarriorData sample{}, restored{};
    auto& order = sample.curTacOrder;
    order.code = TACTICAL_ORDER_WITHDRAW;
    order.moveParams.wayPath.numPoints = 0;
    order.moveParams.wayPath.points[0] = 120.0f;
    order.moveParams.wayPath.points[1] = -45.0f;
    order.moveParams.wayPath.points[2] = 7.0f;
    REQUIRE(mc2::save::canonicalizeWarrior(sample));
    SavedQueueTargets targets, restoredTargets;
    const auto bytes = mc2::save::encodeWarriorRecord({sample, targets});
    REQUIRE(mc2::save::decodeWarriorRecord(bytes, restored, restoredTargets));
    const auto& loaded = restored.curTacOrder.moveParams.wayPath;
    CHECK(loaded.points[0] == 120.0f);
    CHECK(loaded.points[1] == -45.0f);
    CHECK(loaded.points[2] == 7.0f);
}

TEST_CASE("save fields: pending commander jump and running capture retain implicit fields") {
    MechWarriorData sample{}, restored{};
    fillAll(sample);
    auto& jump = sample.tacOrder[0];
    jump.code = TACTICAL_ORDER_JUMPTO_POINT;
    jump.origin = ORDER_ORIGIN_COMMANDER;
    jump.moveParams.wayPath.numPoints = 0;
    jump.moveParams.wayPath.points[0] = -3392.0f;
    jump.moveParams.wayPath.points[1] = 234.0f;
    jump.moveParams.wayPath.points[2] = 56.0f;
    auto& capture = sample.curTacOrder;
    capture.code = TACTICAL_ORDER_CAPTURE;
    capture.moveParams.wayPath.numPoints = 0;
    capture.moveParams.wayPath.mode[0] = TRAVEL_MODE_FAST;
    REQUIRE(mc2::save::canonicalizeWarrior(sample));
    SavedQueueTargets targets, restoredTargets;
    targets.targets.assign(MAX_QUEUED_TACORDERS_PER_WARRIOR, 19);
    const auto bytes = mc2::save::encodeWarriorRecord({sample, targets});
    REQUIRE(mc2::save::decodeWarriorRecord(bytes, restored, restoredTargets));
    const auto& jumpPath = restored.tacOrder[0].moveParams.wayPath;
    CHECK(jumpPath.numPoints == 0);
    CHECK(jumpPath.points[0] == -3392.0f);
    CHECK(jumpPath.points[1] == 234.0f);
    CHECK(jumpPath.points[2] == 56.0f);
    const auto& capturePath = restored.curTacOrder.moveParams.wayPath;
    CHECK(capturePath.numPoints == 0);
    CHECK(capturePath.mode[0] == TRAVEL_MODE_FAST);
}

TEST_CASE("save fields: warrior derived tails are deterministic and active paused steps survive") {
    MechWarriorData sample{}, restored{};
    fillAll(sample);
    sample.moveOrders.path[0].numSteps = 0; // paused, not empty
    sample.moveOrders.path[0].numStepsWhenNotPaused = 2;
    sample.curTacOrder.moveParams.wayPath.numPoints = 1;
    sample.numTacOrdersQueued = 1;
    REQUIRE(mc2::save::canonicalizeWarrior(sample));
    CHECK(sample.moveOrders.path[0].stepList[1].area != 0);
    CHECK(sample.moveOrders.path[0].stepList[2].area == 0);
    CHECK(sample.curTacOrder.moveParams.wayPath.points[3] == 0);
    CHECK(sample.tacOrderQueue[1].packedData[0] == 0);
    CHECK(sample.tacOrderQueue[0].marker == nullptr);
    SavedQueueTargets targets, decodedTargets;
    targets.targets = {77};
    const auto bytes = mc2::save::encodeTaggedRecord(mc2::save::WarriorRecord{sample, targets}, mc2::save::warriorDataTag);
    REQUIRE(mc2::save::decodeWarriorRecord(bytes, restored, decodedTargets));
    CHECK(same(sample, restored));
    sample.moveOrders.path[0].numStepsWhenNotPaused = 201;
    CHECK_FALSE(mc2::save::canonicalizeWarrior(sample));
    sample.moveOrders.path[0].numStepsWhenNotPaused = 2;
    sample.curTacOrder.moveParams.wayPath.numPoints = std::numeric_limits<long>::max();
    CHECK_FALSE(mc2::save::canonicalizeWarrior(sample));
}

TEST_CASE("save fields: an out-of-domain order enum drops only that order (LG14)") {
    MechWarriorData sample{}, decoded{};
    fillAll(sample);
    REQUIRE(mc2::save::canonicalizeWarrior(sample));
    SavedQueueTargets targets, restored;
    targets.targets.assign(MAX_QUEUED_TACORDERS_PER_WARRIOR, 19);
    sample.tacOrder[1].code = static_cast<TacticalOrderCode>(9999);
    const auto bytes = mc2::save::encodeTaggedRecord(mc2::save::WarriorRecord{sample, targets}, mc2::save::warriorDataTag);
    REQUIRE_FALSE(bytes.empty());
    clear(decoded);
    int dropped = -1;
    REQUIRE(mc2::save::decodeWarriorRecord(bytes, decoded, restored, &dropped));
    CHECK(dropped == 1);
    CHECK(decoded.tacOrder[1].code == TACTICAL_ORDER_NONE);   // the bad order was reset by TacticalOrder::init()
    CHECK(decoded.tacOrder[1].id == 0);
    CHECK(decoded.tacOrder[1].time == -1.0);
    CHECK(same(decoded.tacOrder[0], sample.tacOrder[0]));      // its neighbours survive
    CHECK(same(decoded.tacOrder[2], sample.tacOrder[2]));
}

TEST_CASE("save fields: an order enum outside a TacticalOrder rejects the record (warrior_enum_domain)") {
    // No MechWarriorData field outside the orders is a domain enum today, so the guard is driven through the codec directly.
    mc2::save::Archive writer;
    std::int32_t outOfDomain = 99;
    writer(outOfDomain);
    const auto bytes = writer.bytes();
    mc2::save::Archive reader(bytes);
    mc2::save::WarriorCodec codec(reader);
    AttackType type = ATTACK_TO_DESTROY;
    codec.field(type);
    CHECK_FALSE(reader.good());
    CHECK(type == ATTACK_TO_DESTROY);   // an unnamed enumerator is never produced
    CHECK(codec.droppedOrders == 0);
}

TEST_CASE("save fields: a pending order keeps its slot-zero run mode with no waypoints") {
    // attack, refit, get-fixed and recover read wayPath.mode[0] for the run flag although they carry no waypoints.
    for (const auto code : {TACTICAL_ORDER_ATTACK_OBJECT, TACTICAL_ORDER_REFIT, TACTICAL_ORDER_GETFIXED, TACTICAL_ORDER_RECOVER}) {
        MechWarriorData sample{}, restored{};
        sample.tacOrder[0].code = code;
        sample.tacOrder[0].moveParams.wayPath.numPoints = 0;
        sample.tacOrder[0].moveParams.wayPath.mode[0] = TRAVEL_MODE_FAST;
        sample.tacOrder[0].moveParams.wayPath.mode[1] = TRAVEL_MODE_FAST; // beyond the count: still derived zero
        REQUIRE(mc2::save::canonicalizeWarrior(sample));
        CHECK(sample.tacOrder[0].moveParams.wayPath.mode[0] == TRAVEL_MODE_FAST);
        CHECK(sample.tacOrder[0].moveParams.wayPath.mode[1] == 0);
        SavedQueueTargets targets, decodedTargets;
        const auto bytes = mc2::save::encodeTaggedRecord(mc2::save::WarriorRecord{sample, targets}, mc2::save::warriorDataTag);
        REQUIRE_FALSE(bytes.empty());
        REQUIRE(mc2::save::decodeWarriorRecord(bytes, restored, decodedTargets));
        CHECK(restored.tacOrder[0].code == code);
        CHECK(restored.tacOrder[0].moveParams.wayPath.mode[0] == TRAVEL_MODE_FAST);
    }
}

TEST_CASE("save fields: killed/attacker counts outside their arrays fail canonicalize") {
    const int killedCap = static_cast<int>(std::size(MechWarriorData{}.killed));
    const int attackCap = static_cast<int>(std::size(MechWarriorData{}.attackers));
    for (const int n : {0, 1, killedCap}) {
        MechWarriorData v{};
        v.numKilled = n;
        CHECK(mc2::save::canonicalizeWarrior(v));
    }
    for (const int n : {killedCap + 1, -1, INT32_MAX}) {
        MechWarriorData v{};
        v.numKilled = n;
        CHECK_FALSE(mc2::save::canonicalizeWarrior(v));
    }
    for (const int n : {0, 1, attackCap}) {
        MechWarriorData v{};
        v.numAttackers = n;
        CHECK(mc2::save::canonicalizeWarrior(v));
    }
    for (const int n : {attackCap + 1, -1, INT32_MAX}) {
        MechWarriorData v{};
        v.numAttackers = n;
        CHECK_FALSE(mc2::save::canonicalizeWarrior(v));
    }
}

TEST_CASE("save fields: alarm trigger counts outside trigger[] fail canonicalize (Astra 12-19 #170)") {
    for (const int n : {0, 1, MAX_ALARM_TRIGGERS}) {
        MechWarriorData v{};
        v.alarm[0].numTriggers = static_cast<unsigned char>(n);
        v.alarmHistory[0].numTriggers = static_cast<unsigned char>(n);
        CHECK(mc2::save::canonicalizeWarrior(v));
    }
    for (const int n : {MAX_ALARM_TRIGGERS + 1, 255}) {
        MechWarriorData a{};
        a.alarm[1].numTriggers = static_cast<unsigned char>(n);
        CHECK_FALSE(mc2::save::canonicalizeWarrior(a));
        MechWarriorData h{};
        h.alarmHistory[1].numTriggers = static_cast<unsigned char>(n);
        CHECK_FALSE(mc2::save::canonicalizeWarrior(h));
    }
}

// The names are keys in pilot and save files, the misspelled one included.
TEST_CASE("pilot files: specialty skill key names and their order are fixed") {
    const char* const names[] = {
        "LightMechSpecialist", "LaserSpecialist", "LightACSpecialist", "MediumACSpecialist", "SRMSpecialist", "SmallArmsSpecialist",
        "SensorProfileSpecialist", "ToughnessSpecialist", "MediumMechSpecialist", "PulseLaserSpecialist", "ERLaserSpecialist",
        "LRMSpecialist", "Scout", "LongJump", "HevayMechSpecialist", "PPCSpecialist", "HeavyACSpecialist", "ShortRangeSpecialist",
        "MediumRangeSpecialist", "LongRangeSpecialist", "AssaultMechSpecialist", "GaussSpecialist", "SharpShooter"};
    REQUIRE(std::size(names) == std::size(SpecialtySkillsTable));
    for (size_t i = 0; i < std::size(names); ++i) CHECK(std::string(SpecialtySkillsTable[i]) == names[i]);
}

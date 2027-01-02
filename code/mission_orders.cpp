// Mission: order entry and authored routes, the order fixtures and the order simulation tick.
// Declared in the class headers; shared names in mission_internal.h.
#include "Gates/match_settings.h"
#include "steady_ticks.h"
#include "tacticaloverview.h"
#include "game_rules.h"
#include "footprints.h"
#include "vk_scene_renderer.h"
#include <atomic>
#include "effect_resources.h"
#include "render_submissions.h"
#include "objective_script_bridge.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GuiRuntime/GuiRuntime.h"
#ifdef MC2_IMGUI
#include "../GuiRuntime/EditorInspector.h"
#endif
#include "script_reveal.h"
//******************************************************************************************
//	mission_orders.cpp - order entry and routes of the mission class (split out of mission.cpp)
//		Missions are what scenarios were in MechCommander 1.
//
//	MechCommander 2
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

//----------------------------------------------------------------------------------

#include "mission_internal.h"
#include "tacmap.h"
#include "mission_init_frame.h"
#include "render_view.h"
#include "render_resource_owners.h"
#include "mc2fmt.h"
#include "content_error.h"
#include "group_goals_core.h"
#include "command_replay.h"
#include "net/runtime.h"
#include "unit_owner.h"
#include "coop_authority.h"
#include "unit_owner_local.h"
#include "gate_in_the_way.h"
#include "net/user_paths.h"
#include "sim_tick_clock.h"
#include "sim_speed.h"
#include <algorithm>
#include <cstdio>
#include <vector>
#include <chrono>

#include "../GameOS/gameos/gos_dev_shell.h"
#include "../GameOS/gameos/gos_render.h"
#include <algorithm>
#include <limits>
#include <imgui.h>
#include "../GameOS/gameos/hitch_stats.h"
#include "../GameOS/gameos/utils/colour_grade.h"
#include "mission_load_guard.h"
#include "../GameOS/include/mc2_mission_scope.h"
#include <cstring>
#include <string>

namespace {
struct MissionOrderAccess {
    Mission& owner;
    MoverPtr resolve(mc2::sim::ObjectRef ref) const {
        if (!(ref.slot & 0x80000000u)) return owner.resolveOrderRecipient(ref);
        // Runtime additions are not FIT Parts. Preserve their engine handle and
        // watch incarnation instead of aliasing an original mission roster slot.
        auto* object = ObjectManager->get(static_cast<long>(ref.slot & 0x7fffffffu));
        return object && object->isMover() && object->getExists() &&
            object->getWatchID(false) == ref.generation ? static_cast<MoverPtr>(object) : nullptr;
    }
    float simulationTime() const { return scenarioTime; }
    bool admitsAlpha(MoverPtr mover) const {
        return mover->getObjectClass() == BATTLEMECH &&
            static_cast<BattleMech*>(mover)->canAlphaStrike();
    }
    std::uint32_t validatePlayer(const mc2::sim::OrderEnvelope& e) const;
    mc2::sim::ApplicationOutcome applyPlayer(const mc2::sim::OrderEnvelope& e, mc2::sim::ObjectRef ref) const;
    void installed(const mc2::sim::OrderEnvelope& e, mc2::sim::ObjectRef ref) const {
        owner.recordAuthoredInstallation(e, ref);
    }
};
using MissionOrderApplication = mc2::sim::MoverOrderApplication<::TacticalOrder, MissionOrderAccess>;
}

namespace mission_orders {
bool PeerAdmission::permitted(const mc2::sim::OrderSource& source, const mc2::sim::OrderEnvelope& e) const {
        if (!mc2::net::active() || source.kind != mc2::sim::SourceKind::Peer ||
            source.sourceId < mc2::net::peerSourceBase || source.sourceId >= mc2::net::peerSourceBase + 2) return false;
        auto ui = source;
        ui.kind = mc2::sim::SourceKind::UI;
        const MissionOrderAccess access{owner};
        const MissionOrderApplication application(access);
        auto reason = access.validatePlayer(e);
        for (std::uint32_t i = 0; !reason && i < e.recipients.size(); ++i)
            reason = application.validateRecipient(e, e.recipients[i], i);
        if (reason) {
            mc2::fmt::print_err("Multiplayer live admission rejected: tick={} source={} sequence={} reason={}\n",
                e.applyTick, e.sourceId, e.sequence, reason);
            if (e.sourceId == mc2::net::peerSourceBase + mc2::net::localSlot() && e.applyTick != lastRefusal && soundSystem) {
                lastRefusal = e.applyTick;
                soundSystem->playDigitalSample(INVALID_GUI);
            }
            return false;
        }
        return application.permitted(ui, e);
}
}

namespace {
static_assert(std::to_underlying(TACTICAL_ORDER_NONE) == 0 && std::to_underlying(TACTICAL_ORDER_STOP) == 11 && std::to_underlying(TACTICAL_ORDER_MOVETO_POINT) == 2);
static_assert(std::to_underlying(TACTICAL_ORDER_TRAVERSE_PATH) == 6 && std::to_underlying(TACTICAL_ORDER_PATROL_PATH) == 7);
static_assert(ORDER_ORIGIN_PLAYER == 0 && ORDER_ORIGIN_COMMANDER == 1);

// Target identities retain the authored/runtime part ID plus the watch incarnation;
// recipient identities remain the mission's existing roster bindings.
GameObject* playerOrderTarget(mc2::sim::ObjectRef ref) {
    return resolvePlayerOrderTarget(ref, [](std::uint32_t watchId) { return ObjectManager->getByWatchID(watchId); });
}
std::uint32_t MissionOrderAccess::validatePlayer(const mc2::sim::OrderEnvelope& e) const {
    using namespace mc2::sim;
    if (mc2::net::active() && mc2::net::coopSeats() && mc2::owner::matchSeats().commander[1] != mc2::owner::none) {
        // Seats with a commander each: one rule, the same on both PCs, read from the units now (it runs again when the order is applied).
        const auto& seats = mc2::owner::matchSeats();
        const auto* commander = std::get_if<CommanderId>(&e.issuer);
        std::vector<mc2::owner::Recipient> recipients;
        for (auto ref : e.recipients) {   // both reference forms resolve to the unit
            auto* mover = resolve(ref);
            mc2::owner::Recipient r{-1, -1, mover != nullptr && mover->getExists(), false, false, false};
            if (r.exists) r = {static_cast<int>(mover->getCommanderId()), static_cast<int>(mover->getTeamId()), true, mover->isDestroyed(), mover->getAwake(), mover->isOnGUI()};
            recipients.push_back(r);
        }
        const bool seat = e.sourceId >= mc2::net::peerSourceBase && e.sourceId < mc2::net::peerSourceBase + mc2::owner::seatCount;
        const auto refusal = seat && commander
            ? mc2::owner::mayOrder(seats, static_cast<int>(e.sourceId - mc2::net::peerSourceBase), static_cast<int>(commander->value), recipients)
            : mc2::owner::Refusal::senderNotASeat;
        if (refusal != mc2::owner::Refusal::none) {
            // The admission line carries only the reason code; this one says which rule and what the first recipient read.
            const mc2::owner::Recipient first = recipients.empty() ? mc2::owner::Recipient{} : recipients.front();
            mc2::fmt::print_err("Multiplayer co-op order refused: rule={} source={} issuer={} recipients={} first: commander={} team={} exists={} destroyed={} awake={} onGui={}\n",
                std::to_underlying(refusal), e.sourceId, commander ? static_cast<int>(commander->value) : -1, recipients.size(),
                first.commander, first.team, first.exists, first.destroyed, first.awake, first.onGui);
            return static_cast<std::uint32_t>(MoverOrderRejection::Permission);
        }
    } else if (mc2::net::active()) {
        if (e.sourceId < mc2::net::peerSourceBase || e.sourceId >= mc2::net::peerSourceBase + 2 ||
            e.issuer != OrderIssuer{CommanderId{0}}) return static_cast<std::uint32_t>(MoverOrderRejection::Permission);
        for (auto ref : e.recipients) {
            // A starting unit can also be addressed by its runtime handle. Both
            // forms must pass the same ownership check after resolution.
            auto* mover = resolve(ref);
            if (!mover || mover->getTeamId() != 0 || mover->getCommanderId() != 0 ||
                mc2::net::unitSlot(mover->getWatchID(false)) != e.sourceId - mc2::net::peerSourceBase)
                return static_cast<std::uint32_t>(MoverOrderRejection::Permission);
        }
    }
    if (e.queueMode != QueueMode::Replace && e.queueMode != QueueMode::Append)
        return static_cast<std::uint32_t>(MoverOrderRejection::UnsupportedMode);
    if (e.payload.kind < OrderKind::Wait || e.payload.kind > OrderKind::Recover ||
        e.payload.orderId > 0x7fffffffULL || e.payload.formationOrdinal > MAX_MOVERS + 1u ||
        (e.payload.move && e.payload.move->wayPath.points.size() > static_cast<std::size_t>(MAX_WAYPTS)) ||
        (e.payload.target && !playerOrderTarget(*e.payload.target)) ||
        (e.payload.move && std::ranges::any_of(e.payload.move->wayPath.points, mc2::net::absurdPoint)) ||
        (e.payload.attack && mc2::net::absurdPoint(e.payload.attack->targetPoint)))
        return static_cast<std::uint32_t>(MoverOrderRejection::UnsupportedPayload);
    return 0;
}
mc2::sim::ApplicationOutcome MissionOrderAccess::applyPlayer(
    const mc2::sim::OrderEnvelope& e, mc2::sim::ObjectRef ref) const {
    using namespace mc2::sim;
    auto* mover = resolve(ref);
    ::TacticalOrder legacy;
    legacy.init(ORDER_ORIGIN_PLAYER, static_cast<TacticalOrderCode>(e.payload.kind), e.payload.unitOrder);
    legacy.id = static_cast<long>(e.payload.orderId);
    legacy.subOrder = e.payload.subOrder;
    legacy.groupFlags = e.payload.groupFlags;
    if (e.payload.move) {
        const auto& m = *e.payload.move;
        legacy.moveParams.wayPath.numPoints = static_cast<long>(m.wayPath.points.size());
        legacy.moveParams.wayPath.curPoint = static_cast<long>(m.wayPath.curPoint);
        for (std::size_t i = 0; i < m.wayPath.points.size(); ++i) {
            const auto& p = m.wayPath.points[i];
            legacy.moveParams.wayPath.points[i * 3] = p.x;
            legacy.moveParams.wayPath.points[i * 3 + 1] = p.y;
            legacy.moveParams.wayPath.points[i * 3 + 2] = p.z;
            legacy.moveParams.wayPath.mode[i] = static_cast<unsigned char>(m.wayPath.mode[i]);
        }
        legacy.moveParams.faceObject = m.faceObject; legacy.moveParams.wait = m.wait;
        legacy.moveParams.mode = static_cast<SpecialMoveMode>(m.mode);
        legacy.moveParams.escapeTile = m.escapeTile; legacy.moveParams.jump = m.jump;
        legacy.moveParams.fromArea = m.fromArea; legacy.moveParams.keepMoving = m.keepMoving;
    }
    if (e.payload.attack) {
        const auto& a = *e.payload.attack;
        legacy.attackParams.type = static_cast<::AttackType>(a.type);
        legacy.attackParams.method = static_cast<::AttackMethod>(a.method);
        legacy.attackParams.range = static_cast<::FireRangeType>(a.range);
        legacy.attackParams.tactic = tactic_table::sim_to_legacy<::TacticType>(a.tactic);
        if (a.aimLocation < MECH_BODY_LOCATION_ANY || a.aimLocation >= NUM_MECH_BODY_LOCATIONS)
            return {RecipientStatus::Rejected, static_cast<std::uint32_t>(MoverOrderRejection::UnsupportedPayload)};
        legacy.attackParams.aimLocation = a.aimLocation;
        legacy.attackParams.pursue = a.pursue; legacy.attackParams.obliterate = a.obliterate;
        legacy.attackParams.alpha = a.alpha;
        legacy.attackParams.targetPoint = glm::vec3(a.targetPoint.x, a.targetPoint.y, a.targetPoint.z);
    }
    if (e.payload.target) {
        auto* target = playerOrderTarget(*e.payload.target);
        if (!target) return {RecipientStatus::Rejected, static_cast<std::uint32_t>(MoverOrderRejection::MissingRecipient)};
        legacy.targetWID = target->getWatchID(false);
        legacy.targetObjectClass = target->getObjectClass();
    }
    const bool queued = e.queueMode == QueueMode::Append;
    if (queued) mover->getPilot()->setExecutingQueue(legacy.moveParams.mode == MOVE_MODE_MINELAYING);
    const auto selection = mover->selectionIndex;
    mover->selectionIndex = static_cast<std::int32_t>(e.payload.formationOrdinal) - 1;
    const auto result = mover->handleTacticalOrder(legacy, 0, queued);
    mover->selectionIndex = selection;
    return result == 0 ? ApplicationOutcome{} : ApplicationOutcome{RecipientStatus::Rejected,
        static_cast<std::uint32_t>(MoverOrderRejection::HandlerFailure)};
}
static_assert(ORDERSTATE_GENERAL == 0 && ORDERSTATE_PLAYER == 1);

bool submitOrderFixture(const char*, std::string& data, std::string& error) {
    const bool ok = mission && mission->runOrderIngressFixture();
    mc2::fmt::print_err("[ORDER_INGRESS_FIXTURE v1] event=submit ok={} mission={}\n", ok, mission != nullptr);
    if (!ok) {
        error = mission ? "mission-content fixture admission failed (see fixture admission log)" : "mission unavailable";
        return false;
    }
    data = "{}";
    return true;
}
bool checkOrderFixture(const char*, std::string& data, std::string& error) {
    const bool ok = mission && mission->orderIngressFixtureApplied();
    mc2::fmt::print_err("[ORDER_INGRESS_FIXTURE v1] event=check ok={} mission={}\n", ok, mission != nullptr);
    if (!ok) {
        error = mission ? "mission-content fixture did not install and automatically retire every receipt" : "mission unavailable";
        return false;
    }
    data = "{}";
    return true;
}
bool authoredOrderEvidence(const char*, std::string& data, std::string& error) {
    if (!mission) { error = "mission unavailable"; return false; }
    data = mission->authoredRouteEvidence();
    return true;
}
}

void Mission::resetOrderIngress() {
    fieldGuide = {};
    missionTest = {};
    orderRecipients.clear();
    authoredMissionText.clear();
    authoredOpordPilots.clear();
    authoredRoutes.clear();
    routeExecutions.clear();
    rejectedRouteSignals.clear();
    nextPartIncarnation = nextPilotIncarnation = nextRouteExecution = nextOrderRevision = 1;
    authoredDiagnostics.clear();
    orderFixtureReceipt.reset();
    orderFixtureApplied = false;
    orderFixtureSubmitted = orderFixtureCompleted = 0;
    orderIngress.reset();
}
void Mission::bindOrderRecipients() {
    // Session tokens isolate recipient slots; route identities belong to this mission.
    if (!orderRecipients.empty()) return;
    for (long partId = 1; partId <= numParts; ++partId) {
        auto* object = ObjectManager->getByWatchID(parts[partId].objectWID);
        if (!object || !object->isMover() || !object->getPilot() || !object->getExists()) continue;
        auto* mover = static_cast<MoverPtr>(object);
        if (nextPartIncarnation == std::numeric_limits<std::uint64_t>::max() ||
            nextPilotIncarnation == std::numeric_limits<std::uint64_t>::max()) {
            for (auto& route : authoredRoutes) {
                if (route.originalPart != partId || route.diagnosed) continue;
                diagnoseAuthoredRoute(route.originalPart, route.selectedPart, route.pilot, "Rejected", "identity");
                route.diagnosed = true;
            }
            continue;
        }
        orderRecipients.push_back({{static_cast<std::uint32_t>(orderRecipients.size() + 1), 1},
            partId, static_cast<std::uint32_t>(parts[partId].objectWID), mover, mover->getPilot()});
        orderRecipients.back().partIncarnation = nextPartIncarnation++;
        orderRecipients.back().pilotIncarnation = nextPilotIncarnation++;
    }
    gos_dev_shell::registerCommand("order_ingress_fixture_submit", submitOrderFixture);
    gos_dev_shell::registerCommand("order_ingress_fixture_check", checkOrderFixture);
    gos_dev_shell::registerCommand("authored_order_evidence", authoredOrderEvidence);
    if (mc2::gate::get<"MC2_DEV_SHELL">())
        mc2::fmt::print_err("[ORDER_INGRESS_FIXTURE v1] event=registered recipients={}\n", orderRecipients.size());
}
// Co-op proof roster (--mp-roster N): clone the first Team 0 commander-0 mech's Part N-count times so the 4+4 split
// shows in a real pair run. Runs after initInterface (addMover feeds the force-group bar), binding each clone as an order recipient, in a fixed order and
// position, so the spawn is identical on host and client.
std::vector<MoverPtr> Mission::playerUnits() {
    std::vector<MoverPtr> units;
    for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
        auto* mover = ObjectManager->getMover(i);
        if (mover->getTeamId() == 0 && mc2::owner::isPlayer(mover->getCommanderId())) units.push_back(mover);
    }
    return units;
}
void Mission::topUpCoopRoster() {
    if (!mc2::net::active() || !parts) return;
    const bool seats = mc2::net::coopSeats();
    const long guest = mc2::owner::matchSeats().commander[1];
    long count = 0, templatePart = 0, perSeat[2] = {0, 0};
    for (long partId = 1; partId <= numParts; ++partId) {
        auto* object = ObjectManager->getByWatchID(parts[partId].objectWID);
        if (!object || !object->isMover() || !object->getExists()) continue;
        auto* mover = static_cast<MoverPtr>(object);
        const long owner = mover->getCommanderId();
        if (mover->getTeamId() != 0 || (owner != 0 && !(seats && owner == guest))) continue;
        if (!mover->isOnGUI()) continue;   // a hidden link-up unit is not a playable unit yet (same test as the result box)
        if (!templatePart && owner == 0 && mover->getObjectClass() == BATTLEMECH) templatePart = partId;
        ++count;
        ++perSeat[owner == 0 ? 0 : 1];
    }
    const long target = count + static_cast<long>(mc2::net::coopTopUp(true, mc2::net::rosterTarget(), static_cast<std::uint32_t>(count), templatePart != 0, seats));
    if (!templatePart || target <= count) return;
    const Part base = parts[templatePart];
    const auto origin = static_cast<MoverPtr>(ObjectManager->getByWatchID(base.objectWID))->getPosition();
    // Open ground next to the first mech, from the map and the movers alone: the same list on both PCs.
    std::vector<std::pair<int, int>> taken;
    for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
        if (!ObjectManager->getMover(i)->getExists()) continue;
        int row = 0, col = 0;
        ObjectManager->getMover(i)->getCellPosition(row, col);
        taken.emplace_back(row, col);
    }
    int originRow = 0, originCol = 0;
    land->worldToCell(origin, originRow, originCol);
    const auto occupied = [&taken](long r, long c) { return std::ranges::find(taken, std::pair<int, int>(static_cast<int>(r), static_cast<int>(c))) != taken.end(); };
    const auto cells = mc2::goal_search::spawnCells(originRow, originCol, target - count, *GameMap, *land, occupied);
    if (static_cast<long>(cells.size()) < target - count)
        mc2::fmt::print_err("[MP_ROSTER v1] not enough open ground next to the first mech: {} of {} units placed\n", cells.size(), target - count);
    for (long n = count; n < target && n - count < static_cast<long>(cells.size()); ++n) {
        MoverInitData data{};
        std::strcpy(data.pilotFileName, "pmp_flash");
        std::strcpy(data.brainFileName, "pbrain");
        data.rosterIndex = 255; data.gestureID = 2;
        data.active = true; data.exists = true; data.capturable = false;
        data.variant = base.variantNum;
        data.baseColor = base.baseColor; data.highlightColor1 = base.highlightColor1; data.highlightColor2 = base.highlightColor2;
        // With seats the copy goes to the seat with fewer units (the host on a tie), so the split stays even.
        const long seatFor = seats && perSeat[1] < perSeat[0] ? guest : base.commanderID;
        if (seats) ++perSeat[seatFor == guest ? 1 : 0];
        data.commanderID = static_cast<char>(seatFor);
        data.teamID = base.teamId;
        data.objNumber = base.objNumber;
        data.controlType = base.controlType;
        data.controlDataType = base.controlDataType;
        glm::vec3 pos = cells[static_cast<std::size_t>(n - count)];
        pos.z = land ? land->getTerrainElevation(pos) : 0.0f;
        data.position = pos; data.rotation = base.rotation;
        const long handle = addMover(&data);
        if (handle <= 0) break;
        auto* grown = static_cast<PartPtr>(std::realloc(parts, sizeof(Part) * (numParts + 2)));
        if (!grown) break;
        parts = grown;
        parts[++numParts] = base;
        parts[numParts].commanderID = seatFor;
        parts[numParts].objectWID = ObjectManager->get(handle)->getWatchID();
        parts[numParts].position = pos;
        auto* spawned = static_cast<MoverPtr>(ObjectManager->get(handle));
        orderRecipients.push_back({{static_cast<std::uint32_t>(orderRecipients.size() + 1), 1},
            static_cast<std::int64_t>(numParts), static_cast<std::uint32_t>(parts[numParts].objectWID), spawned, spawned->getPilot()});
        orderRecipients.back().partIncarnation = nextPartIncarnation++;
        orderRecipients.back().pilotIncarnation = nextPilotIncarnation++;
        if (mc2_diag::tagRequested("MP_ROSTER"))
            mc2::fmt::print_err("[MP_ROSTER v1] spawned part={} slot={} of={}\n", numParts, n, target);
    }
}
void Mission::admitAuthoredRoutes() {
    using namespace mc2::sim;
    for (auto& route : authoredRoutes) {
        if (route.diagnosed) continue;
        const auto ref = orderRecipient(route.originalPart);
        auto* mover = ref ? resolveOrderRecipient(*ref) : nullptr;
        if (!mover || mover->getCommanderId() < 0 || route.pilot >= MAX_WARRIORS ||
            mover->getPilot() != MechWarrior::warriorList[route.pilot]) {
            diagnoseAuthoredRoute(route.originalPart, route.selectedPart, route.pilot, "Rejected", "recipient");
            route.diagnosed = true;
            continue;
        }
        OrderEnvelope envelope;
        envelope.sourceId = 1;
        envelope.sequence = orderIngress.queue().sources().front().nextSequence;
        envelope.issuer = CommanderId{static_cast<std::uint32_t>(mover->getCommanderId())};
        envelope.recipients = {*ref};
        envelope.payload.orderId = route.originalPart;
        envelope.payload.origin = OrderOrigin::Commander;
        envelope.payload.kind = route.kind;
        envelope.payload.move.emplace();
        envelope.payload.move->wayPath = route.path;
        const auto receipt = submitMissionOrder(orderSession(), std::move(envelope));
        if (receipt) route.receiptId = receipt->receiptId;
        else {
            diagnoseAuthoredRoute(route.originalPart, route.selectedPart, route.pilot, "Rejected", "admission");
            route.diagnosed = true;
        }
    }
}
void Mission::recordAuthoredInstallation(const mc2::sim::OrderEnvelope& e, mc2::sim::ObjectRef ref) {
    for (auto& route : authoredRoutes) {
        if (!route.receiptId || route.installed || route.diagnosed || route.originalPart != e.payload.orderId ||
            e.sourceId != 1 || orderRecipient(route.originalPart) != ref) continue;
        auto* mover = resolveOrderRecipient(ref);
        if (!mover || route.pilot >= MAX_WARRIORS || mover->getPilot() != MechWarrior::warriorList[route.pilot]) continue;
        if (nextRouteExecution == std::numeric_limits<std::uint64_t>::max() ||
            nextOrderRevision == std::numeric_limits<std::uint64_t>::max()) {
            diagnoseAuthoredRoute(route.originalPart, route.selectedPart, route.pilot, "Rejected", "identity");
            route.diagnosed = true;
            continue;
        }
        const auto& binding = orderRecipients[ref.slot - 1];
        mc2::sim::RouteExecution execution;
        execution.key = {binding.partIncarnation, nextRouteExecution++};
        execution.pilotIncarnation = binding.pilotIncarnation;
        execution.originalPart = route.originalPart;
        execution.selectedPart = route.selectedPart;
        execution.pilot = route.pilot;
        execution.stance = route.stance;
        execution.commander = mover->getCommanderId();
        execution.kind = route.kind;
        execution.path = route.path;
        execution.revision = nextOrderRevision++;
        execution.lastTransitionTick = e.applyTick;
        routeExecutions.push_back(std::move(execution));
        route.installed = true;
        mc2::fmt::print_err("[AUTHORED_ORDER v1] status=Installed original={} selected={} pilot={} stance={} points={}\n",
            route.originalPart, route.selectedPart, route.pilot, route.stance, route.path.points.size());
    }
}
bool Mission::routeLive(const mc2::sim::RouteExecution& route) {
    const auto binding = std::ranges::find(orderRecipients, route.key.partIncarnation,
        &OrderRecipientBinding::partIncarnation);
    if (binding == orderRecipients.end()) return false;
    auto* mover = resolveOrderRecipient(binding->ref);
    return mover && !mover->isDisabled() && route.pilot < MAX_WARRIORS &&
        binding->pilotIncarnation == route.pilotIncarnation &&
        mover->getPilot() == MechWarrior::warriorList[route.pilot] &&
        mover->getPilot()->getStatus() == WARRIOR_STATUS_NORMAL && mover->getCommanderId() == route.commander;
}
mc2::sim::RouteExecution* Mission::ownedRoute(const MechWarrior* pilot) {
    if (routeExecutions.empty()) return nullptr;
    for (auto& route : routeExecutions) {
        if (route.terminal()) continue;
        const auto binding = std::ranges::find(orderRecipients, route.key.partIncarnation,
            &OrderRecipientBinding::partIncarnation);
        if (binding == orderRecipients.end() || binding->pilot != pilot ||
            binding->pilotIncarnation != route.pilotIncarnation) continue;
        if (!routeLive(route)) {
            signalRoute(route, mc2::sim::RouteAction::Removed);
            return nullptr;
        }
        return &route;
    }
    return nullptr;
}
bool Mission::routeMapsReady(MechWarrior* pilot) const {
    const auto level = pilot->getVehicle()->getMoveLevel();
    return PathFindMap[SECTOR_PATHMAP] && PathFindMap[SIMPLE_PATHMAP] &&
        GlobalMoveMap[level] && !GlobalMoveMap[level]->badLoad && GlobalMoveMap[level]->areas;
}
bool Mission::endedRouteOrder(MechWarrior* pilot) const {
    if (pilot->getOrderState() != ORDERSTATE_GENERAL) return false;
    const auto* order = pilot->getCurTacOrder();
    if (order->stage != 2) return false;
    for (const auto& route : routeExecutions) {
        if (!route.terminal() || std::to_underlying(order->code) != static_cast<int>(route.kind)) continue;
        const auto binding = std::ranges::find(orderRecipients, route.key.partIncarnation,
            &OrderRecipientBinding::partIncarnation);
        if (binding != orderRecipients.end() && binding->pilot == pilot) return true;
    }
    return false;
}
void Mission::signalRoute(mc2::sim::RouteExecution& route, mc2::sim::RouteAction action, bool mapsReady) {
    onRouteEvent({route.key, route.revision, route.eventSequence + 1,
        orderIngress.queue().executingTick().value_or(orderIngress.queue().completedTick()),
        action, mapsReady, mapsReady, true, route.pilotIncarnation});
}
const mc2::sim::RouteExecution* Mission::routeExecution(mc2::sim::RouteKey key) const {
    const auto found = std::ranges::find(routeExecutions, key, &mc2::sim::RouteExecution::key);
    return found == routeExecutions.end() ? nullptr : &*found;
}
std::optional<mc2::sim::RouteTransition> Mission::onRouteEvent(const mc2::sim::RouteSignal& signal) {
    auto found = std::ranges::find(routeExecutions, signal.key, &mc2::sim::RouteExecution::key);
    if (found != routeExecutions.end()) {
        auto current = signal;
        if (!routeLive(*found)) current.action = mc2::sim::RouteAction::Removed;
        if (auto event = found->transition(current)) {
            found->retryPending = event->event == mc2::sim::RouteEventKind::Retrying;
            if (found->terminal() || found->state == mc2::sim::RouteState::Suspended)
                found->pendingSegment.reset();
            if (found->terminal()) {
                const auto binding = std::ranges::find(orderRecipients, found->key.partIncarnation,
                    &OrderRecipientBinding::partIncarnation);
                if (binding != orderRecipients.end() && binding->pilot) {
                    auto* pilot = binding->pilot;
                    if (PathManager) PathManager->remove(pilot);
                    pilot->setMoveGoal(MOVEGOAL_NONE, nullptr);
                    pilot->setMoveWayPath(nullptr);
                    pilot->setMoveGlobalPath(nullptr, 0);
                    for (long buffer = 0; buffer < 2; ++buffer) pilot->clearMovePath(buffer);
                    // Retired route orders must not resume through legacy path handling.
                    for (auto* order : {pilot->getCurTacOrder(), pilot->getTacOrder(ORDERSTATE_GENERAL)})
                        if (std::to_underlying(order->code) == static_cast<int>(found->kind)) order->setStage(2);
                }
            }
            mc2::fmt::print_err("[ROUTE_EXECUTION v1] execution={} revision={} sequence={} tick={} event={} reason={}\n",
                event->key.executionId, event->revision, event->sequence, event->tick,
                static_cast<int>(event->event), static_cast<int>(event->reason));
            return event;
        }
    }
    if (found == routeExecutions.end()) return {};
    const auto rejected = std::ranges::find(rejectedRouteSignals, signal.key, &mc2::sim::RouteSignal::key);
    const auto duplicate = rejected != rejectedRouteSignals.end() &&
        rejected->revision == signal.revision && rejected->sequence == signal.sequence && rejected->action == signal.action;
    if (!duplicate) {
        if (rejected == rejectedRouteSignals.end()) rejectedRouteSignals.push_back(signal);
        else *rejected = signal;
        mc2::fmt::print_err("[ROUTE_EXECUTION v1] rejected execution={} revision={} sequence={} tick={} action={}\n",
            signal.key.executionId, signal.revision, signal.sequence, signal.tick, static_cast<int>(signal.action));
    }
    return {};
}
std::string Mission::authoredRouteEvidence() const {
    std::string result = "{\"installations\":[";
    bool first = true;
    for (const auto& route : authoredRoutes) {
        if (!route.installed) continue;
        if (!first) result += ',';
        first = false;
        result += std::format("{{\"status\":\"Installed\",\"original\":{},\"selected\":{},\"pilot\":{},\"stance\":{},\"kind\":{},\"points\":[",
            route.originalPart, route.selectedPart, route.pilot, route.stance, static_cast<unsigned>(route.kind));
        for (std::size_t i = 0; i < route.path.points.size(); ++i) {
            if (i) result += ',';
            const auto& p = route.path.points[i];
            result += std::format("[{},{},{},{}]", p.x, p.y, p.z, static_cast<unsigned>(route.path.mode[i]));
        }
        result += "]}";
    }
    result += "],\"diagnostics\":[";
    for (std::size_t i = 0; i < authoredDiagnostics.size(); ++i) {
        if (i) result += ',';
        result += authoredDiagnostics[i];
    }
    return result + "]}";
}
MoverPtr Mission::resolveOrderRecipient(mc2::sim::ObjectRef ref) {
    if (!ref.slot || ref.slot > orderRecipients.size()) return nullptr;
    auto& binding = orderRecipients[ref.slot - 1];
    return binding.resolve(ref, [](std::uint32_t watchId) { return ObjectManager->getByWatchID(watchId); },
        static_cast<std::uint32_t>(parts[binding.partId].objectWID));
}
std::optional<mc2::sim::ObjectRef> Mission::orderRecipient(long partId) const {
    for (const auto& binding : orderRecipients)
        if (binding.partId == partId && !binding.retired) return binding.ref;
    return std::nullopt;
}
std::expected<mc2::sim::MissionReceipt, mc2::sim::OrderError> Mission::submitMissionOrder(
    std::uint64_t session, mc2::sim::OrderEnvelope envelope) {
    MissionOrderApplication application(MissionOrderAccess{*this});
    if (session != orderSession()) return std::unexpected(mc2::sim::OrderError::Permission);
    if (mc2::net::active() && envelope.payload.origin == mc2::sim::OrderOrigin::Player) {
        for (auto ref : envelope.recipients)
            if (!mc2::net::owns(ref, mc2::net::localSlot())) return std::unexpected(mc2::sim::OrderError::Permission);
        if (!mc2::net::submitLocal(std::move(envelope))) return std::unexpected(mc2::sim::OrderError::Permission);
        // Network admission has no local receipt until both peers seal the batch.
        return mc2::sim::MissionReceipt{session, 0};
    }
    const auto result = mc2::replay::submit(orderIngress.queue(), std::move(envelope), application);
    if (!result) return std::unexpected(result.error());
    return mc2::sim::MissionReceipt{session, result->receiptId};
}
long Mission::submitPlayerOrder(Mover* mover, const ::TacticalOrder& legacy, bool queued) {
    using namespace mc2::sim;
    auto& queue = orderIngress.queue();
    auto source = std::ranges::find(queue.sources(), 2u, &OrderSource::sourceId);
    if (source == queue.sources().end()) {
        if (!queue.registerSource({2, SourceKind::UI})) return 1;
        source = std::ranges::find(queue.sources(), 2u, &OrderSource::sourceId);
    }
    const auto binding = std::ranges::find(orderRecipients, mover, &OrderRecipientBinding::mover);
    const auto recipient = binding != orderRecipients.end() && resolveOrderRecipient(binding->ref)
        ? binding->ref : ObjectRef{0x80000000u | static_cast<std::uint32_t>(mover->getHandle()), static_cast<std::uint32_t>(mover->getWatchID(false))};
    OrderEnvelope e;
    e.sourceId = 2; e.sequence = source->nextSequence;
    e.issuer = CommanderId{static_cast<std::uint32_t>(mover->getCommanderId())};
    e.recipients = {recipient};
    e.queueMode = queued ? QueueMode::Append : QueueMode::Replace;
    auto& p = e.payload;
    p.origin = OrderOrigin::Player; p.kind = static_cast<OrderKind>(legacy.code);
    p.orderId = static_cast<std::uint32_t>(legacy.id);
    p.formationOrdinal = static_cast<std::uint32_t>(mover->selectionIndex + 1);
    p.unitOrder = legacy.unitOrder; p.subOrder = legacy.subOrder; p.groupFlags = legacy.groupFlags;
    const bool attacking = p.kind == OrderKind::AttackObject || p.kind == OrderKind::AttackPoint;
    const bool moving = (p.kind >= OrderKind::MoveToPoint && p.kind <= OrderKind::Guard) ||
        p.kind == OrderKind::Withdraw || p.kind == OrderKind::Scramble;
    if (moving || attacking || p.kind == OrderKind::Wait || legacy.targetWID) {
        auto& m = p.move.emplace();
        const auto& old = legacy.moveParams;
        if (old.wayPath.numPoints < 0 || old.wayPath.numPoints > MAX_WAYPTS) return 1;
        m.wayPath.curPoint = static_cast<std::uint32_t>(old.wayPath.curPoint);
        for (long i = 0; i < old.wayPath.numPoints; ++i) {
            m.wayPath.points.push_back({old.wayPath.points[i * 3], old.wayPath.points[i * 3 + 1], old.wayPath.points[i * 3 + 2]});
            m.wayPath.mode.push_back(static_cast<TravelMode>(old.wayPath.mode[i]));
        }
        m.faceObject = old.faceObject; m.wait = old.wait; m.mode = static_cast<MoveMode>(old.mode);
        m.escapeTile = old.escapeTile; m.jump = old.jump; m.fromArea = old.fromArea; m.keepMoving = old.keepMoving;
    }
    if (attacking) {
        const auto& old = legacy.attackParams;
        auto& a = p.attack.emplace();
        a.type = static_cast<mc2::sim::AttackType>(old.type); a.method = static_cast<mc2::sim::AttackMethod>(old.method);
        a.range = static_cast<FireRange>(old.range); a.tactic = tactic_table::legacy_to_sim<Tactic>(old.tactic);
        a.aimLocation = old.aimLocation; a.pursue = old.pursue; a.obliterate = old.obliterate;
        a.alpha = old.alpha;
        a.targetPoint = {old.targetPoint.x, old.targetPoint.y, old.targetPoint.z};
    }
    if (legacy.targetWID) {
        auto* target = ObjectManager->getByWatchID(legacy.targetWID);
        if (!target || target->getPartId() <= 0) return 1;
        p.target = ObjectRef{static_cast<std::uint32_t>(target->getPartId()), static_cast<std::uint32_t>(target->getWatchID(false))};
        // Target orders carry their approach speed in mode[0], even without
        // legacy waypoints. Pair it with the target position for the queue.
        if (p.move && p.move->wayPath.points.empty()) {
            const auto position = target->getPosition();
            p.move->wayPath.points.push_back({position.x, position.y, position.z});
            p.move->wayPath.mode.push_back(static_cast<TravelMode>(legacy.moveParams.wayPath.mode[0]));
        }
    }
    const auto admitted = submitMissionOrder(orderSession(), std::move(e));
    if (!admitted) mc2::fmt::print_err("[ORDER_INGRESS v1] player_rejected part={} reason={}\n",
        mover->getPartId(), static_cast<int>(admitted.error()));
    return admitted ? 0 : 1;
}
void Mission::beginOrderSimulationTick() {
    for (const auto& binding : orderRecipients) resolveOrderRecipient(binding.ref);
    MissionOrderApplication application(MissionOrderAccess{*this});
    mc2::replay::pump(orderIngress.queue(), application);
    const auto result = orderIngress.beginSimulationTick(true, false, MPlayer != nullptr, application);
    if (!result) mc2::fmt::print_err("[ORDER_INGRESS v1] begin_error={}\n", static_cast<int>(result.error()));
    using namespace mc2::sim;
    for (auto& route : routeExecutions) {
        if (route.terminal()) continue;
        if (!routeLive(route)) { signalRoute(route, RouteAction::Removed); continue; }
        auto* pilot = MechWarrior::warriorList[route.pilot];
        const auto team = pilot->getTeam() ? pilot->getTeam()->getId() : -1;
        if (team < 0 || team >= MAX_TEAMS || !MechWarrior::brainsEnabled[team] ||
            ((route.state == RouteState::Active || route.state == RouteState::Pending) &&
             std::to_underlying(pilot->getTacOrder(ORDERSTATE_GENERAL)->code) != static_cast<int>(route.kind))) {
            signalRoute(route, RouteAction::Removed);
            continue;
        }
        if (pilot->getOrderState() != ORDERSTATE_GENERAL || route.state == RouteState::Suspended ||
            !routeMapsReady(pilot)) continue;
        if (route.state == RouteState::Pending && route.awaitingMaps) {
            signalRoute(route, RouteAction::Ready, true);
            if (!route.terminal()) dispatchOwnedRoute(pilot, route);
        } else if (route.state == RouteState::Active && (route.retryPending || route.awaitingMaps)) {
            dispatchOwnedRoute(pilot, route);
        }
    }
}
void Mission::completeOrderSimulationTick() {
    const auto result = orderIngress.completeSimulationTick();
    if (!result) {
        mc2::fmt::print_err("[ORDER_INGRESS v1] completion_error={}\n", static_cast<int>(result.error()));
        return;
    }
    // Mission content owns rejection reporting and completed-receipt retirement.
    auto& queue = orderIngress.queue();
    bool fixtureCompletedThisTick = false;
    for (const auto& receipt : queue.receipts()) {
        if (receipt.applicationStatus == mc2::sim::ApplicationStatus::Pending || receipt.acknowledged) continue;
        const auto sources = queue.sources();
        const auto source = std::ranges::find(sources, receipt.sourceId, &mc2::sim::OrderSource::sourceId);
        if (source == sources.end()) continue;
        if (orderFixtureReceipt && receipt.receiptId <= orderFixtureReceipt->receiptId &&
            receipt.receiptId > orderFixtureReceipt->receiptId - orderFixtureSubmitted) {
            orderFixtureApplied &= receipt.applicationStatus == mc2::sim::ApplicationStatus::Applied;
            ++orderFixtureCompleted;
            fixtureCompletedThisTick = true;
        }
        auto authored = std::ranges::find(authoredRoutes, std::optional{receipt.receiptId}, &mc2::sim::AuthoredRoute::receiptId);
        if (authored != authoredRoutes.end() && receipt.applicationStatus != mc2::sim::ApplicationStatus::Installed && !authored->diagnosed) {
            diagnoseAuthoredRoute(authored->originalPart, authored->selectedPart, authored->pilot, "Rejected", "installation");
            authored->diagnosed = true;
        }
        if (authored == authoredRoutes.end() && receipt.applicationStatus != mc2::sim::ApplicationStatus::Applied)
            mc2::fmt::print_err("[ORDER_INGRESS v1] rejected source={} sequence={} reason={}\n",
                receipt.sourceId, receipt.sequence, receipt.results.empty() ? 0 : receipt.results.front().reasonCode);
        const auto acknowledged = orderIngress.acknowledge({orderIngress.session(), receipt.receiptId});
        if (!acknowledged) mc2::fmt::print_err("[ORDER_INGRESS v1] acknowledgement_error={}\n",
            static_cast<int>(acknowledged.error()));
    }
    queue.retireAcknowledged(queue.nextReceiptId() - 1);
    if (fixtureCompletedThisTick && orderFixtureCompleted == orderFixtureSubmitted)
        mc2::fmt::print_err("[ORDER_INGRESS_FIXTURE v1] status={} completed={} retained={} sequence={}\n",
            orderIngressFixtureApplied() ? "applied_retired" : "failed", orderFixtureCompleted,
            queue.receipts().size(), queue.sources().front().nextSequence);
}
bool Mission::runOrderIngressFixture() {
    using namespace mc2::sim;
    if (!active || (orderFixtureReceipt && !orderIngressFixtureApplied())) {
        mc2::fmt::print_err("[ORDER_INGRESS_FIXTURE v1] event=admission_failed reason=not_ready active={} submitted={} completed={} retained={}\n",
            active != 0, orderFixtureSubmitted, orderFixtureCompleted, orderIngress.queue().receipts().size());
        return false;
    }
    const auto sequence = orderIngress.queue().sources().front().nextSequence;
    if (sequence > maxOrderReceipts) {
        mc2::fmt::print_err("[ORDER_INGRESS_FIXTURE v1] event=admission_failed reason=sequence_exhausted sequence={}\n", sequence);
        return false;
    }
    std::uint32_t unresolved = 0, unowned = 0, disabled = 0, immobile = 0;
    for (const auto& binding : orderRecipients) {
        auto* mover = resolveOrderRecipient(binding.ref);
        if (!mover) { ++unresolved; continue; }
        if (mover->getCommanderId() < 0) { ++unowned; continue; }
        if (mover->isDisabled()) { ++disabled; continue; }
        if (!mover->canMove()) { ++immobile; continue; }
        mc2::fmt::print_err("[ORDER_INGRESS_FIXTURE v1] event=eligible part={} actor_part={} commander={} simulation_time={}\n",
            binding.partId, binding.actorPartId, mover->getCommanderId(), scenarioTime);
        OrderEnvelope envelope;
        envelope.sourceId = 1;
        envelope.issuer = CommanderId{static_cast<std::uint32_t>(mover->getCommanderId())};
        envelope.recipients = {binding.ref};
        envelope.payload.origin = OrderOrigin::Commander;
        envelope.payload.kind = OrderKind::MoveToPoint;
        envelope.payload.move.emplace();
        const auto point = mover->getPosition();
        envelope.payload.move->wayPath.points.push_back({point.x + 50.0f, point.y, point.z});
        envelope.payload.move->wayPath.mode.push_back(TravelMode::Slow);
        // More than the retained-receipt capacity proves that the production consumer recovers space.
        const auto count = std::min<std::uint64_t>(maxPendingOrders, maxOrderReceipts + 1 - sequence);
        orderFixtureSubmitted = orderFixtureCompleted = 0;
        orderFixtureApplied = true;
        for (std::uint64_t i = 0; i < count; ++i) {
            envelope.sequence = sequence + i;
            auto receipt = submitMissionOrder(orderSession(), envelope);
            if (!receipt) {
                orderFixtureApplied = false;
                mc2::fmt::print_err("[ORDER_INGRESS_FIXTURE v1] event=admission_failed reason=queue error={} submitted={} sequence={}\n",
                    static_cast<int>(receipt.error()), orderFixtureSubmitted, envelope.sequence);
                return false;
            }
            orderFixtureReceipt = *receipt;
            ++orderFixtureSubmitted;
        }
        return true;
    }
    mc2::fmt::print_err("[ORDER_INGRESS_FIXTURE v1] event=admission_failed reason=no_eligible_recipient recipients={} unresolved={} unowned={} disabled={} immobile={} simulation_time={}\n",
        orderRecipients.size(), unresolved, unowned, disabled, immobile, scenarioTime);
    return false;
}

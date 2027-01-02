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
//	mission.cpp - This file contains the mission class code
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
struct PeerAdmission final : mc2::sim::OrderAdmissionValidator {
    Mission& owner;
    mutable mc2::sim::Tick lastRefusal = 0;
    explicit PeerAdmission(Mission& mission) : owner(mission) {}
    bool permitted(const mc2::sim::OrderSource& source, const mc2::sim::OrderEnvelope& e) const override {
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
};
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
    if (mc2::net::active()) {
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
uint64_t Mission::tickBudgetBegin() {
	return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count());
}

bool Mission::tickBudgetSpent(uint64_t begin) {
	if (SmokeMode::fixedTimestepEnabled()) return false;
	return mc2::sim::catchUpSpent(static_cast<double>(tickBudgetBegin() - begin) / 1000000.0);
}

// Wall-clock seconds since the last call (0 on the first frame of a mission), or the harness clock's virtual frame. Kept out of
// mission_update.cpp, which is sim code and may not read the wall clock.
double Mission::pollRealFrameSeconds(float harnessFrameSeconds) {
	const bool firstFrame = (LastTimeGetTime == 0xffffffff);
	const DWORD now = mc2::time::ticks32();
	const double seconds = SmokeMode::fixedTimestepEnabled() ? static_cast<double>(harnessFrameSeconds)
		: (firstFrame ? 0.0 : static_cast<double>(now - LastTimeGetTime) / 1000.0);
	LastTimeGetTime = now;
	return seconds;
}

// A running tick means the sim is not paused, so the sound system resumes.
void Mission::resumeTickAudio() { soundSystem->clearIsPaused(); }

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


static float s_simSpeedRuntime = -1.0f;   // < 0 = unseeded (read env on first use)

float simSpeedGetMultiplier()
{
    if (mc2::net::active()) return 1.0f;
	if (s_simSpeedRuntime < 0.0f)
	{
		s_simSpeedRuntime = mc2::gate::get<"MC2_SIM_SPEED">();   // the row clamps to [0.25, 4]
	}
	return mc2::sim::speedEffective(s_simSpeedRuntime, mc2::net::active());
}

void simSpeedSetMultiplier(float v)
{
    if (mc2::net::active()) return;
	const float prev = simSpeedGetMultiplier();
	s_simSpeedRuntime = mc2::sim::speedSet(s_simSpeedRuntime, v, mc2::net::active());
	mc2::fmt::print_err("[SIM-SPEED v1] multiplier={:.2f} (was {:.2f})\n", static_cast<double>(s_simSpeedRuntime), static_cast<double>(prev));
	fflush(stderr);
}

void simSpeedResetToSeed()
{
	s_simSpeedRuntime = -1.0f;   // re-seed from MC2_SIM_SPEED on next read
}


//----------------------------------------------------------------------------------
// Macro Definitions
//#define NUM_FIRERANGES		3

// CP-1: frame counter used in the per-mission shadow reset probe.
// Defined in mclib/tgl.cpp; incremented by GameOS frame-end path.
extern std::atomic<uint32_t> g_mc2FrameCounter;

//----------------------------------------------------------------------------------
// Static globals
float minFrameRate = 4.0;
float minFrameLength = 1.0/4.0;

long MissionStartTime =	0;			//No Idea

Mission *mission = nullptr;
std::unique_ptr<Weather> missionWeather;
std::unique_ptr<GameCamera> missionCamera;
unsigned long scenarioResult = mis_PLAYING;
long scenarioEndTurn = -1;
long MechSalvageChance = 100;

long globalPlayerSkills[4];		//Per spec.  Integer value = percentage * 100
long globalPlayerWeapons[4];
long globalEnemySkills[4];
long globalEnemyWeapons[4];

float globalMissionValues[MAX_GLOBAL_MISSION_VALUES];

// These native ABL slots live across solo missions. Keep that state separate
// from every network mission, including a match that stops during loading.
namespace {
struct SoloScriptValues {
    float values[MAX_GLOBAL_MISSION_VALUES];
    Timer timers[SCENARIO_TIMER_8 - SCENARIO_TIMER_1 + 1];
    int campaignVars[16];
};
std::optional<SoloScriptValues> soloScriptValues;
}

void restoreSoloScriptValues() {
    if (!soloScriptValues) return;
    std::ranges::copy(soloScriptValues->values, globalMissionValues);
    restoreCampaignGlobalVars(soloScriptValues->campaignVars);
    if (timerManager)
        for (int id = SCENARIO_TIMER_1; id <= SCENARIO_TIMER_8; ++id)
            *timerManager->getTimer(id) = soloScriptValues->timers[id - SCENARIO_TIMER_1];
    soloScriptValues.reset();
}

void beginMatchScriptValues() {
    if (!timerManager) mc2::net::stop("MP scenario timer manager unavailable");
    if (!soloScriptValues) {
        auto& saved = soloScriptValues.emplace();
        std::ranges::copy(globalMissionValues, saved.values);
        saveCampaignGlobalVars(saved.campaignVars);
        for (int id = SCENARIO_TIMER_1; id <= SCENARIO_TIMER_8; ++id)
            saved.timers[id - SCENARIO_TIMER_1] = *timerManager->getTimer(id);
    }
    std::ranges::fill(globalMissionValues, 0.0f);
    for (int id = SCENARIO_TIMER_1; id <= SCENARIO_TIMER_8; ++id)
        timerManager->getTimer(id)->init();
}


unsigned int MultiPlayTeamId = 0xffffffff;
unsigned int MultiPlayCommanderId = 0xffffffff;

bool useSensors = true;
bool useCollisions = true;
long missionLineChanged = 0;
bool GeneralAlarm = false;
#ifndef FINAL
float CheatHitDamage = 0.0f;
#endif

bool neverEndingStory = false;

auto GetBlockedDoorCells(int, int, char*) -> void;
void PlaceStationaryMovers (MoveMap* map);
void PlaceMovers (void);
//---------------------------------------------------------------------------
void initABL (void);
void closeABL (void);
bool showFrameRate = false;

bool Mission::terminationCounterStarted = false;
double Mission::missionTerminationTime = -1.0;
unsigned long Mission::terminationResult = mis_PLAYING;
// GAMEPLAY-DRIVER-2: see mission.h. mis_PLAYING == unarmed.
unsigned long Mission::forcedTerminationResult = mis_PLAYING;

long GameVisibleVertices		= 500;
float BaseHeadShotElevation		= 1.0f;

bool DisplayCameraAngle = false;

bool loadInMissionSave = false;
bool saveInMissionSave = false;

// Set by the quicksave/quickload boot fixture when both are armed: the game then saves again right after the load, to testgame_resave.ims, so a tool can
// compare that file with the first save (tools/saveload_roundtrip.py resave).
bool g_resaveAfterQuickload = false;

// ---- MC2_MISSION_SPLIT: wall-ms split of the Mission::update sub-calls -----
// Locate which logic sub-call owns the 1K-map ~50ms (HITCH logic phase). Default
// OFF, zero behavior change. Emits per-call ns totals + averages at exit (stdout).
//--------------------------------------------------
// Game System Constants -- Definitions here.
float maxVisualRange = 0.0;
unsigned long MaxTreeLOSCellBlock = 0;
float MaxVisualRadius = 0.0;
float fireVisualRange = 0.0;
float baseSensorRange = 0.0;
unsigned char revealTacMap = 0;		//Is Tacmap always revealed?
unsigned char footPrints = 0;		//Do we use/draw footprints?
bool CantTouchThis = false;

long tonnageDivisor = 1.0;			//Amount we divide tons under drop weight by to calc resource bonus
long resourcesPerTonDivided = 0;	//Tons per above divided number

float MineDamage = 0.0;			//Damage mine does per tile
float MineSplashDamage = 0.0;	//Damage mine explosion does to all in tile.
float MineSplashRange = 0.0;	//Range of Splash Damage
long MineExplosion = -1;		//Object ID of mine explosion
long MineLayThrottle = 0;		//Throttle setting of mine Layer
long MineSweepThrottle = 0;		//Throttle setting of mine sweeper
float StrikeWaitTime = 0.0f;	//Time between aerospace Spotter strike calls
float StrikeTimeToImpact = 0.0f;//Time it takes air strike to come in.
float MineWaitTime = 0.0;		//Time Mine Layer must sit in Tile before mine is laid.

long totalSmokeSpheres = 0;			//Maximum number of smoke spheres in world.
long totalSmokeShapeSize = 0;		//Amount we allocate to smoke heap for spheres/textures.

long maxFiresBurning = 0;			//Maximum number of fires allowed in world.
float maxFireBurnTime = 0.0;		//Maximum time a fire can be burning before it dies out.

bool force64MB = TRUE;				//Do we have between 64 and 32 Mb of memory?
bool force32Mb = FALSE;				//Do we have 32Mb of memory only?

float InfluenceRadius = -1.0;		//Capture Radius
float InfluenceTime = 0.0;			//Time inside to Capture

//----------------------------------------------------------------------------------

long Mission::getStatus (void) {

	if (terminationCounterStarted)
		return(terminationResult);
	return(mis_PLAYING);
}

//----------------------------------------------------------------------------------
// GAMEPLAY-DRIVER-2: see the contract comment in mission.h.
void Mission::forceTerminate (unsigned long result) {

	terminationResult = result;
	forcedTerminationResult = result;   // survive the mission brain's per-frame write
	terminationCounterStarted = true;
	// The authored callers use actualTime + 5.0 to let the objective-results
	// GUI play out. Fire immediately instead -- the update() guard still waits
	// on ControlGui::resultsDone(), so the results screen is not skipped, only
	// the 5-second grace is.
	missionTerminationTime = actualTime;
}

//----------------------------------------------------------------------------------

long Mission::render (void)
{
    static std::chrono::steady_clock::time_point holdSince{};   // the start of the present wait; the short hold shows after 1 s
    if (mc2::net::waitingForPeer() && ImGui::GetCurrentContext()) {
        const auto now = std::chrono::steady_clock::now();
        if (holdSince == std::chrono::steady_clock::time_point{}) holdSince = now;
        const std::string text = mc2::net::waitingText();
        const bool lost = text.find('\n') != std::string::npos;
        if (lost || now - holdSince >= std::chrono::seconds(1)) {
            // An MC2 box: dark fill, amber frame and amber text in the face of the pages (18 px at 1080 lines, 14 px at 800).
            const auto* viewport = ImGui::GetMainViewport();
            const float px = std::max(14.f, std::round(18.f * viewport->WorkSize.y / 1080.f));
            ImFont* font = static_cast<ImFont*>(GuiRuntime::FindUiFont("agency", static_cast<int>(px)));
            if (!font) font = ImGui::GetFont();
            const float pad = std::round(px * 0.8f), line = px * 1.3f;
            std::vector<std::string> lines;
            for (size_t at = 0, to; at <= text.size(); at = to + 1) {
                to = text.find('\n', at);
                if (to == std::string::npos) to = text.size();
                lines.push_back(text.substr(at, to - at));
            }
            float width = 0;
            for (const auto& l : lines) width = std::max(width, font->CalcTextSizeA(px, FLT_MAX, 0.f, l.c_str()).x);
            const ImVec2 size(width + 2 * pad, lines.size() * line + 2 * pad - (line - px));
            const ImVec2 a(viewport->WorkPos.x + std::round((viewport->WorkSize.x - size.x) / 2), viewport->WorkPos.y + std::round(viewport->WorkSize.y * 0.08f));
            const ImVec2 b(a.x + size.x, a.y + size.y);
            auto* dl = ImGui::GetForegroundDrawList();
            const ImU32 amber = IM_COL32(255, 138, 0, 255);
            dl->AddRectFilled(a, b, IM_COL32(8, 6, 2, 235));
            dl->AddRect(a, b, amber, 0.f, 0, 2.f);
            dl->AddRect(ImVec2(a.x + 5, a.y + 5), ImVec2(b.x - 5, b.y - 5), IM_COL32(255, 138, 0, 115), 0.f, 0, 1.f);
            for (size_t i = 0; i < lines.size(); ++i) {
                const float w = font->CalcTextSizeA(px, FLT_MAX, 0.f, lines[i].c_str()).x;
                dl->AddText(font, px, ImVec2(std::round(a.x + (size.x - w) / 2), a.y + pad + i * line), amber, lines[i].c_str());
            }
        }
    } else {
        holdSince = {};
    }
	mc2::sim::PresentationScope presentationScope;
	ZoneScopedN("Camera.UpdateRenderers Mission.render");
	if (mc2::render_view::clock().missionActive)   // the extracted flag: the overlapped tick can end the mission mid-draw
	{
		if (KillAmbientLight) eye->setKillAmbient(true);   // a modulator of the camera's light (a time-of-day curve cannot override it)
		if (missionInterface && !editorMode) missionInterface->publishHudMask();
		{ ZoneScopedN("Camera.UpdateRenderers eye.render"); mc2_hitch2::Scope hitchEye("mission.eyeRender"); eye->render(); }

		//-----------------------------------------------------
		// FOG time.  Set Render state to FOG on!
		DWORD fogColor = eye->currentLighting().fogColor;
		if (useFog)
		{
			gos_SetRenderState( gos_State_Fog, fogColor);
		}
		else
		{
			gos_SetRenderState( gos_State_Fog, 0);
		}

		gos_SetRenderState( gos_State_Fog, 0);

		{ ZoneScopedN("Camera.UpdateRenderers FloatHelp.renderAll"); FloatHelp::renderAll(); }

		currentFloatHelp = 0;

		if (missionInterface && !editorMode)
		{
			ZoneScopedN("Camera.UpdateRenderers missionInterface.render");
			mc2_hitch2::Scope hitchGui("mission.interface");
			missionInterface->render();
		}

		if (KillAmbientLight) eye->setKillAmbient(false);
	}

	return mc2::render_view::clock().missionResult;
}

//----------------------------------------------------------------------------------
float applyDifficultySkill (float chance, bool isPlayer)
{
	const auto difficulty = mc2::options::simulationDifficulty();
	if (isPlayer)
	{
		switch (difficulty)
		{
			case 0:			//Easy
			case 1:			//Medium
			case 2:			//Hard
			case 3:			//Really Hard
				chance *= (static_cast<float>(globalPlayerSkills[difficulty]) / 100.0);
				return(chance);
				break;

			default:
				return (chance);
				break;
		}
	}
	else
	{
		switch (difficulty)
		{
			case 0:			//Easy
			case 1:			//Medium
			case 2:			//Hard
			case 3:			//Really Hard
				chance *= (static_cast<float>(globalEnemySkills[difficulty]) / 100.0);
				return(chance);
				break;

			default:
				return(chance);
				break;
		}
	}
}

//----------------------------------------------------------------------------------
float applyDifficultyWeapon (float dmg, bool isPlayer)
{
	const auto difficulty = mc2::options::simulationDifficulty();
	if (isPlayer)
	{
		switch (difficulty)
		{
			case 0:			//Easy
			case 1:			//Medium -- NO CHANGE!
			case 2:			//Hard
			case 3:			//Very Hard
				dmg *= (static_cast<float>(globalPlayerWeapons[difficulty]) / 100.0);
				break;
				
			default:
				break;
		}
	}
	else
	{
		switch (difficulty)
		{
			case 0:			//Easy
			case 1:			//Medium -- NO CHANGE!
			case 2:			//Hard
			case 3:			//Very Hard
				dmg *= (static_cast<float>(globalEnemyWeapons[difficulty]) / 100.0);
				break;
				
			default:
				break;
		}
	}

	// Advanced rule: damage as a percent of stock; at 100 this is skipped and the value is untouched.
	if (const long scale = mc2::rules::current().damageScale; scale != 100)
		dmg *= static_cast<float>(scale) / 100.0f;

	//------------------------------------------------------------------
	// Must keep damage an integral part of .25 or bad things happen
	// In theory only needed for Multiplayer but better safe then...
	if ((static_cast<float>((static_cast<long>((dmg / 0.25)))) * 0.25) != dmg)
	{
		dmg = (static_cast<float>((static_cast<long>((dmg / 0.25)))) * 0.25);
	}

	dmg = std::clamp(dmg, 0.0f, 255.0f);
		
	return dmg;
}

//----------------------------------------------------------------------------------
void InitDifficultySettings (FitIniFile *gameSystemFile)
{
	long result = gameSystemFile->seekBlock("DifficultySettings");
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "InitDifficultySettings: gamesys.fit missing [DifficultySettings] block");

	result = gameSystemFile->readIdLongArray("PlayerSkills", globalPlayerSkills,4);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "InitDifficultySettings: [DifficultySettings] missing PlayerSkills");

	result = gameSystemFile->readIdLongArray("EnemySkills",globalEnemySkills,4);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "InitDifficultySettings: [DifficultySettings] missing EnemySkills");

	result = gameSystemFile->readIdLongArray("PlayerWeapons",globalPlayerWeapons,4);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "InitDifficultySettings: [DifficultySettings] missing PlayerWeapons");

	result = gameSystemFile->readIdLongArray("EnemyWeapons",globalEnemyWeapons,4);
	// MC2_VERIFY reclassified from gosASSERT (slice MISSION-DATA-DEREF-HARDEN-1)
	MC2_VERIFY(result == NO_ERR, "InitDifficultySettings: [DifficultySettings] missing EnemyWeapons");
}	

//----------------------------------------------------------------------------------
// Sets mission active.  Assumes that whatever we needed to do to the mission data
// set for logistis has been done and player is ready to play!
void DEBUGWINS_setGameObject (long debugObj, GameObjectPtr obj);
extern long GameObjectWindowList[3];
extern long NumGameObjectsToDisplay;

void Mission::start (void)
{
	const graphics::MainPhaseRestore callerPhase;
	graphics::main_phase("mission_start");
	missionTest = {};
	gateNoticeHistory() = {};
	if (mc2::net::active()) {
        std::vector<mc2::sim::ObjectRef> roster;
        std::vector<std::uint32_t> watchIds, slots;
        for (auto* mover : playerUnits()) {
            if (!mover->isOnGUI()) continue;   // hidden link-up units are handed out when they join: runtime additions belong to slot 0 on both PCs
            const auto binding = std::ranges::find(orderRecipients, mover, &OrderRecipientBinding::mover);
            if (binding != orderRecipients.end() && resolveOrderRecipient(binding->ref)) {
                roster.push_back(binding->ref);
                watchIds.push_back(mover->getWatchID(false));
                slots.push_back(mc2::owner::slotOf(mc2::owner::matchSeats(), static_cast<int>(mover->getCommanderId())));
            }
        }
        const auto rosterRefs = roster;
        // With seats the commander of each unit says who owns it, whatever the roster order or top-up.
        mc2::net::setRoster(std::move(roster), std::move(watchIds), mc2::net::coopSeats() ? std::move(slots) : std::vector<std::uint32_t>{});
        // initMechs selected every home unit before the roster existed (and before a top-up copy): each PC selects only its own.
        for (const auto& ref : rosterRefs)
            if (auto* mover = resolveOrderRecipient(ref)) mover->setSelected(mc2::net::owns(ref, mc2::net::localSlot()) && mover->isOnGUI());
        // The result box counts the units the match started with (mc2::net::startsInMatch), by the commander that owns each.
        std::vector<mc2::net::StartUnit> startUnits;
        for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
            auto* mover = ObjectManager->getMover(i);
            if (!mover) continue;
            const auto cls = mover->getObjectClass();
            if (cls != BATTLEMECH && !(cls == GROUNDVEHICLE && mover->pathLocks)) continue;
            const bool home = mover->getTeamId() == 0 && mc2::owner::isPlayer(static_cast<int>(mover->getCommanderId()));
            const auto watch = static_cast<std::uint32_t>(mover->getWatchID(false));
            if (!mover->getExists() || !mc2::net::startsInMatch(mover->startDisabled, home, mover->isOnGUI())) continue;
            const int side = mc2::net::startSide(home, home ? static_cast<int>(mc2::net::unitSlot(watch)) : 0,
                                                 Team::home && Team::home->isEnemy(mover->getTeam()));
            if (side >= 0) startUnits.push_back({watch, side});
        }
        mc2::net::setStartUnits(std::move(startUnits));
        mc2::net::setUnitLookup([this, rosterRefs] {
            std::vector<mc2::net::UnitInfo> units;
            for (const auto& ref : rosterRefs) {
                mc2::net::UnitInfo info;
                if (auto* mover = resolveOrderRecipient(ref)) {
                    const auto position = mover->getPosition();
                    info = {static_cast<std::uint32_t>(mover->getPartId()), mover->getObjectClass() == BATTLEMECH,
                        mover->getExists() && !mover->isDestroyed() && mover->getAwake() && mover->isOnGUI() && !mover->isDisabled() && mover->canMove(),
                        mover->isSelected(), position.x, position.y};
                }
                units.push_back(info);
            }
            return units;
        });
        std::vector<MoverPtr> lances[2];
        if (mc2::net::rosterTarget() > 0 && Commander::home && !mc2::net::coopSeats())   // with seats the groups are built at load, by commander
            for (const auto& ref : rosterRefs) {
                const auto binding = std::ranges::find_if(orderRecipients, [&](const auto& b) { return b.ref == ref; });
                if (binding != orderRecipients.end() && binding->mover) lances[mc2::net::owns(ref, 1) ? 1 : 0].push_back(binding->mover);
            }
        mc2::net::setGroupLookup([this](std::uint32_t group) {
            std::vector<mc2::sim::ObjectRef> refs;
            auto* commanderGroup = Commander::home ? Commander::home->getGroup(static_cast<long>(group)) : nullptr;
            for (long i = 0; commanderGroup && i < commanderGroup->getNumMovers(); ++i) {
                const auto binding = std::ranges::find(orderRecipients, commanderGroup->getMover(i), &OrderRecipientBinding::mover);
                if (binding != orderRecipients.end()) refs.push_back(binding->ref);
            }
            return refs;
        });
        // Co-op lances (GAMEPLAY-05.3 s3): slot N's roster movers are commander group N on BOTH peers (identical sim state); this
        // peer's force-group bar shows only its own lance, the other lance stays on the map but is not selectable (Mover::setSelected).
        for (std::uint32_t slot = 0; slot < 2; ++slot) {
            if (lances[slot].empty()) continue;
            Commander::home->setGroup(static_cast<long>(slot), static_cast<long>(lances[slot].size()), lances[slot].data(), 0);
            if (slot != mc2::net::localSlot())
                for (auto* mover : lances[slot]) { mover->setSelected(false); missionInterface->removeMover(mover); }
            else if (mc2_diag::tagRequested("MP_ROSTER"))
                mc2::fmt::print_err("[MP_ROSTER v1] lance slot={} group={} movers={}\n", slot, slot, lances[slot].size());
        }
        mc2::net::bindQueue(orderIngress.queue(), std::make_unique<PeerAdmission>(*this),
            [this](mc2::sim::OrderEnvelope envelope) { return submitMissionOrder(orderSession(), std::move(envelope)).has_value(); },
            [](std::uint32_t part) -> std::optional<mc2::sim::ObjectRef> {
                auto* target = ObjectManager->findByPartId(part);
                if (!target || !target->getExists() || target->isDestroyed()) return {};
                return mc2::sim::ObjectRef{part, static_cast<std::uint32_t>(target->getWatchID(false))};
            });
    }
	active = true;
	mission_phase_mark("mission_ready");
	mission_phase_report(); // LOAD-PHASE-FACTS-1: emit consolidated [LOAD_PHASES v1] line

	// APPEAR-AUDIT-BEGIN (META-FIX design B PART 4 — MC2_APPEAR_AUDIT,
	// default OFF, OBSERVATIONAL-FIRST: the appear_audit smoke bucket stays
	// disarmed until a 24-map failed=0 baseline passes, because whether any
	// object class legitimately reports NULL appearance at mission_ready is
	// unverified. One O(N) pass at mission_ready: every existing registered
	// object either has a non-NULL appearance whose base shape loaded, or
	// emits one classified [APPEAR_AUDIT v1] event=missing line.
	// POSITION-FREE by the same off-map-staging carve-out as design A
	// (INVIS-VEHICLES-FIX-1): staged movers have valid appearances and sit
	// off-map by authored design — this scan keys on NO positional or
	// visibility term (no getPosition, no canBeSeen, no in-view test);
	// check-tgl-load-callers.sh pins this region position-free.)
	{
		static const bool s_appearAudit = mc2::gate::get<"MC2_APPEAR_AUDIT">();
		if (s_appearAudit && ObjectManager)
		{
			long scanned = 0, missing = 0;
			const long maxObjs = ObjectManager->getMaxObjects();
			for (long h = 1; h <= maxObjs; h++)
			{
				GameObjectPtr obj = ObjectManager->get(h);
				if (!obj || !obj->getExists())
					continue;
				scanned++;
				AppearancePtr appear = obj->getAppearance();
				const char* why = nullptr;
				if (!appear)
					why = "appearance_null";
				else
				{
					AppearanceTypePtr at = appear->getAppearanceType();
					if (at && at->baseShapeLoadFailed)
						why = "base_shape_failed";
				}
				if (why)
				{
					missing++;
					if (missing <= 32)   // bounded output; summary carries totals
						mc2AuditLinef("[APPEAR_AUDIT v1] event=missing reason={} "
							"handle={:d} class={:d} part={:d}",
							mc2::fmt::safe(why), mc2::fmt::as_i32(h), mc2::fmt::as_i32(static_cast<int>(obj->getObjectClass())),
							mc2::fmt::as_i32(obj->getPartId()));
				}
			}
			mc2AuditLinef("[APPEAR_AUDIT v1] summary scanned={:d} missing={:d}",
				mc2::fmt::as_i32(scanned), mc2::fmt::as_i32(missing));
		}
	}
	// APPEAR-AUDIT-END
	// MISSION-START-HOVER-TARGET-LIFETIME-1: mission world is now fully live (objects loaded,
	// active set). Re-enable hover picking that was suppressed since invalidateHoverTarget().
	if (missionInterface)
		MissionInterfaceManager::armHoverTarget();
	gos_SetHudScaleActive(true);  // enable HUD shrink only during mission
	gos_SetHudCanvasActive(true); // UI-ASPECT-ANCHOR-1: HUD chrome on the 16:9 canvas
	// LOAD-BANNER-RESIDUE-1 (queue #4 floating banner): the ProgressTimer
	// async blit keeps compositing the load-progress art over live mission
	// frames while loadProgress lingers in 1..99 after mission_ready — the
	// ~1s world-floating blue panel at mission start. Load is DONE here;
	// zero the progress so the blit's (0,100) window closes immediately.
	// MP 'waiting for players' uses loadProgress==1000 and is untouched.
	if (!MPlayer)
	{
		extern float loadProgress;
		if (loadProgress > 0.0f && loadProgress < 100.0f)
			loadProgress = 0.0f;
	}
	for (long i = 0; i < NumGameObjectsToDisplay; i++)
	{
		const long part = GameObjectWindowList[i];
		if (parts && part > 0 && static_cast<unsigned long>(part) <= numParts)
			DEBUGWINS_setGameObject(-1, ObjectManager->getByWatchID(parts[part].objectWID));
	}
}

//----------------------------------------------------------------------------------
void Mission::initTGLForMission()
{
	ZoneScopedN("Mission::initTGLForMission");
	loadProgress += 5.0f;

	// Logistics resets the render settings needed by the mission.
	useFog = true;
	useShadows = prefs.useShadows;
}


//----------------------------------------------------------------------------------
// TEAM-COMMANDER-OWNERSHIP-1: the ONE owner / ONE destroy path for the
// Team::teams[]/Commander::commanders[] static arrays. Previously the identical
// free loop was duplicated inline in Mission::init (re-init guard) AND
// Mission::destroy -- two copies that could drift, double-free, or (the live
// hazard) leave Team::home/Commander::home dangling into a freed slot across a
// mission cycle. Both sites now call this single helper.
//
// Contract: idempotent + null-safe. Every live slot up to the recorded count is
// deleted and nulled, the counts are zeroed, and the home aliases are nulled.
// A second back-to-back call is a guaranteed no-op (counts are 0), which is the
// property the MC2_MISSION_CYCLE_TEST probe in destroy() exercises to prove the
// double-free can no longer happen.
void Mission::resetTeamsAndCommanders()
{
	long numt = Team::numTeams;
	for (long i = 0; i < numt; i++)
		if (Team::teams[i]) {
			delete Team::teams[i];
			Team::teams[i] = nullptr;
		}
	Team::numTeams = 0;
	// Null the raw alias into teams[] -- it pointed at a slot just freed above
	// (or was already NULL). Leaving it dangling is the cross-cycle hazard the
	// game-layer review flagged; readers (mission.cpp:659/930/... , update HUD /
	// objectives) guard some but not all dereferences.
	Team::home = nullptr;

	long numC = Commander::numCommanders;
	for (long i = 0; i < numC; i++)
		if (Commander::commanders[i]) {
			delete Commander::commanders[i];
			Commander::commanders[i] = nullptr;
		}
	Commander::numCommanders = 0;
	Commander::home = nullptr;

	// Post-condition: exactly one teardown authority left the statics empty.
	// Silent when TRUE; only the cold path (a leftover live slot / stale count
	// -> a would-be leak or double-free source) logs/stops per MC2_VERIFY_MODE.
	MC2_VERIFY(Team::numTeams == 0 && Commander::numCommanders == 0,
		"resetTeamsAndCommanders: counts not zeroed (teams=%ld commanders=%ld)",
		Team::numTeams, Commander::numCommanders);
}


//----------------------------------------------------------------------------------
void Mission::destroy (bool initLogistics)
{
	// The name is cleared below; an empty menu mission is destroyed too and has nothing to report.
	char endedMission[sizeof(missionFileName)];
	std::memcpy(endedMission, missionFileName, sizeof(endedMission));
	endedMission[sizeof(endedMission) - 1] = 0;
	saveInMissionSave = false;
	// A load that ends before Mission::start (refused, or a quickload that cannot be restored) must not leave the load-progress art on the menu.
	loadProgress = mc2::progressAfterAbortedLoad(loadProgress);
	missionTest = {};
	gateNoticeHistory() = {};
	ZoneScopedN("Mission.Destroy");
#ifdef MC2_IMGUI
	EditorInspector::clear();   // the picked object and the window do not outlive the mission
#endif
    script_reveal::beginMission();
    mc2::render_view::resetClock();
    mission_phase_mark("mission_destroy");   // the warm-up state and the spare host-memory reservation end with the mission
    restoreSoloScriptValues();
    mc2::replay::end();
    mc2::net::endMission();
    colour_grade::endMission();   // a Warm afternoon gain does not stay on the menus
    extern void gosRendererReleaseHudTextures(uint32_t);
    gosRendererReleaseHudTextures(0);
    TacMap::rotate45 = false;   // set again from the next mission's data
    orderRecipients.clear();
    authoredRoutes.clear();
    routeExecutions.clear();
    rejectedRouteSignals.clear();
    nextPartIncarnation = nextPilotIncarnation = nextRouteExecution = nextOrderRevision = 1;
    orderFixtureReceipt.reset();
    orderFixtureApplied = false;
    orderFixtureSubmitted = orderFixtureCompleted = 0;
    orderIngress.close();
	mc2verify::MissionSummary(missionFileName);

	gos_SetHudScaleActive(false);
	gos_SetHudCanvasActive(false);

	gpu_cull::readback_shutdown();
	frameJobsShutdown();
	// Flush fixture evidence before objects disappear, including tick-budget exits.
	updateOrderLiveness(true);
	gpu_cull::compute_shutdown();
	gpu_cull::substrate_shutdown();

	GameAdapters::StaticProp::endMissionEarly();
	GpuMechBatcher::instance().onMapUnload();
	GameAdapters::StaticProp::endMissionLate();
	GameAdapters::Mech::endMission();
	GameAdapters::GroundScatter::unload();

	if (missionInterface)
	{
		MissionInterfaceManager::invalidateHoverTarget();
		missionInterface->destroy();

		delete missionInterface;
		missionInterface = nullptr;
	}

	delete missionBrain;
	missionBrain = nullptr;

	delete missionBrainParams;
	missionBrainParams = nullptr;


	g_tacticalOverview.reset();

	if (eye)
	{
		eye->destroy();

		missionCamera.reset();
		eye = nullptr;
	}

	if (PathManager) {
		PathManager->destroy();
		delete PathManager;
		PathManager = nullptr;
	}
	MOVE_cleanup();

	MechWarrior::shutdown();

	missionWeather.reset();
	weather = nullptr;

	if (land)
	{
		land->destroy();

		delete land;
		land = nullptr;
	}

	if (ObjectManager)
	{
		ObjectManager->destroy();
		delete ObjectManager;
		ObjectManager = nullptr;
	}


	if (MasterComponent::masterList)
	{
		MasterComponent::freeMasterList();
	}

	if (weaponEffects)
		weaponEffects->destroy();

	Footprints::destroy();

	ownedWeaponEffects.reset();
	weaponEffects = nullptr;


	// Teardown order is documented at the declaration (contact.h): after the objects, before the teams.
	SensorManager.reset();

	Mission::resetTeamsAndCommanders();

	if (Mover::triggerAreaMgr) {
		delete Mover::triggerAreaMgr;
		Mover::triggerAreaMgr = nullptr;
	}

	if (MoverGroup::goalMap)
	{
		std::free(MoverGroup::goalMap);
		MoverGroup::goalMap = nullptr;
	}

	closeABL();
	std::free(parts);
	parts = nullptr;
	numParts = 0;



	// The registry destructor releases the types, then the Sensor shapes.
	appearanceTypes.reset();
	appearanceTypeList = nullptr;

	if (initLogistics)
		initTGLForLogistics();

	active = FALSE;
	scenarioResult = mis_PLAYING;
	GeneralAlarm = false;

	EllipseElement::removeTextureHandle();

	Mover::holdFireIconHandle = 0;

	if (mc2::VkSceneRenderer::active()) {
		mc2::textures::flushSources(false);
        mc2::VkSceneRenderer::reset();
        mc2::effects::reload();
		mc2::renderSubmissions().freeVertices();
	}

	if (soundSystem) soundSystem->purgeSoundSystem();

	missionFileName[0] = 0;

	if (CObjective::s_markerFont)
	{
		CObjective::s_markerFont.reset();
		CObjective::s_markerFont = nullptr;
	}

	// Last, so the check sees everything the list above did not clear.
	if (endedMission[0]) {
		mc2::mission_scope::Left left[mc2::mission_scope::kMaxRows];
		const std::size_t k = mc2::mission_scope::end(left);
		std::string rows;
		for (std::size_t i = 0; i < k && i < mc2::mission_scope::kMaxRows; ++i) {
			if (i) rows += ',';
			rows += left[i].name;
			rows += ':';
			rows += std::to_string(left[i].count);
		}
		if (rows.empty()) rows = "-";
		mc2::fmt::print_err("[MISSION_LEFT v1] mission={} gen={} left={} rows={}\n", mc2::fmt::safe(endedMission),
			static_cast<unsigned>(mc2::mission_scope::generation()), static_cast<unsigned>(k), mc2::fmt::safe(rows.c_str()));
	}
}

//----------------------------------------------------------------------------------

void Mission::handleMultiplayMessage (long code, long param1) {

	if (missionBrainCallback) {
		CurMultiplayCode = code;
		CurMultiplayParam = param1;
		missionBrain->execute(nullptr, missionBrainCallback);
		CurMultiplayCode = 0;
		CurMultiplayParam = 0;
	}
}

//----------------------------------------------------------------------------------

void Mission::startObjectiveTimers (void) {

	for (long i=0;i<static_cast<long>(numObjectives);i++)
	{
		if (objectives[i].timeLeft > 0.0)
		{
			setObjectiveTimer(i,objectives[i].timeLeft);
		}
	}
}

//----------------------------------------------------------------------------------
long Mission::setObjectiveTimer (long objectiveNum, float timeLeft)
{
	gosASSERT((objectiveNum >= 0) && objectiveNum < static_cast<long>(numObjectives));
		
	long timerNumber = OBJECTIVE_1_TIMER + objectiveNum;
	
	//------------
	// Add Timer.
	TimerPtr timer = timerManager->getTimer(timerNumber);
	gosASSERT(timer != nullptr);
	timer->setTimer(timeLeft);

	return(NO_ERR);
}	

//----------------------------------------------------------------------------------
float Mission::checkObjectiveTimer (long objectiveNum)
{
	gosASSERT((objectiveNum >= 0) && objectiveNum < static_cast<long>(numObjectives));

	long timerNumber = OBJECTIVE_1_TIMER + objectiveNum;
	unsigned long timeLeft = 0;

	TimerPtr timer = timerManager->getTimer(timerNumber);
	gosASSERT(timer != nullptr);

	timeLeft = timer->getCurrentTime();
	
	return(timeLeft);
}	

//----------------------------------------------------------------------------------
long Mission::setObjectiveStatus (long objectiveNum, ObjectiveStatus status)
{
	// A script-held objective (MC1 port) takes its result from the script; every other objective keeps the legacy path below.
	if (Team::home && objective_script_bridge::applyScriptStatus(Team::home->objectives, objectiveNum, status))
		return(NO_ERR);

	gosASSERT((objectiveNum >= 0) && objectiveNum < static_cast<long>(numObjectives));
	
	if (objectives)
		objectives[objectiveNum].status = status;
	
	return(NO_ERR);
}	

//----------------------------------------------------------------------------------
bool Mission::checkObjectiveSuccess (void)
{
	//NOW uses NEW(tm) objectives.
	long count = 0;
	bool result = false;
	if (Team::home->objectives.Count())
	{
		for ( CObjective* pObjective : Team::home->objectives )
		{
			//Must iterate through ALL objectives and check.
			result |= pObjective->StatusChangedSuccess();
			count++;
		}
	}
	
	return result;
}

//----------------------------------------------------------------------------------
bool Mission::checkObjectiveFailed (void)
{
	//NOW uses NEW(tm) objectives.
	long count = 0;
	bool result = false;
	if (Team::home->objectives.Count())
	{
		for ( CObjective* pObjective : Team::home->objectives )
		{
			//Must iterate through ALL objectives and check.
			result |= pObjective->StatusChangedFailed();
			count++;
		}
	}
	
	return result;
}

//----------------------------------------------------------------------------------
ObjectiveStatus Mission::checkObjectiveStatus (long objectiveNum)
{
	//NOW uses NEW(tm) objectives.
	long count = 0;
	if (Team::home->objectives.Count())
	{
		for ( CObjective* pObjective : Team::home->objectives )
		{
			if (count == objectiveNum)
			{
				return pObjective->Status(Team::home->objectives);
			}
			count++;
		}
	}
	
	return OS_UNDETERMINED;
}	

//----------------------------------------------------------------------------------
static CObjective* homeObjective(long index)
{
	if (Team::home && index >= 0)
		for (auto* goal : Team::home->objectives)
			if (index-- == 0) return goal;
	return nullptr;
}

long Mission::setObjectiveType (long objectiveNum, ObjectiveType type)
{
	if (auto* goal = homeObjective(objectiveNum); goal && type <= SecondaryGoal) {
		Team::home->numPrimaryObjectives += (type == PrimaryGoal) - (goal->Priority() == 1);
		goal->Priority(static_cast<int>(type) + 1);
		int primary = 0, secondary = 0;
		for (auto* item : Team::home->objectives) {
			const int ordinal = item->Priority() == 1 ? ++primary : ++secondary;
			if (item->DisplayMarker() == NUMERIC)
				item->showScriptMarker(item->MarkerX(), item->MarkerY(), ordinal);
		}
	}
	return(NO_ERR);
}	

//----------------------------------------------------------------------------------
ObjectiveType Mission::checkObjectiveType (long objectiveNum)
{
	auto* goal = homeObjective(objectiveNum);
	return goal && goal->Priority() != 1 ? SecondaryGoal : PrimaryGoal;
}	

//----------------------------------------------------------------------------------
void Mission::setObjectivePos (long objectiveNum, float realX, float realY, float /*realZ*/)
{
	if (objective_script_bridge::missionIsScriptHeld() && PlayerFrontEnd::activeModId() == "mc1_campaign") {
		long i = 0;
		int primary = 0, secondary = 0;
		for (auto* goal : Team::home->objectives) {
			const int ordinal = goal->Priority() == 1 ? ++primary : ++secondary;
			if (i++ == objectiveNum) {
				goal->showScriptMarker(realX, realY, ordinal);
				break;
			}
		}
		return;
	}
	if (auto* goal = homeObjective(objectiveNum)) {
		goal->MarkerX(realX);
		goal->MarkerY(realY);
	}
}

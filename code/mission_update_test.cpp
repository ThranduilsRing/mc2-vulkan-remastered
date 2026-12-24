#include "mission_internal.h"
#include "../GameOS/gameos/diagnostic_trace.h"
// Dev mission test: reports cached objective states and submits normal player orders.
#include "player_unit_intent.h"
#include "brain_special_dispatch.h"
#include "unit_stance.h"
#include "brain_execution_policy.h"
#include "jump_target.h"
#include "net/runtime.h"
#include <map>

extern float worldUnitsPerMeter;
namespace {
bool captureSafeBlast(const glm::vec3& position, float radius, const std::vector<glm::vec3>& protectedPositions) {
    if (protectedPositions.empty()) return true;
    auto previous = protectedPositions.front();
    for (const auto& required : protectedPositions) {
        // Destruction effects can arm after a following convoy vehicle arrives.
        const auto segment = required - previous;
        const float fraction = std::clamp(glm::dot(position - previous, segment)
            / std::max(1.0f, glm::dot(segment, segment)), 0.0f, 1.0f);
        if (glm::distance(position, previous + segment * fraction) <= radius) return false;
        previous = required;
    }
    return true;
}
long applyPlayerIntent(Mission& mission, const mc2::player::UnitIntent& intent, long captureTarget = 0, bool jump = false) {
    auto* object = ObjectManager->getByWatchID(intent.unitWatchId);
    if (!object || !object->isMover()) return 1;
    auto* mover = static_cast<Mover*>(object);
    const bool cancelSupport = mover->refitBuddyWID || mover->recoverBuddyWID;
    const bool powerUp = object->getStatus() == OBJECT_STATUS_SHUTDOWN;
    TacticalOrder order;
    order.init(ORDER_ORIGIN_PLAYER, cancelSupport ? TACTICAL_ORDER_STOP
        : powerUp ? TACTICAL_ORDER_POWERUP : captureTarget ? TACTICAL_ORDER_CAPTURE
        : intent.goal == mc2::player::Goal::Attack ? TACTICAL_ORDER_ATTACK_OBJECT
        : intent.goal == mc2::player::Goal::Repair ? TACTICAL_ORDER_REFIT
        : intent.goal == mc2::player::Goal::Recover ? TACTICAL_ORDER_RECOVER
        : jump ? TACTICAL_ORDER_JUMPTO_POINT : TACTICAL_ORDER_MOVETO_POINT);
    if (cancelSupport || powerUp) {
        // Service owns shutdown; resume normal commands only after native cancellation/power-up.
    } else if (captureTarget) {
        order.targetWID = captureTarget;
        order.attackParams.type = ATTACK_NONE;
        order.attackParams.method = ATTACKMETHOD_RAMMING;
        order.attackParams.pursue = true;
    } else if (intent.goal == mc2::player::Goal::Recover) {
        order.targetWID = intent.targetWatchId;
        order.attackParams.type = ATTACK_NONE;
        order.attackParams.method = ATTACKMETHOD_RAMMING;
        order.attackParams.pursue = true;
    } else if (intent.goal == mc2::player::Goal::Repair) {
        order.targetWID = intent.targetWatchId;
        order.selectionIndex = -1;
        order.moveParams.faceObject = true;
        order.moveParams.fromArea = -1;
    } else if (intent.goal == mc2::player::Goal::Attack) {
        order.targetWID = intent.targetWatchId;
        order.attackParams.type = ATTACK_TO_DESTROY;
        order.attackParams.method = ATTACKMETHOD_RANGED;
        order.attackParams.range = intent.longRange ? FIRERANGE_LONG : FIRERANGE_OPTIMAL;
        order.attackParams.pursue = intent.posture == mc2::player::Posture::Engage
            && !static_cast<Mover*>(object)->isGuardTower();
    } else {
        order.moveParams.wayPath.numPoints = 1;
        order.moveParams.wayPath.curPoint = 0;
        glm::vec3 location;
        // Give native routing the destination, including detours around blocked terrain.
        if (jump) location = intent.location;
        else if (MoverGroup::calcMoveGoals(intent.location, 1, &location) != 1) return 1;
        order.moveParams.wayPath.points[0] = location.x;
        order.moveParams.wayPath.points[1] = location.y;
        order.moveParams.wayPath.points[2] = location.z;
    }
    order.moveParams.wayPath.mode[0] = TRAVEL_MODE_FAST;
    order.moveParams.wait = false;
    auto* pilot = static_cast<Mover*>(object)->getPilot();
    auto* current = pilot->getCurTacOrder();
    if (current && current->origin == ORDER_ORIGIN_PLAYER && current->code == order.code) {
        if (order.code == TACTICAL_ORDER_MOVETO_POINT) {
            const auto* path = pilot->getMovePath();
            if ((pilot->getMovePathRequest() || (path && path->numSteps > 0))
                && current->moveParams.wayPath.numPoints > 0
                && current->moveParams.wayPath.mode[0] == order.moveParams.wayPath.mode[0]) {
                const glm::vec3 previous{current->moveParams.wayPath.points[0], current->moveParams.wayPath.points[1], 0};
                int oldRow, oldCol, newRow, newCol;
                land->worldToCell(previous, oldRow, oldCol);
                const glm::vec3 requested{order.moveParams.wayPath.points[0], order.moveParams.wayPath.points[1], 0};
                land->worldToCell(requested, newRow, newCol);
                if (oldRow == newRow && oldCol == newCol) return 0;
            }
        } else if (current->targetWID == order.targetWID && (order.code != TACTICAL_ORDER_ATTACK_OBJECT
            || (current->attackParams.method == order.attackParams.method
                && current->attackParams.range == order.attackParams.range
                && current->attackParams.pursue == order.attackParams.pursue))) {
            return 0; // Preserve pursuit, aim and action progress for an unchanged order.
        }
    }
    const long result = mission.submitPlayerOrder(static_cast<Mover*>(object), order, false);
    if (!result && captureTarget)
        mc2::fmt::print_err("[PLAYER_BRAIN] wid={} event=capture target={} x={} y={}\n",
            intent.unitWatchId, captureTarget, object->getPosition().x, object->getPosition().y);
    return result;
}
const char* missionTestStatus(int state) {
    return state == OS_SUCCESSFUL ? "PASS" : state == OS_FAILED ? "FAIL" : "PENDING";
}
// The MC2_PLAY_MISSION_GOTO route position, shared by the walker (report=false) and the player brain (report=true).
struct MissionRoute {
    size_t index = 0; float arrived = -1.0f; bool reorder = false;
    size_t progressLeg = static_cast<size_t>(-1); long progressTarget = 0; mc2::player::LegProgress progress;
};
MissionRoute missionRoute;
// A unit of the home lance the route walks: a mech or a vehicle that is awake (an Active=0 part waits for its script and does not pull the centre), not out of action.
bool homeRouteUnit(Mover* unit) {
    return unit && unit->getAwake() && !unit->isDisabled() && !unit->isDestroyed() && unit->getStatus() != OBJECT_STATUS_SHUTDOWN && unit->getTeamId() == Team::home->id;
}
// The home lance's centre, false when no unit of it is left.
bool lanceCentre(glm::vec2& centre) {
    int count = 0;
    centre = {};
    for (long mi = 0; mi < ObjectManager->getNumMovers(); ++mi) {
        auto* pM = ObjectManager->getMover(mi);
        if (!homeRouteUnit(pM)) continue;
        centre += glm::vec2(pM->getPosition().x, pM->getPosition().y);
        ++count;
    }
    if (count) centre /= static_cast<float>(count);
    return count > 0;
}
// How close a mech must be to count as arrived: inside an area's radius of 60, else within 60.
float legReach(const mc2::player::RouteLeg& leg) { return leg.order == mc2::player::LegOrder::Area ? 20.0f : 60.0f; }
// The units a route leg of tag e names (its part ids, else any hostile mover near the leg point), nearest to the lance first.
mc2::player::EngageOrder legEngageOrder(const mc2::player::RouteLeg& leg) {
    const auto hostile = [](GameObjectPtr unit) { return unit->getTeam() && !Team::home->isFriendly(unit->getTeam()); };
    std::vector<mc2::player::LegUnit> units;
    const auto add = [&](GameObjectPtr unit) {
        const glm::vec3 at = unit->getPosition();
        // A capture order on a unit the engine cannot capture (a mech, a vehicle without the flag) ends at once and the squad goes back to attacking;
        // a disabled unit (an ejected 0502 Clan mech) is no target of the brain, so an attack leg that waits for it never moves on.
        const bool open = leg.order == mc2::player::LegOrder::CaptureUnit ? unit->isCaptureable(Team::home->getId()) : !unit->isDisabled();
        // The script flags its capture targets in its first update (0303: setCapturable on the supply trucks): at tick 0 a hostile unit that is not
        // capturable yet is still to come, else the route's first pass drops every capture leg as done.
        const bool alive = unit->getExists() && !unit->isDestroyed() && hostile(unit);
        units.push_back({static_cast<long>(unit->getWatchID()), {at.x, at.y}, alive && open, alive && !open && leg.order == mc2::player::LegOrder::CaptureUnit && scenarioTime < 5.0f});
    };
    for (long id : leg.ids) {
        if (auto* unit = ObjectManager->findByPartId(id)) add(unit);
        else if (auto* waiting = ObjectManager->findWaitingByPartId(id)) units.push_back({0, {}, false, !waiting->isDestroyed()});   // not created yet; a dead one is gone
    }
    for (long i = 0; leg.ids.empty() && i < ObjectManager->getNumMovers(); ++i) {
        auto* unit = ObjectManager->getMover(i);
        if (unit && std::hypot(unit->getPosition().x - leg.x, unit->getPosition().y - leg.y) <= 400.0f) add(unit);
    }
    glm::vec2 from{leg.x, leg.y};
    lanceCentre(from);
    return mc2::player::routeEngageOrder(units, from);
}
// The building a route leg names (tag b or c), or the unit it names (tag e), as the game sees it now.
mc2::player::BuildingOrder legBuildingOrder(const mc2::player::RouteLeg& leg) {
    if (mc2::player::unitLeg(leg)) {
        const auto order = legEngageOrder(leg);
        return {order.target, leg.order == mc2::player::LegOrder::CaptureUnit, order.done};
    }
    std::vector<mc2::player::LegBuilding> nearby;
    for (long i = 0; (leg.order == mc2::player::LegOrder::Destroy || leg.order == mc2::player::LegOrder::Capture)
                     && i < ObjectManager->getNumBuildings(); ++i) {
        auto* building = ObjectManager->getBuilding(i);
        if (!building) continue;
        const glm::vec3 position = building->getPosition();
        if (std::hypot(position.x - leg.x, position.y - leg.y) > 64.0f) continue;
        nearby.push_back({static_cast<long>(building->getWatchID()), {position.x, position.y},
            !building->getExists() || building->isDestroyed(), building->getTeamId() == Team::home->getId()});
    }
    return mc2::player::routeBuildingOrder(leg, nearby);
}
}

#ifdef MC2_SCRIPTED_MOVES_FIXTURE
bool CObjective::CompleteForMissionTest() {
    if (!IsActive() || m_resolved)
        return false;
    ResolveSuccess();
    return true;
}
#endif

void Mission::updateMissionTest(bool report) {
    if (!mc2::gate::get<"MC2_PLAY_MISSION">() || MPlayer || mc2::net::active() || !Team::home || !Commander::home) return;
    auto& test = missionTest;
    if (test.finished) return;
    if (!report) {
        if (mc2::gate::get<"MC2_PLAY_MISSION_INVULNERABLE">())
            Team::noPain[Team::home->getId()] = true;
        if (mc2::gate::get<"MC2_PLAY_MISSION_SKIP_CINEMATICS">() && eye && eye->inMovieMode)
            eye->forceMovieToEnd();
        // Dev-only: send the home lance to a world position ("x,y"), re-ordered every ~30 s until it is near.
        // Used to settle "do the enemies react when the player is inside their radius".
        const std::string gotoSpec = mc2::gate::str<"MC2_PLAY_MISSION_GOTO">();
        // Complete selected objective ordinals after the initial mover sample.
        // Their authored success actions run before ABL evaluates the next trigger.
#ifdef MC2_SCRIPTED_MOVES_FIXTURE
        if (gotoSpec.starts_with("complete:")) {
            if (scenarioTime >= 10.0f && eye && !eye->inMovieMode) {
                const auto selected = "," + gotoSpec.substr(9) + ",";
                int id = 0;
                for (auto* objective : Team::home->objectives) {
                    if (selected.find(std::format(",{},", id)) != std::string::npos
                        && objective->ReportedStatus() == OS_UNDETERMINED
                        && objective->CompleteForMissionTest())
                        mc2::fmt::print_err("Mission test completed objective {} at {:.2f} s\n", id, scenarioTime);
                    ++id;
                }
            }
            return;
        }
#endif
        // "remove:<watch id|name>:<seconds>": once, at that mission time, the first matching mover is removed exactly as the ABL ObjectRemove call does
        // (Mission::removeMover). Proof hook for "a forcibly despawned unit leaves nothing behind" (its shadow, its RT scene entry).
        if (gotoSpec.starts_with("remove:")) {
            static bool removed = false;
            const std::string rest = gotoSpec.substr(7);
            const auto colon = rest.rfind(':');
            const std::string want = rest.substr(0, colon);
            const float at = colon == std::string::npos ? 0.0f : static_cast<float>(std::atof(rest.c_str() + colon + 1));
            // Every mover is listed once, the first time it exists (a scripted unit may only appear mid-mission).
            // A mover that leaves the list (the game's own despawn, or this hook) is logged with its last position.
            const bool log = mc2_diag::tagRequested("MISSION_REMOVE");
            struct Seen { std::string name; float x, y; bool present; };
            static std::map<long, Seen> listed;
            for (auto& [wid, seen] : listed) seen.present = false;
            for (long i = 0; log && i < ObjectManager->getNumMovers(); ++i)
                if (auto* m = ObjectManager->getMover(i); m && m->getExists()) {
                    const long wid = static_cast<long>(m->getWatchID());
                    const bool fresh = !listed.contains(wid);
                    Seen& seen = listed[wid];
                    if (fresh) seen.name = m->getName() ? m->getName() : "";
                    seen.x = m->getPosition().x; seen.y = m->getPosition().y; seen.present = true;
                    if (fresh && mc2_diag::tagRequested("MISSION_REMOVE"))
                        mc2::fmt::print_err("[MISSION_REMOVE v1] mover t={:.2f} wid={} name={} pos={:.0f},{:.0f} movie={}\n", scenarioTime, wid, mc2::fmt::safe(m->getName()), seen.x, seen.y, eye && eye->inMovieMode ? 1 : 0);
                }
            std::erase_if(listed, [&](const auto& entry) {
                const auto& [wid, seen] = entry;
                if (seen.present) return false;
                if (mc2_diag::tagRequested("MISSION_REMOVE"))
                    mc2::fmt::print_err("[MISSION_REMOVE v1] gone t={:.2f} wid={} name={} last={:.0f},{:.0f}\n", scenarioTime, wid, seen.name.c_str(), seen.x, seen.y);
                return true;
            });
            if (!removed && scenarioTime >= at) {
                for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
                    auto* m = ObjectManager->getMover(i);
                    if (m && m->getExists() && (std::to_string(m->getWatchID()) == want || std::string_view(m->getName() ? m->getName() : "").find(want) != std::string_view::npos)) {
                        if (log && mc2_diag::tagRequested("MISSION_REMOVE"))
                            mc2::fmt::print_err("[MISSION_REMOVE v1] t={:.2f} wid={} name={} pos={:.0f},{:.0f}\n", scenarioTime, static_cast<long>(m->getWatchID()), mc2::fmt::safe(m->getName()), m->getPosition().x, m->getPosition().y);
                        mission->removeMover(m);
                        removed = true;
                        break;
                    }
                }
            }
            return;
        }
        // "crater:<count>:<firstSec>:<periodSec>": dev-only crater driver (PERF-03.3). At firstSec + k*periodSec of mission time, k < count, the
        // terrain around the first home mover is dented through Terrain::setVertexHeight (the same patch-upload path an editor stroke or a
        // crater takes). Positions are a fixed ring offset by k, so the tick list is deterministic. No sim state changes.
        if (gotoSpec.starts_with("crater:") && land && eye && !eye->inMovieMode) {
            static int fired = 0;
            int count = 0;
            float first = 10.0f, period = 2.0f;
            std::sscanf(gotoSpec.c_str() + 7, "%d:%f:%f", &count, &first, &period);
            if (fired < count && scenarioTime >= first + static_cast<float>(fired) * period) {
                for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
                    auto* m = ObjectManager->getMover(i);
                    if (!m || !m->getExists() || !m->getTeam() || !Team::home->isFriendly(m->getTeam())) continue;
                    int r = 0, c = 0;
                    land->worldToTile(m->getPosition(), r, c);
                    r += 4 + (fired % 3) * 3;
                    c += 4 + (fired / 3 % 3) * 3;
                    const int side = static_cast<int>(Terrain::realVerticesMapSide);
                    for (int dr = -1; dr <= 1; ++dr)
                        for (int dc = -1; dc <= 1; ++dc) {
                            const int rr = r + dr, cc = c + dc;
                            if (rr < 0 || cc < 0 || rr >= side || cc >= side) continue;
                            const int vi = rr * side + cc;
                            land->setVertexHeight(vi, land->getVertexHeight(vi) - (dr == 0 && dc == 0 ? 6.0f : 3.0f));
                        }
                    if (mc2_diag::tagRequested("MISSION_CRATER")) mc2::fmt::print_err("[MISSION_CRATER v1] t={:.2f} n={} vertex={},{}\n", scenarioTime, fired, r, c);
                    break;
                }
                ++fired;
            }
            return;
        }
        static int gotoTick = 0;
        // "attack:<name>": the home lance gets the classic player attack order on the first enemy whose name contains <name>.
        if (gotoSpec.starts_with("attack:") && eye && !eye->inMovieMode) {
            std::string want = gotoSpec.substr(7);
            // "attack:<name>:aggressive|defensive" also sets that stance on the whole lance (the right-click menu's effect, headless).
            mc2::stance::UnitStance stance = mc2::stance::UnitStance::Default;
            if (const auto colon = want.rfind(':'); colon != std::string::npos) {
                const std::string_view tail = std::string_view(want).substr(colon + 1);
                stance = tail == "aggressive" ? mc2::stance::UnitStance::Aggressive : tail == "defensive" ? mc2::stance::UnitStance::Defensive : stance;
                want.resize(colon);
            }
            Mover* enemy = nullptr;
            for (long i = 0; i < ObjectManager->getNumMovers() && !enemy; ++i) {
                auto* m = ObjectManager->getMover(i);
                if (m && m->getTeam() && !Team::home->isFriendly(m->getTeam()) && !m->isDestroyed() && !m->isDisabled() &&
                    (std::to_string(m->getWatchID()) == want || std::string_view(m->getName() ? m->getName() : "").find(want) != std::string_view::npos))
                    enemy = m;
            }
            const bool log = (gotoTick++ % 60) == 0;
            if (!enemy && log && mc2_diag::tagRequested("MISSION_GOTO")) {
                int shown = 0;
                for (long i = 0; i < ObjectManager->getNumMovers() && shown < 12; ++i) {
                    auto* m = ObjectManager->getMover(i);
                    if (m && m->getTeam() && !Team::home->isFriendly(m->getTeam()) && ++shown)
                        mc2::fmt::print_err("[MISSION_GOTO v1] attack candidate wid={} name={} dead={} disabled={}\n", static_cast<long>(m->getWatchID()), mc2::fmt::safe(m->getName()), m->isDestroyed() ? 1 : 0, m->isDisabled() ? 1 : 0);
                }
            }
            for (long i = 0; enemy && i < Team::home->getRosterSize(); ++i) {
                auto* mover = Team::home->getMover(i);
                if (!mover || mover->isDisabled() || mover->isDestroyed() || !mover->getPilot()) continue;
                mc2::stance::set(mover->getPilot()->getIndex(), stance);
                const TacticalOrder* cur = mover->getPilot()->getCurTacOrder();
                if (!cur || cur->code != TACTICAL_ORDER_ATTACK_OBJECT || cur->targetWID != enemy->getWatchID()) {
                    TacticalOrder order;
                    order.init(ORDER_ORIGIN_PLAYER, TACTICAL_ORDER_ATTACK_OBJECT);
                    order.targetWID = enemy->getWatchID();
                    order.attackParams.type = ATTACK_TO_DESTROY;
                    order.attackParams.method = ATTACKMETHOD_RANGED;
                    order.attackParams.range = static_cast<FireRangeType>(mover->attackRange);
                    order.attackParams.pursue = true;
                    order.moveParams.wayPath.mode[0] = TRAVEL_MODE_FAST;
                    order.pack(nullptr, nullptr);
                    mover->handleTacticalOrder(order);
                }
                if (log && mc2_diag::tagRequested("MISSION_GOTO")) {
                    int cycling = 0;
                    for (long w = mover->numOther; w < mover->numOther + mover->numWeapons; ++w)
                        cycling += mover->inventory[w].readyTime > scenarioTime ? 1 : 0;
                    glm::vec3 goal{0.0f};
                    const bool hasGoal = mover->getPilot()->getMoveGlobalGoal(goal);
                    const glm::vec3 p = mover->getPosition(), e = enemy->getPosition();
                    mc2::fmt::print_err("[ATTACK_RANGE v1] status t={:.1f} wid={} name={} target={} twid={} dist={:.0f} opt={:.0f} max={:.0f} cycling={}/{} pos={:.0f},{:.0f} tpos={:.0f},{:.0f} goal={}{:.0f},{:.0f}\n",
                        scenarioTime, static_cast<long>(mover->getWatchID()), mc2::fmt::safe(mover->getName()), mc2::fmt::safe(enemy->getName()),
                        static_cast<long>(enemy->getWatchID()), mover->distanceFrom(e), mover->getOptimalFireRange(), mover->getMaxFireRange(),
                        cycling, mover->numWeapons, p.x, p.y, e.x, e.y, hasGoal ? "" : "none:", goal.x, goal.y);
                }
            }
            return;
        }
        // "x,y" or a route "x,y[@N[u|k|b|c]];x,y;...": the lance walks the points in order. @N names the script objective the point serves; the tag
        // is the dwell on arrival (u 30 s: a unit that must die, k 90 s: an area the lance must hold, b 30 s / c 90 s: the building at the point to
        // destroy / capture, which the player brain then aims at). A leg is held until its objective N resolves, its building is destroyed (or
        // captured) or the dwell ends; a leg whose objective already resolved is skipped; an untagged leg advances on arrival (within 60).
        const auto route = mc2::player::parseRoute(gotoSpec);
        size_t& routeIndex = missionRoute.index;
        float& legArrived = missionRoute.arrived;
        if (!route.empty() && eye && !eye->inMovieMode && ((gotoTick++ % 900) == 0 || std::exchange(missionRoute.reorder, false))) {
            const size_t last = route.size() - 1;
            routeIndex = std::min(routeIndex, last);
            const auto objectiveOpen = [](int n) {
                int id = 0;
                for (auto* objective : Team::home->objectives)
                    if (id++ == n) return objective->ReportedStatus() == OS_UNDETERMINED;
                return true;
            };
            while (routeIndex < last && route[routeIndex].objective >= 0 && !objectiveOpen(route[routeIndex].objective)) {
                ++routeIndex;
                legArrived = -1.0f;
            }
            for (auto order = legBuildingOrder(route[routeIndex]); routeIndex < last && order.done; order = legBuildingOrder(route[routeIndex])) {
                if (mc2_diag::tagRequested("MISSION_ROUTE")) mc2::fmt::print_err("[MISSION_ROUTE v1] time={:.2f} leg={}/{} objective={} building={} event={}\n", scenarioTime, routeIndex + 1,
                    route.size(), route[routeIndex].objective, order.target, order.capture ? "captured_or_destroyed" : "destroyed");
                ++routeIndex;
                legArrived = -1.0f;
            }
            for (long mi = 0; mi < ObjectManager->getNumMovers(); ++mi) {
                auto* pM = ObjectManager->getMover(mi);
                if (!homeRouteUnit(pM)) continue;
                const glm::vec3 mechPos = pM->getPosition();
                const auto& leg = route[routeIndex];
                if (routeIndex < last && !mc2::player::unitLeg(leg) && std::hypot(mechPos.x - leg.x, mechPos.y - leg.y) < legReach(leg)) {
                    if (legArrived < 0.0f) legArrived = scenarioTime;
                    const float hold = leg.order == mc2::player::LegOrder::Area ? 300.0f : leg.dwell;   // an area is held until its objective resolves, at most 300 s
                    if (scenarioTime - legArrived >= hold) {
                        if (leg.order == mc2::player::LegOrder::Area)
                            mc2::fmt::print_err("[PLAYER_BRAIN] event=route_skip t={:.1f} leg={}/{} objective={} why=area_held_{:.0f}s_objective_unresolved\n",
                                scenarioTime, routeIndex + 1, route.size(), leg.objective, hold);
                        ++routeIndex;
                        legArrived = -1.0f;
                    }
                    break;
                }
            }
            // The unit a tag e leg attacks now: the lance walks to it, the player brain aims at it.
            GameObjectPtr engaged = nullptr;
            if (mc2::player::unitLeg(route[routeIndex])) {
                if (const auto order = legEngageOrder(route[routeIndex]); order.target) engaged = ObjectManager->getByWatchID(order.target);
                const long engagedId = engaged ? static_cast<long>(engaged->getWatchID()) : 0;
                if (engagedId != missionRoute.progressTarget && engaged)
                    mc2::fmt::print_err("[PLAYER_BRAIN] event=route_engage t={:.1f} leg={}/{} objective={} target={} name={}\n",
                        scenarioTime, routeIndex + 1, route.size(), route[routeIndex].objective, engagedId, mc2::fmt::safe(engaged->getName()));
                if (engagedId != missionRoute.progressTarget) missionRoute.progress = {};   // a kill is progress
                missionRoute.progressTarget = engagedId;
            }
            // No progress for 60 s of game time (not closer to the leg, the unit not damaged): say why and take the next leg.
            if (missionRoute.progressLeg != routeIndex) {
                missionRoute.progressLeg = routeIndex;
                missionRoute.progress = {};
            }
            glm::vec2 lance;
            if (routeIndex < last && (engaged || legArrived < 0.0f) && lanceCentre(lance)) {
                const auto& leg = route[routeIndex];
                const glm::vec3 at = engaged ? engaged->getPosition() : glm::vec3(leg.x, leg.y, 0.0f);
                float remaining = 0, total = 0;
                if (engaged && engaged->isMover()) {
                    auto* target = static_cast<Mover*>(engaged);
                    for (int loc = 0; loc < target->numBodyLocations; ++loc) {
                        remaining += target->body[loc].curInternalStructure;
                        total += target->body[loc].maxInternalStructure;
                    }
                }
                const float damage = total > 0 ? 1.0f - remaining / total : 0.0f;
                if (mc2::player::legStalled(missionRoute.progress, scenarioTime, glm::length(glm::vec2(at.x, at.y) - lance) - 2000.0f * damage)) {
                    mc2::fmt::print_err("[PLAYER_BRAIN] event=route_skip t={:.1f} leg={}/{} objective={} why=no_progress_60s lance={:.0f},{:.0f} leg_at={:.0f},{:.0f} target={}\n",
                        scenarioTime, routeIndex + 1, route.size(), leg.objective, lance.x, lance.y, at.x, at.y, engaged ? static_cast<long>(engaged->getWatchID()) : 0L);
                    ++routeIndex;
                    legArrived = -1.0f;
                    missionRoute.progress = {};
                    engaged = nullptr;
                    missionRoute.progressTarget = 0;
                }
            }
            const auto [gx, gy] = engaged ? std::pair{engaged->getPosition().x, engaged->getPosition().y}
                                          : std::pair{route[routeIndex].x, route[routeIndex].y};
            for (long mi = 0; mi < ObjectManager->getNumMovers(); ++mi) {
                auto* pM = ObjectManager->getMover(mi);
                if (!homeRouteUnit(pM)) continue;
                MechWarriorPtr pilot = pM->getPilot();
                if (!pilot) continue;
                glm::vec3 goal(gx, gy, 0.0f);
                goal.z = land->getTerrainElevation(goal);
                const glm::vec3 pos = pM->getPosition();
                if (std::hypot(pos.x - gx, pos.y - gy) < (engaged ? 250.0f : legReach(route[routeIndex]))) continue;   // within reach of its unit the brain's attack order takes over
                pilot->orderMoveToPoint(false, true, ORDER_ORIGIN_COMMANDER, goal, -1, TACORDER_PARAM_RUN);
                if (mc2_diag::tagRequested("MISSION_GOTO")) mc2::fmt::print_err("[MISSION_GOTO v1] mech={} leg={}/{} from={:.0f},{:.0f} to={:.0f},{:.0f}\n",
                    mi, routeIndex + 1, route.size(), pos.x, pos.y, gx, gy);
            }
        }
        return;
    }

    int id = 0, passed = 0, failed = 0, pending = 0;
    CObjective* destination = nullptr;
    for (auto* objective : Team::home->objectives) {
        const int state = objective->ReportedStatus();
        if (static_cast<int>(test.objectives.size()) <= id) test.objectives.push_back(-1);
        if (test.objectives[id] != state) {
            mc2::fmt::print_err("[MISSION_OBJECTIVES v1] id={} text_key={} state={} primary={} hidden={} x={} y={}\n",
                id, objective->TitleUseResourceString() ? std::to_string(objective->TitleResourceStringID()) : std::format("fit:{}", id),
                missionTestStatus(state), objective->Priority() == 1,
                objective->IsHiddenTrigger(), objective->MarkerX(), objective->MarkerY());
            test.objectives[id] = state;
            if (state == OS_FAILED)   // what the failure saw: every building a route leg names
                for (const auto& leg : mc2::player::parseRoute(mc2::gate::str<"MC2_PLAY_MISSION_GOTO">()))
                    for (long i = 0; leg.order == mc2::player::LegOrder::Capture && i < ObjectManager->getNumBuildings(); ++i) {
                        auto* building = ObjectManager->getBuilding(i);
                        if (building && std::hypot(building->getPosition().x - leg.x, building->getPosition().y - leg.y) <= 64.0f)
                            mc2::fmt::print_err("[MISSION_FAIL_BUILDING v1] id={} wid={} exists={} destroyed={} team={} damage={:.0f}\n", id,
                                static_cast<long>(building->getWatchID()), building->getExists(), building->isDestroyed(), building->getTeamId(), building->getDamage());
                    }
        }
        // Hidden triggers are mission scripting machinery, not player objectives.
        if (!objective->IsHiddenTrigger()) {
            passed += state == OS_SUCCESSFUL;
            failed += state == OS_FAILED;
            pending += state == OS_UNDETERMINED;
            if (state == OS_UNDETERMINED && objective->IsActive()
                && (!destination || (objective->Priority() == 1 && destination->Priority() != 1)))
                destination = objective;
        }
        ++id;
    }

    for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
        auto* mover = ObjectManager->getMover(i);
        if (!mover || !mover->getTeam() || Team::home->isFriendly(mover->getTeam())) continue;
        const long wid = mover->getWatchID();
        auto found = std::ranges::find(test.enemies, wid, &MissionTestState::Enemy::wid);
        if (found == test.enemies.end()) {
            test.enemies.push_back({wid, mover->getPosition()});
            found = std::prev(test.enemies.end());
            mc2::fmt::print_err("[MISSION_ENEMIES v1] event=spawn wid={} count={}\n", wid, test.enemies.size());
        }
        if (!found->moved && glm::distance(found->position, mover->getPosition()) > 5.0f) {
            found->moved = true;
            mc2::fmt::print_err("[MISSION_ENEMIES v1] event=react_move wid={}\n", wid);
        }
        if (!found->dead && (mover->isDestroyed() || mover->isDisabled())) {
            found->dead = true;
            mc2::fmt::print_err("[MISSION_ENEMIES v1] event=disabled_or_dead wid={}\n", wid);
        }
        float health = 0;
        for (int loc = 0; loc < mover->numArmorLocations; ++loc) health += mover->armor[loc].curArmor;
        for (int loc = 0; loc < mover->numBodyLocations; ++loc) health += mover->body[loc].curInternalStructure;
        if (!found->damaged && found->health >= 0 && health < found->health) {
            found->damaged = true;
            mc2::fmt::print_err("[MISSION_ENEMIES v1] event=damage wid={}\n", wid);
        }
        found->health = health;
        if (!found->destroyed && mover->isDestroyed()) {
            found->destroyed = true;
            mc2::fmt::print_err("[MISSION_ENEMIES v1] event=destroyed wid={}\n", wid);
        }
    }
    const bool timeout = scenarioTime >= mc2::gate::get<"MC2_PLAY_MISSION_SECONDS">();
    if (terminationCounterStarted || scenarioResult != mis_PLAYING || terminationResult == 9999 || timeout) {
        const bool ended = terminationCounterStarted || scenarioResult != mis_PLAYING || terminationResult == 9999;
        const bool won = ended && (terminationResult == mis_PLAYER_WIN_BIG || terminationResult == mis_PLAYER_WIN_SMALL
            || scenarioResult == mis_PLAYER_WIN_BIG || scenarioResult == mis_PLAYER_WIN_SMALL);
        int losses = 0, survivors = 0;
        for (long i = 0; i < Team::home->getRosterSize(); ++i) {
            auto* unit = Team::home->getMover(i);
            if (!unit || unit->getCommanderId() != Commander::home->getId()) continue;
            if (!unit->getExists() || unit->isDisabled() || unit->isDestroyed()) ++losses;
            else ++survivors;
        }
        mc2::fmt::print_err("[MISSION_VERDICT v1] verdict={} passed={} failed={} pending={} time={:.2f} enemies={} reacted={} disabled_or_dead={} damaged={} destroyed={} losses={} survivors={}\n",
            won ? "PASS" : timeout ? "TIMEOUT" : "FAIL", passed, failed, pending, scenarioTime, test.enemies.size(),
            std::ranges::count(test.enemies, true, &MissionTestState::Enemy::moved),
            std::ranges::count(test.enemies, true, &MissionTestState::Enemy::dead),
            std::ranges::count(test.enemies, true, &MissionTestState::Enemy::damaged),
            std::ranges::count(test.enemies, true, &MissionTestState::Enemy::destroyed), losses, survivors);
        test.finished = true;
        return;
    }
    if (!destination || scenarioTime < test.nextOrder || mc2::gate::str<"MC2_PLAY_MISSION_GOTO">().starts_with("attack:")) return;
    test.nextOrder = scenarioTime + 2.0f;
    // A visible flag objective can be completed by a hidden capture/destroy objective.
    // Follow that objective's real targets; never change the flag or its status here.
    std::vector<mc2::player::FlagProducer> producers;
    std::vector<CObjective*> producerObjectives;
    for (auto* objective : Team::home->objectives) {
        for (auto* action : objective->m_actionList)
            if (auto* flag = dynamic_cast<CSetBooleanFlag*>(action))
                producers.push_back({flag->FlagID(), flag->FlagValue(),
                    objective->IsActive() && objective->ReportedStatus() == OS_UNDETERMINED,
                    static_cast<unsigned>(producerObjectives.size())});
        producerObjectives.push_back(objective);
    }
    std::vector<mc2::player::FlagRequirement> conditions;
    for (auto* condition : destination->m_conditionList) {
        auto* flag = dynamic_cast<CBooleanFlagIsSet*>(condition);
        conditions.push_back({condition->Status() == OS_SUCCESSFUL,
            flag ? flag->FlagID() : std::string_view{}, flag && flag->FlagValue()});
    }
    if (auto index = mc2::player::flagProducer(conditions, producers))
        destination = producerObjectives[*index];
    glm::vec3 location{destination->MarkerX(), destination->MarkerY(), 0.0f};
    GameObjectPtr objectiveTarget = nullptr;
    bool captureObjective = false;
    std::vector<long> captureTargets;
    for (auto* objective : Team::home->objectives) {
        if (objective->ReportedStatus() != OS_UNDETERMINED) continue;
        for (auto* condition : objective->m_conditionList)
            if (condition->Species() == CAPTURE_UNIT)
                if (auto* specific = dynamic_cast<CSpecificUnitObjectiveCondition*>(condition))
                    captureTargets.push_back(specific->UnitWatchID());
    }
    std::vector<glm::vec3> capturePositions;
    for (const auto& leg : mc2::player::parseRoute(mc2::gate::str<"MC2_PLAY_MISSION_GOTO">()))   // the units a route wants captured stay off the squads' target list
        for (long id : leg.order == mc2::player::LegOrder::CaptureUnit ? leg.ids : std::vector<long>{})
            if (auto* unit = ObjectManager->findByPartId(id)) captureTargets.push_back(unit->getWatchID());
    for (const auto& keep : mc2::player::keepAlive(mc2::gate::str<"MC2_PLAY_MISSION_GOTO">())) {   // the units and buildings whose death fails an open objective
        int id = 0;
        bool open = true;
        for (auto* objective : Team::home->objectives)
            if (id++ == keep.objective) open = objective->ReportedStatus() == OS_UNDETERMINED;
        if (!open) continue;
        for (long partId : keep.ids)
            if (auto* unit = ObjectManager->findByPartId(partId)) captureTargets.push_back(unit->getWatchID());
        GameObjectPtr nearest = nullptr;
        float nearestDistance = 32.0f;
        for (long i = 0; keep.ids.empty() && i < ObjectManager->getNumBuildings(); ++i) {
            auto* building = ObjectManager->getBuilding(i);
            const float distance = building ? std::hypot(building->getPosition().x - keep.x, building->getPosition().y - keep.y) : nearestDistance + 1.0f;
            if (distance <= nearestDistance) { nearestDistance = distance; nearest = building; }
        }
        if (nearest) captureTargets.push_back(nearest->getWatchID());
    }
    for (long wid : captureTargets)
        if (auto* required = ObjectManager->getByWatchID(wid))
            capturePositions.push_back(required->getPosition());
    for (const auto& leg : mc2::player::parseRoute(mc2::gate::str<"MC2_PLAY_MISSION_GOTO">()))   // a building a route captures stays standing too: dm_01 fails its objective when both are destroyed (an exploding unit of the lance's fight)
        for (long i = 0; leg.order == mc2::player::LegOrder::Capture && i < ObjectManager->getNumBuildings(); ++i)
            if (auto* building = ObjectManager->getBuilding(i); building && !building->isDestroyed() && std::hypot(building->getPosition().x - leg.x, building->getPosition().y - leg.y) <= 64.0f)
                capturePositions.push_back(building->getPosition());
    const auto captureSafeTarget = [&](GameObjectPtr enemy) {
        if (mc2::player::protectedCaptureTarget(enemy->getWatchID(), captureTargets)) return false;
        float damage = 0, radius = 0;
        if (enemy->getObjectClass() == GROUNDVEHICLE) {
            auto* type = static_cast<GroundVehicleType*>(enemy->getObjectType());
            damage = type->explDmg; radius = type->explRad;
        } else if (enemy->getObjectClass() == BATTLEMECH) {
            auto* type = static_cast<BattleMechType*>(enemy->getObjectType());
            damage = type->explDmg; radius = type->explRad;
        }
        return damage <= 0 || captureSafeBlast(enemy->getPosition(),
            (radius + 100.0f) * worldUnitsPerMeter, capturePositions);
    };
    bool extracting = false;
    for (auto* condition : destination->m_conditionList) {
        if (condition->Status() == OS_SUCCESSFUL) continue;
        auto point = condition->GetObjectivePosition();
        if (condition->Species() == DESTROY_ALL_ENEMY_UNITS
            || condition->Species() == DESTROY_NUMBER_OF_ENEMY_UNITS) {
            // These conditions have no marker or specific unit ID to navigate to.
            for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
                auto* enemy = ObjectManager->getMover(i);
                if (!enemy || !enemy->getTeam() || Team::home->isFriendly(enemy->getTeam())
                    || !enemy->getExists() || enemy->isDisabled() || enemy->isDestroyed()) continue;
                objectiveTarget = enemy;
                location = enemy->getPosition();
                break;
            }
            break;
        }
        // Unmarked unit objectives have no navigation marker (often 0,0).
        if (auto* specific = dynamic_cast<CSpecificUnitObjectiveCondition*>(condition)) {
            if (!objectiveTarget && (condition->Species() == DESTROY_SPECIFIC_ENEMY_UNIT
                || condition->Species() == CAPTURE_OR_DESTROY_SPECIFIC_ENEMY_UNIT
                || condition->Species() == DEAD_OR_FLED_SPECIFIC_ENEMY_UNIT
                || condition->Species() == CAPTURE_UNIT)) {
                objectiveTarget = ObjectManager->getByWatchID(specific->UnitWatchID());
                captureObjective = condition->Species() == CAPTURE_UNIT;
                if (objectiveTarget)
                    location = objectiveTarget->getPosition();
            }
            continue;
        }
        // Work on the first unfinished condition with a position, rather than
        // repeatedly walking to the last condition or an already visited marker.
        if (point.x <= -999000.0f || point.y <= -999000.0f) continue;
        location = point;
        extracting = condition->Species() == MOVE_ALL_SURVIVING_MECHS_TO_AREA
            || condition->Species() == MOVE_ALL_SURVIVING_UNITS_TO_AREA
            || condition->Species() == MOVE_ALL_UNITS_TO_AREA;
        captureObjective = condition->Species() == CAPTURE_STRUCTURE;
        if (condition->Species() == DESTROY_SPECIFIC_STRUCTURE
            || condition->Species() == CAPTURE_OR_DESTROY_SPECIFIC_STRUCTURE || captureObjective) {
            for (long i = 0; i < ObjectManager->getNumBuildings(); ++i) {
                auto* building = ObjectManager->getBuilding(i);
                if (building && building->getExists() && !building->isDestroyed()
                    && glm::distance(building->getPosition(), point) < 1.0f)
                    objectiveTarget = building;
            }
        }
        if (condition->Species() == CAPTURE_OR_DESTROY_SPECIFIC_STRUCTURE && objectiveTarget)
            captureObjective = objectiveTarget->getFlag(OBJECT_FLAG_CAPTURABLE);
        break;
    }
    const bool recoverCapture = captureObjective && objectiveTarget
        && objectiveTarget->getObjectClass() == BATTLEMECH && objectiveTarget->isDisabled()
        && !objectiveTarget->isDestroyed();
    auto* supportGui = MissionInterfaceManager::instance();
    const long recoveryCost = supportGui ? supportGui->getControlGui()->playerSupportCost(ControlGui::RECOVERY_TEAM) : -1;
    const long resourcePoints = LogisticsData::instance->getResourcePoints();
    const bool seekRecoveryFunds = recoverCapture && resourcePoints < recoveryCost;
    if (seekRecoveryFunds) {
        BuildingPtr resource = nullptr;
        for (long i = 0; i < ObjectManager->getNumBuildings(); ++i) {
            auto* building = ObjectManager->getBuilding(i);
            if (!building || !building->getExists() || building->isDestroyed() || !building->canBeCaptured()
                || building->getTeamId() == Team::home->getId()
                || static_cast<BuildingType*>(building->getObjectType())->resourcePoints <= 0) continue;
            if (!resource || building->distanceFrom(location) < resource->distanceFrom(location)) resource = building;
        }
        if (resource) { objectiveTarget = resource; location = resource->getPosition(); }
    }
    // A converted MC1 objective holds only a script flag: the current route leg names its building and whether to destroy or capture it.
    if (!objectiveTarget && !extracting) {
        const auto route = mc2::player::parseRoute(mc2::gate::str<"MC2_PLAY_MISSION_GOTO">());
        if (missionRoute.index < route.size()) {
            const auto order = legBuildingOrder(route[missionRoute.index]);
            if (order.done) missionRoute.reorder = true;   // the walker moves on to the next leg
            else if (auto* building = order.target ? ObjectManager->getByWatchID(order.target) : nullptr) {
                objectiveTarget = building;
                captureObjective = order.capture;
                location = building->getPosition();
            }
            else
                location = glm::vec3(route[missionRoute.index].x, route[missionRoute.index].y, 0.0f);   // the squads walk to the leg (an area, a dwell point), not to the objective's marker (0,0)
        }
    }
    // Stable four-unit squads survive casualties; support units follow the nearest squad.
    std::vector<MoverPtr> units;
    bool hasRepair = false, needsRepair = false;
    for (long i = 0; i < Team::home->getRosterSize(); ++i) {
        auto* mover = Team::home->getMover(i);
        if (!mover || mover->getCommanderId() != Commander::home->getId() || !mover->getExists()
            || mover->isDisabled() || mover->isDestroyed() || !mover->getPilot()) continue;
        units.push_back(mover);
        hasRepair |= mover->isRefit() && mover->getRefitPoints() > 0;
        float armor = 0, total = 0;
        for (int loc = 0; loc < mover->numArmorLocations; ++loc) {
            armor += mover->armor[loc].curArmor;
            total += mover->armor[loc].maxArmor;
        }
        needsRepair |= mover->getObjectClass() == BATTLEMECH && mover->needsRefit()
            && (total <= 0 || armor < total * 0.85f);
        if (!mover->isRefit() && !mover->isRecover() && !mover->isGuardTower()
            && std::ranges::find(test.squadMembers, mover->getWatchID()) == test.squadMembers.end())
            test.squadMembers.push_back(mover->getWatchID());
    }
    std::vector<mc2::player::SquadIntent> squads(std::max<std::size_t>(1, (test.squadMembers.size() + 3) / 4));
    std::vector<int> members(squads.size());
    const auto squadIndex = [&](MoverPtr mover) {
        const auto found = std::ranges::find(test.squadMembers, mover->getWatchID());
        return found == test.squadMembers.end() ? std::size_t{0}
            : static_cast<std::size_t>(found - test.squadMembers.begin()) / 4;
    };
    for (auto* mover : units) {
        if (mover->isRefit() || mover->isRecover() || mover->isGuardTower()) continue;
        const auto index = squadIndex(mover);
        auto& squad = squads[index];
        squad.id = static_cast<unsigned>(index);
        if (!squad.leaderWatchId) squad.leaderWatchId = mover->getWatchID();
        squad.rally += mover->getPosition();
        ++members[index];
    }
    for (std::size_t i = 0; i < squads.size(); ++i) {
        auto& squad = squads[i];
        squad.extracting = extracting;
        if (members[i]) squad.rally /= static_cast<float>(members[i]);
        float best = -1;
        for (auto* mover : units) {
            if (squadIndex(mover) != i || mover->isRefit() || mover->isRecover()) continue;
            std::array<int, MAX_CONTACTS_PER_TEAM> contacts{};
            const long count = mover->getContacts(contacts.data(), (1 | 64), CONTACT_SORT_DISTANCE);
            for (long c = 0; c < count; ++c) {
                auto* enemy = ObjectManager->get(contacts[c]);
                if (!enemy || !enemy->getExists() || enemy->isDisabled() || enemy->isDestroyed()
                    || (captureObjective && enemy == objectiveTarget)
                    || !captureSafeTarget(enemy)
                    || !mover->isEnemy(enemy->getTeam()) || !mover->lineOfSight(enemy)) continue;
                const float distance = mover->distanceFrom(enemy->getPosition());
                if (distance > std::max(300.0f, mover->getMaxFireRange())) continue;
                const auto route = location - mover->getPosition();
                const float fraction = std::clamp(glm::dot(enemy->getPosition() - mover->getPosition(), route)
                    / std::max(1.0f, glm::dot(route, route)), 0.0f, 1.0f);
                if (extracting) {
                    if (glm::distance(enemy->getPosition(), location) >= MaxExtractUnitDistance) continue;
                } else if (enemy != objectiveTarget && (distance > std::max(200.0f, mover->getMaxFireRange())
                    || glm::distance(enemy->getPosition(), mover->getPosition() + fraction * route) > 400)) continue;
                float remaining = 0, total = 0;
                if (enemy->isMover()) {
                    auto* target = static_cast<Mover*>(enemy);
                    for (int loc = 0; loc < target->numBodyLocations; ++loc) {
                        remaining += target->body[loc].curInternalStructure;
                        total += target->body[loc].maxInternalStructure;
                    }
                }
                const float condition = total > 0 ? remaining / total : 1.0f;
                const float score = (1.0f + enemy->getThreatRating())
                    / ((100.0f + distance) * (0.5f + 0.5f * condition))
                    + (enemy == objectiveTarget && !captureObjective ? 1000.0f : 0.0f);
                if (score > best) { best = score; squad.targetWatchId = enemy->getWatchID(); }
            }
        }
        mc2::fmt::print_err("[PLAYER_SQUAD v1] time={:.2f} squad={} leader={} members={} focus={} x={:.1f} y={:.1f}\n",
            scenarioTime, i, squad.leaderWatchId, members[i], squad.targetWatchId, squad.rally.x, squad.rally.y);
    }
    if (!extracting && !units.empty() && scenarioTime >= test.nextSupport) {
        auto* gui = MissionInterfaceManager::instance();
        auto position = units.front()->getPosition();
        float ownStrength = 0, enemyStrength = 0;
        for (auto* ally : units)
            if (!ally->isRefit() && !ally->isRecover() && ally->distanceFrom(position) < 600)
                ownStrength += std::max(1.0f, static_cast<float>(ally->getThreatRating()));
        for (const auto& contact : test.enemies) {
            auto* enemy = ObjectManager->getByWatchID(contact.wid);
            if (enemy && enemy->getTeam() && !Team::home->isFriendly(enemy->getTeam())
                && enemy->getExists() && !enemy->isDisabled() && !enemy->isDestroyed()
                && enemy->distanceFrom(position) < 600 && Team::home->teamLineOfSight(enemy->getPosition(), 0.0f))
                enemyStrength += std::max(1.0f, static_cast<float>(enemy->getThreatRating()));
        }
        const bool outmatched = enemyStrength > ownStrength * 0.75f;
        const auto safe = [&](const glm::vec3& point, float radius) {
            for (const auto& contact : test.enemies) {
                auto* enemy = ObjectManager->getByWatchID(contact.wid);
                if (enemy && enemy->getTeam() && !Team::home->isFriendly(enemy->getTeam())
                    && enemy->getExists() && !enemy->isDisabled() && !enemy->isDestroyed()
                    && Team::home->teamLineOfSight(enemy->getPosition(), 0.0f)
                    && enemy->distanceFrom(point) < radius) return false;
            }
            return true;
        };
        bool purchased = false;
        if (gui && (needsRepair || scenarioTime < 10) && !hasRepair && safe(position, 250))
            purchased = gui->requestPlayerSupport(ControlGui::REPAIR_VEHICLE, position);
        const bool lostUnit = std::ranges::any_of(test.squadMembers, [](long wid) {
            auto* unit = ObjectManager->getByWatchID(wid);
            return !unit || !unit->getExists() || unit->isDisabled() || unit->isDestroyed();
        });
        if (gui && !purchased && (lostUnit || recoverCapture)) {
            for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
                auto* wreck = ObjectManager->getMover(i);
                if (recoverCapture && wreck != objectiveTarget) continue;
                if (!wreck || !wreck->getExists() || !wreck->isDisabled() || wreck->isDestroyed()
                    || wreck->getObjectClass() != BATTLEMECH || wreck->recoverBuddyWID
                    || !safe(wreck->getPosition(), 300)) continue;
                if (gui->requestPlayerSupport(ControlGui::RECOVERY_TEAM, wreck->getPosition(), wreck)) {
                    purchased = true;
                    break;
                }
            }
        }
        if (gui && !purchased && outmatched) {
            for (const auto& squad : squads) {
                auto* target = ObjectManager->getByWatchID(squad.targetWatchId);
                if (!target) continue;
                bool clear = true;
                for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
                    auto* ally = ObjectManager->getMover(i);
                    if (ally && ally->getTeam() && Team::home->isFriendly(ally->getTeam())
                        && ally->getExists() && !ally->isDestroyed()
                        && ally->distanceFrom(target->getPosition()) < 150) clear = false;
                }
                if (clear && gui->requestPlayerSupport(ControlGui::LARGE_AIRSTRIKE, target->getPosition())) {
                    purchased = true;
                    test.airstrikePosition = target->getPosition();
                    test.airstrikeUntil = scenarioTime + 15.0f;
                    break;
                }
            }
        }
        if (gui && !purchased && outmatched && !test.artilleryOrdered && safe(position, 100)) {
            purchased = gui->requestPlayerSupport(ControlGui::GUARD_TOWER, position);
            test.artilleryOrdered = purchased;
        }
        mc2::fmt::print_err("[PLAYER_RESOURCES v1] time={:.2f} rp={} repair_present={} repair_needed={} purchased={} allow_repair={} allow_salvage={} allow_air={} allow_arty={}\n",
            scenarioTime, LogisticsData::instance->getResourcePoints(), hasRepair, needsRepair, purchased,
            LogisticsData::instance->canHaveRepairTruck(), LogisticsData::instance->canHaveSalavageCraft(),
            LogisticsData::instance->canHaveAirStrike(), LogisticsData::instance->canHaveArtilleryPiece());
        test.nextSupport = scenarioTime + (purchased ? 20.0f : 6.0f);
    }
    int issued = 0, rejected = 0, retreating = 0;
    long focus = 0;
    for (long i = 0; i < Team::home->getRosterSize(); ++i) {
        auto* mover = Team::home->getMover(i);
        if (!mover || mover->getCommanderId() != Commander::home->getId() || mover->isDisabled()
            || !mover->getExists() || !mover->getPilot()) continue;
        if (!extracting && (mover->refitBuddyWID || mover->recoverBuddyWID)) {
            auto* buddy = ObjectManager->getByWatchID(mover->refitBuddyWID
                ? mover->refitBuddyWID : mover->recoverBuddyWID);
            auto* service = mover->isRefit() || mover->isRecover() ? mover
                : buddy && buddy->isMover() ? static_cast<Mover*>(buddy) : nullptr;
            const auto* order = service && service->getPilot() ? service->getPilot()->getCurTacOrder() : nullptr;
            if (buddy && buddy->getExists() && !buddy->isDestroyed() && order
                && (order->code == TACTICAL_ORDER_RECOVER
                    || (order->code == TACTICAL_ORDER_REFIT && !buddy->isDisabled()))) continue;
        }
        auto index = squadIndex(mover);
        if (mover->isRefit() || mover->isRecover()) {
            float nearest = 1e30f;
            for (std::size_t j = 0; j < squads.size(); ++j) {
                const float distance = mover->distanceFrom(squads[j].rally);
                if (members[j] && distance < nearest) { nearest = distance; index = j; }
            }
        }
        auto intent = producePlayerIntent(mover->getPilot(), location,
            extracting ? squads[index].targetWatchId
                : objectiveTarget && !captureObjective ? objectiveTarget->getWatchID() : 0, squads[index], scenarioTime);
        auto* intentTarget = ObjectManager->getByWatchID(intent.targetWatchId);
        if ((captureObjective && objectiveTarget && intent.targetWatchId == objectiveTarget->getWatchID())
            || (intent.goal == mc2::player::Goal::Attack && intentTarget && !captureSafeTarget(intentTarget))) {
            intent = {static_cast<long>(mover->getWatchID()), mc2::player::Goal::Move, location};
            intent.posture = mc2::player::Posture::Advance;
        }
        auto* lastTarget = mover->getPilot()->getLastTarget();
        if (lastTarget && !captureSafeTarget(lastTarget)) mover->getPilot()->setLastTarget(nullptr);
        // Keep the force outside its own pending strike, including moving/capturing units.
        if (scenarioTime < test.airstrikeUntil && !mover->isRefit() && !mover->isRecover()
            && !mover->isGuardTower()) {
            const auto away = mover->getPosition() - test.airstrikePosition;
            intent = {static_cast<long>(mover->getWatchID()), mc2::player::Goal::Move, mover->getPosition()};
            intent.posture = mc2::player::Posture::Retreat;
            if (mover->distanceFrom(test.airstrikePosition) < 150 && glm::length(away) > 0)
                intent.location += glm::normalize(away) * 1200.0f;
        }
        focus = squads[index].targetWatchId;
        float armor = 0, maxArmor = 0, structure = 0, maxStructure = 0;
        for (int loc = 0; loc < mover->numArmorLocations; ++loc) {
            armor += mover->armor[loc].curArmor;
            maxArmor += mover->armor[loc].maxArmor;
        }
        for (int loc = 0; loc < mover->numBodyLocations; ++loc) {
            structure += mover->body[loc].curInternalStructure;
            maxStructure += mover->body[loc].maxInternalStructure;
        }
        auto* chosen = ObjectManager->getByWatchID(intent.targetWatchId);
        mc2::fmt::print_err("[PLAYER_PILOT v1] time={:.2f} wid={} goal={} posture={} target={} distance={:.1f} range={:.1f} armor={:.2f} structure={:.2f} refit={} points={} buddy={} rp={} x={:.1f} y={:.1f} squad={} leader={}\n",
            scenarioTime, mover->getWatchID(), static_cast<int>(intent.goal), static_cast<int>(intent.posture),
            intent.targetWatchId, chosen ? mover->distanceFrom(chosen->getPosition()) : -1.0f,
            mover->getMaxFireRange(), maxArmor > 0 ? armor / maxArmor : 1.0f,
            maxStructure > 0 ? structure / maxStructure : 1.0f, mover->isRefit(),
            mover->getRefitPoints(), mover->refitBuddyWID, LogisticsData::instance->getResourcePoints(),
            mover->getPosition().x, mover->getPosition().y, index, squads[index].leaderWatchId);
        auto* runtime = mover->getPilot()->getBrainRuntime();
        const bool recovering = runtime->playerRecoverUntil > scenarioTime;
        auto* current = mover->getPilot()->getCurTacOrder();
        const bool healthRetreat = intent.posture == mc2::player::Posture::Retreat && runtime->retreatEffectApplied;
        if (captureObjective && objectiveTarget && !recovering && !healthRetreat
            && scenarioTime >= test.airstrikeUntil
            && current && current->code == TACTICAL_ORDER_CAPTURE && current->targetWID == objectiveTarget->getWatchID()) {
            ++issued; // Let the normal capture action finish before taking another side fight.
            continue;
        }
        retreating += intent.posture == mc2::player::Posture::Retreat;
        const long capture = captureObjective && objectiveTarget
            && intent.goal == mc2::player::Goal::Move && intent.posture == mc2::player::Posture::Advance
            && !mover->isRefit() && !mover->isRecover() && !mover->isGuardTower()
            && !recovering ? objectiveTarget->getWatchID() : 0;
        if (mover->isJumping()) { ++issued; continue; }
        bool jump = false;
        if (recovering && mover->canJump() && !capture && intent.goal == mc2::player::Goal::Move) {
            // Keep the lateral recovery waypoint when the objective is a capture target.
            const auto jumpGoal = captureObjective ? intent.location : location;
            for (const auto& landing : mc2::player::jumpApproaches(mover->getPosition(), jumpGoal, mover->getJumpRange())) {
                if (captureObjective && objectiveTarget && objectiveTarget->isMover()
                    && glm::distance(glm::vec2(landing), glm::vec2(objectiveTarget->getPosition()))
                        <= mover->getExtentRadius() + objectiveTarget->getExtentRadius()) continue;
                if (!Terrain::IsGameSelectTerrainPosition(landing)) continue;
                int row, col;
                land->worldToCell(landing, row, col);
                if (!jumpTargetValid(true, GameMap->getPassable(row, col), mover->getPosition(), landing, mover->getJumpRange())) continue;
                intent.location = landing;
                intent.location.z = land->getTerrainElevation(landing);
                jump = true;
                break;
            }
        }
        const long result = applyPlayerIntent(*this, intent, capture, jump);
        if (result) ++rejected;
        else ++issued;
        mc2::fmt::print_err("[PLAYER_ORDER v1] time={:.2f} wid={} result={} long_range={} capture={} jump={}\n",
            scenarioTime, mover->getWatchID(), result, intent.longRange, capture, jump);
    }
    mc2::fmt::print_err("[MISSION_COMMANDER v1] producer=TechBrain time={:.2f} issued={} rejected={} retreating={} focus={} goal_target={} x={} y={}\n",
        scenarioTime, issued, rejected, retreating, focus, objectiveTarget ? objectiveTarget->getWatchID() : 0, location.x, location.y);
}


// This section also builds by itself in tests/unit/test_mission_planner.cpp.
#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace mission_bot {
constexpr int hz = 30;
constexpr float unlimited = 1e20f;
struct Point {
    float x = 0, y = 0;
    bool known() const { return std::isfinite(x) && std::isfinite(y) && x > -999000 && y > -999000 && (x || y); }
    float distance(Point b) const { return std::hypot(x - b.x, y - b.y); }
};
struct Leg {
    Point point;
    int objective = -1;
    char tag = 0;
    std::vector<long> ids;
    int arrived = -1;
    bool done = false, engaged = false;
};

// A's x,y[@ordinal[tag[part+...]]] grammar. Keep records remain constraints, never destinations.
// Parse the whole input or reject it. A malformed tail must not silently remove a protection.
template<class T> bool number(std::string_view& text, T& out) {
    const auto result = std::from_chars(text.data(), text.data() + text.size(), out);
    if (result.ec != std::errc{}) return false;
    text.remove_prefix(result.ptr - text.data());
    return true;
}
bool parseRoute(std::string_view text, std::vector<Leg>& route) {
    std::vector<Leg> parsed;
    while (!text.empty()) {
        auto part = text.substr(0, text.find(';'));
        text.remove_prefix(std::min(text.size(), part.size() + 1));
        Leg leg;
        if (!number(part, leg.point.x) || !part.starts_with(',')) return false;
        part.remove_prefix(1);
        if (!number(part, leg.point.y) || !std::isfinite(leg.point.x) || !std::isfinite(leg.point.y)) return false;
        if (!part.empty()) {
            if (!part.starts_with('@')) return false;
            part.remove_prefix(1);
            if (!number(part, leg.objective) || leg.objective < -1) return false;
        }
        if (!part.empty()) {
            leg.tag = part.front();
            if (std::string_view("ukbcepan").find(leg.tag) == std::string_view::npos) return false;
            part.remove_prefix(1);
            if (!part.empty() && leg.tag != 'n' && leg.tag != 'e' && leg.tag != 'p') return false;
            while (!part.empty()) {
                long id;
                if (!number(part, id) || id <= 0) return false;
                leg.ids.push_back(id);
                if (part.empty()) break;
                if (!part.starts_with('+') || part.size() == 1) return false;
                part.remove_prefix(1);
            }
        }
        parsed.push_back(std::move(leg));
    }
    route = std::move(parsed);
    return true;
}

struct Path {
    long pilot, row, col, step, global;
    float cost, remaining;
};
struct Progress {
    int idle = 0, lastSample = -1;
    int last = -1, attempts = 0, retry = 0;
    float distance = unlimited, health = unlimited;
    long owner = -1, kills = 0;
    std::set<std::tuple<long,long,long>> cells;
    struct Best { long global = -1, step = -1; float cost = unlimited, remaining = unlimited; };
    std::map<long, Best> paths;

    bool available(int tick) const { return attempts < 2 && tick >= retry; }
    bool alternate() const { return idle >= 20 * hz && idle < 35 * hz; }
    void evidence(int tick, float hp, long team, long defeated) {
        if (hp < health || owner != team || defeated > kills) {
            last = tick;
            idle = retry = attempts = 0;
        }
        health = hp;
        owner = team;
        kills = defeated;
    }
    // Only sample paths of pilots assigned to this target on the preceding decision.
    // A replan through the same two cells cannot restart the clock indefinitely.
    void sample(int tick, float range, const std::vector<Path>& movement) {
        if (!available(tick)) return;
        bool changed = range + 1 < distance;
        if (changed) distance = range;
        for (auto p : movement) {
            auto& best = paths[p.pilot];
            const bool fresh = cells.emplace(p.pilot, p.row, p.col).second;
            const bool advanced = p.global > best.global || (p.global == best.global && p.step > best.step);
            if (p.cost < best.cost || p.remaining < best.remaining || (fresh && advanced)) changed = true;
            best.cost = std::min(best.cost, p.cost);
            best.remaining = std::min(best.remaining, p.remaining);
            best.global = p.global;
            best.step = p.step;
        }
        if (last < 0 || changed || last == tick) {
            last = tick;
            idle = 0;
        } else if (lastSample >= 0) idle += tick - lastSample;
        lastSample = tick;
        if (idle >= 60 * hz) {
            ++attempts;
            retry = tick + 20 * hz;
            idle = 0;
            lastSample = last = -1;
        }
    }
};

enum class Action { Wait, Move, Attack, Capture, Extract, Guard, Draw };
struct Task {
    Action act = Action::Wait;
    int goal = -1;
    long target = 0; // stable part ID, or negative watch ID if there is no part
    Point point;
    bool urgent = false;
    int leg = -1;
};
struct Goal {
    bool open = true, ready = true, required = true;
    float seconds = unlimited;
};
struct Contact {
    Point point;
    bool defeated = false, owned = false, capturable = false, hostile = false;
    bool pilotGone = false, destroyed = false, building = false;
};
using Contacts = std::map<long, Contact>;
struct State {
    std::vector<Leg> route;
    std::map<long, Progress> work;
    std::set<long> beaten, captured;
    std::map<long, Point> blockedAt;
    Task extraction;
    std::set<long> pilots;
    std::map<int, Progress> navigation;
    int waypoint = -1;
    Task previous;
    bool previousBuilding = false;
    Point waypointPosition, scout;
    int scoutUntil = 0;
    std::vector<int> active;
    int tick = 0, next = 0;
    long focus = 0, capturer = 0;
    bool invalid = false, immune = false, skip = false, forced = false, soak = false, overrides = false;
    struct Seen { std::string name; float x, y; bool present; };
    std::map<long, Seen> listed;
    int fired = 0;
    bool removed = false;
    std::string spec;
    long kills = 0;

    // Re-scan suspended groups every decision. Unknown, waiting and currently uncapturable
    // members remain pending. Only a visible defeat, transfer or resolved goal retires work.
    Task replay(const std::vector<Goal>& goals, const Contacts& seen, Point from, bool pilotDefeat) {
        Task nextLeg;
        for (int i = 0; i < static_cast<int>(route.size()); ++i) {
            auto& leg = route[i];
            if (leg.done || leg.tag == 'n') continue;
            const int id = leg.objective;
            if (id >= 0) {
                if (id >= static_cast<int>(goals.size())) { invalid = true; continue; }
                if (!goals[id].open) { leg.done = true; continue; }
                if (!goals[id].ready) continue;
            }
            Task task{Action::Move, id, 0, leg.point, false, i};
            const bool building = leg.tag == 'b' || leg.tag == 'c';
            const bool capture = leg.tag == 'c' || leg.tag == 'p';
            if (building || leg.tag == 'e' || leg.tag == 'p') {
                if (leg.ids.empty() && leg.point.known()) {
                    float best = building ? 32.f : 400.f;
                    for (const auto& [key, c] : seen) {
                        const float d = c.point.distance(leg.point);
                        if (d > best || (building != c.building)) continue;
                        if (building) { leg.ids = {key}; best = d; }
                        else if (c.hostile) leg.ids.push_back(key);
                    }
                }
                bool complete = !leg.ids.empty(), unknown = leg.ids.empty();
                float best = unlimited;
                for (long key : leg.ids) {
                    auto it = seen.find(key);
                    if (it != seen.end()) {
                        const auto& c = it->second;
                        if (c.destroyed || (!building && (c.defeated || (pilotDefeat && c.pilotGone))))
                            beaten.insert(key);
                        if (c.owned) captured.insert(key);
                        else captured.erase(key);
                    }
                    if (capture ? captured.contains(key) : beaten.contains(key)) continue;
                    complete = false;
                    if (it == seen.end()) { unknown = true; continue; }
                    const auto& c = it->second;
                    if (!work[key].available(tick) || c.destroyed ||
                        (capture ? !c.capturable : !c.hostile || c.defeated)) continue;
                    const float distance = from.distance(c.point);
                    const bool closer = distance < best || (distance == best && key < task.target);
                    if (key == focus || (closer && (!focus || task.target != focus))) {
                        task.act = capture ? Action::Capture : Action::Attack;
                        task.point = c.point;
                        task.target = key;
                        best = distance;
                    }
                }
                if (complete) { leg.done = true; continue; }
                if (task.target) leg.engaged = true;
                if (!task.target && (leg.engaged || !unknown || leg.arrived >= 0)) continue;
            } else if (leg.tag == 'a') {
                task.act = Action::Extract; // held until the script confirms
            }
            if (!task.point.known()) continue;
            if (task.act == Action::Move && nextLeg.act == Action::Wait) {
                if (from.distance(task.point) < 60) {
                    if (leg.arrived < 0) leg.arrived = tick;
                    if (building || leg.tag == 'e' || leg.tag == 'p') continue;
                    int dwell = leg.tag == 'u' ? 30 : leg.tag == 'k' ? 90 : 0;
                    if (tick - leg.arrived >= dwell * hz) { leg.done = true; continue; }
                } else leg.arrived = -1;
            }
            if (!task.target && task.act == Action::Move && !navigation[i].available(tick)) continue;
            if (nextLeg.act == Action::Wait) nextLeg = task;
        }
        return nextLeg;
    }
};

Task choose(const std::vector<Goal>& goals, const std::vector<Task>& tasks, Point from, float speed) {
    Task pick;
    auto rank = [&](const Task& task) {
        const Goal goal = task.goal < 0 ? Goal{} : goals[task.goal];
        const float travel = task.point.distance(from) / std::max(speed, 1.f);
        const int priority = task.urgent ? 0 : goal.required ? 1 : 2;
        return std::tuple(priority, goal.seconds - travel, task.leg < 0, task.act != Action::Extract,
            task.act == Action::Guard, travel, task.goal, task.target);
    };
    const bool primaryPending = std::ranges::any_of(goals, [](Goal g) { return g.required && g.open && g.ready; });
    for (const auto& task : tasks) {
        if (!task.point.known() || task.act == Action::Wait) continue;
        if (task.goal >= 0 && (!goals[task.goal].open || !goals[task.goal].ready)) continue;
        if (task.goal >= 0 && !goals[task.goal].required) {
            const float travel = task.point.distance(from) / std::max(speed, 1.f);
            if (primaryPending || travel >= goals[task.goal].seconds) continue;
        }
        if (pick.act == Action::Wait || rank(task) < rank(pick)) pick = task;
    }
    return pick;
}

enum class Role { Extract, Guard, Capture, Cover, Follow };
Role role(Action act, bool guard, bool capture) {
    if (act == Action::Extract) return Role::Extract;
    if (guard) return Role::Guard;
    if (act != Action::Capture) return Role::Follow;
    return capture ? Role::Capture : Role::Cover;
}
long selectCapturer(long previous, const std::map<long, float>& available) {
    if (available.contains(previous)) return previous;
    long best = 0;
    for (const auto& [key, distance] : available)
        if (!best || distance < available.at(best)) best = key;
    return best;
}
bool unsafe(Point target, Point site, float radius, bool mandatory) {
    return mandatory && radius > 0 && site.distance(target) <= radius;
}
Task selectTask(State& bot, const std::vector<Goal>& goals, const std::vector<Task>& tasks, Point from, float speed) {
    // Once a survivor move starts, keep even service vehicles committed through quiet
    // frames until the owning goal reports a result. An area with no ordinal is terminal.
    auto task = choose(goals, tasks, from, speed);
    const int id = bot.extraction.goal;
    if (bot.extraction.act == Action::Extract &&
        (id < 0 || (id < static_cast<int>(goals.size()) && goals[id].open))) return bot.extraction;
    bot.extraction = task.act == Action::Extract ? task : Task{};
    return task;
}
int waypointFor(const Task& task, int routeSize) {
    if (task.act != Action::Move || task.target) return -1;
    return task.leg >= 0 ? task.leg : task.goal >= 0 ? routeSize + task.goal : -1;
}
struct Proof {
    bool win, timeout, error, assisted;
    int required, passed;
    bool inconsistent() const { return win && required != passed; }
    bool eligible() const { return win && !timeout && !error && !assisted && required > 0 && !inconsistent(); }
    bool fair(bool harnessPassed) const { return harnessPassed && eligible(); }
};
} // namespace mission_bot

#ifndef MC2_PLANNER_STANDALONE
#include "mission_internal.h"
#include "../GameOS/gameos/diagnostic_trace.h"
// Dev mission test: reports cached objective states and submits normal player orders.
#include "player_unit_intent.h"
#include "brain_special_dispatch.h"
#include "unit_stance.h"
#include "brain_execution_policy.h"
#include "content_error.h"
#include "Gates/gate_row.h"
#include "cursor_selection_policy.h"
#include "objective_script_bridge.h"
#include "net/runtime.h"
#include <map>
#include "turret.h"
#include "Gates/own/MC2_MP_WATCH_HOOK.h"
#include "mp_watch_hook.h"
#include "../GameOS/gameos/gos_smoke.h"

extern float worldUnitsPerMeter;
namespace {
using namespace mission_bot;

Point xy(glm::vec3 point) { return {point.x, point.y}; }
glm::vec3 world(Point p) { return {p.x, p.y, 0}; }
long keyOf(GameObjectPtr object) {
    return object->getPartId() > 0 ? object->getPartId() : -static_cast<long>(object->getWatchID());
}
bool controllable(MoverPtr unit) {
    return unit && unit->getTeam() == Team::home && unit->getCommanderId() == Commander::home->getId()
        && unit->getExists() && unit->getAwake() && unit->isOnGUI() && unit->isSelectable()
        && !unit->isDisabled() && !unit->isDestroyed() && unit->getPilot() && unit->getPilot()->alive() && unit->getPilot()->active();
}
bool visible(MoverPtr mover) {
    return mover && mover->getExists() && (mover->getAwake() || mover->isDisabled() || mover->isDestroyed())
        && (mover->getTeam() == Team::home
        || (mover->getContactInfo() && mover->getContactStatus(Team::home->getId(), true) != CONTACT_NONE)
        || Team::home->teamLineOfSight(mover->getPosition(), 0.f));
}
float healthOf(GameObjectPtr object) {
    if (!object->isMover()) return -object->getDamage();
    auto* mover = static_cast<Mover*>(object);
    float hp = 0;
    for (int i = 0; i < mover->numArmorLocations; ++i) hp += mover->armor[i].curArmor;
    for (int i = 0; i < mover->numBodyLocations; ++i) hp += mover->body[i].curInternalStructure;
    return hp;
}

bool otherOverrides() {
    // Fail closed on unreviewed options. Never log option values.
    constexpr std::string_view allowed[] = {
        "MC2_PLAY_MISSION", "MC2_PLAY_MISSION_SECONDS", "MC2_PLAY_MISSION_GOTO",
        "MC2_PLAY_MISSION_INVULNERABLE", "MC2_PLAY_MISSION_SKIP_CINEMATICS",
        "MC2_BOOT_TO_MISSION", "MC2_ACTIVE_MOD", "MC2_HEADLESS_PRESENT", "MC2_WINDOWED",
        "MC2_WINDOW_OFFSCREEN", "MC2_SMOKE_MODE", "MC2_SMOKE_ACTIVE", "MC2_SMOKE_FIXED_TIMESTEP",
        "MC2_SMOKE_SEED", "MC2_RNG_SEED", "MC2_DIAG_TAGS", "MC2_SIM_SPEED", "MC2_NO_ACTIVATE",
        "MC2_NO_CURSOR_GRAB", "MC2_NO_LAUNCHER", "MC2_LOG", "MC2_DIAGNOSTIC_TRACE_FILE"
    };
    for (std::size_t i = 0; i < mc2::gate::tableSize(); ++i) {
        const auto& row = mc2::gate::tableData()[i];
        if (std::ranges::find(allowed, row.name) != std::end(allowed)) continue;
        if (auto state = mc2::gate::boolState(row.name); state && (state->set ||
            (row.rule == mc2::gate::Rule::Presence && state->on))) return true;
    }
    return false;
}

struct Site { Point point; int goal; long key; bool mandatory, guard; };
float blastRange(GameObjectPtr enemy) {
    if (enemy->getObjectClass() == GROUNDVEHICLE) {
        auto* type = static_cast<GroundVehicleType*>(enemy->getObjectType());
        return type->explDmg > 0 ? type->explRad * worldUnitsPerMeter : 0;
    }
    if (enemy->getObjectClass() == BATTLEMECH) {
        auto* type = static_cast<BattleMechType*>(enemy->getObjectType());
        return type->explDmg > 0 ? type->explRad * worldUnitsPerMeter : 0;
    }
    return 0;
}
long applyPlayerIntent(Mission& mission, const mc2::player::UnitIntent& intent, long captureTarget, bool stop, int& proposed, bool& reused) {
    auto* object = ObjectManager->getByWatchID(intent.unitWatchId);
    if (!object || !object->isMover()) return 1;
    auto* mover = static_cast<Mover*>(object);
    const bool cancelSupport = mover->refitBuddyWID || mover->recoverBuddyWID;
    const bool powerUp = object->getStatus() == OBJECT_STATUS_SHUTDOWN;
    TacticalOrder order;
    order.init(ORDER_ORIGIN_PLAYER, (stop || cancelSupport) ? TACTICAL_ORDER_STOP
        : powerUp ? TACTICAL_ORDER_POWERUP : captureTarget ? TACTICAL_ORDER_CAPTURE
        : intent.goal == mc2::player::Goal::Attack ? TACTICAL_ORDER_ATTACK_OBJECT
        : intent.goal == mc2::player::Goal::Repair ? TACTICAL_ORDER_REFIT
        : intent.goal == mc2::player::Goal::Recover ? TACTICAL_ORDER_RECOVER
        : TACTICAL_ORDER_MOVETO_POINT);
    proposed = static_cast<int>(order.code);
    if (stop || cancelSupport || powerUp) {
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
        if (MoverGroup::calcMoveGoals(intent.location, 1, &location) != 1) return 1;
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
                if (oldRow == newRow && oldCol == newCol) { reused = true; return 0; }
            }
        } else if (current->targetWID == order.targetWID && (order.code != TACTICAL_ORDER_ATTACK_OBJECT
            || (current->attackParams.method == order.attackParams.method
                && current->attackParams.range == order.attackParams.range
                && current->attackParams.pursue == order.attackParams.pursue))) {
            reused = true;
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
}

#ifdef MC2_SCRIPTED_MOVES_FIXTURE
bool CObjective::CompleteForMissionTest() {
    if (!IsActive() || m_resolved)
        return false;
    ResolveSuccess();
    return true;
}
#endif

namespace {
// MC2_MP_WATCH_HOOK="<slot>:point|attack[:<tick>[:<part>]]": test only, acts in the one game whose net slot matches. point = ask for the
// watch number of a building or turret (what the mouse does); attack = order an attack on it with the click's own calls. Both games print
// the next free watch number at the hook step and 60 steps later (they must match; prints need MC2_DIAG_TAGS=MP_WATCH_HOOK, the acts do
// not). A hook that cannot act stops the match: never a quiet pass (spec and per-match state: mp_watch_hook.h). The acting game prints an
// "acted" receipt (admitted orders only); the pair runners fail a run without it, without the echo in both games, or with a refused order
// after the hook step (run_mp_loopback_proof.hook_receipt_errors).
void mpWatchHook() {
    const std::string text = mc2::gate::str<"MC2_MP_WATCH_HOOK">();
    static mc2::mp_watch_hook::State state;
    if (text.empty() || !mc2::net::active() || !Team::home || !ObjectManager) return;
    state.observe(mc2::net::nextTick());
    if (state.done) {
        if (state.echoTick && mc2::net::nextTick() >= state.echoTick) {
            if (mc2_diag::tagRequested("MP_WATCH_HOOK")) mc2::fmt::print_err("[MP_WATCH_HOOK v1] local={} tick={} next_wid={}\n", mc2::net::localSlot(), static_cast<unsigned long long>(mc2::net::nextTick()),
                static_cast<unsigned long>(ObjectManager->nextWatchID));
            state.echoTick = 0;
        }
        return;
    }
    // A spec that could never act (bad text, a slot not in the match, a step past --ticks) stops the match in both games.
    const std::uint64_t tickBudget = SmokeMode::fixedTimestepEnabled() ? static_cast<std::uint64_t>(std::max(SmokeMode::state().tickBudget, 0)) : 0;
    mc2::mp_watch_hook::Spec spec;
    if (const std::string_view why = mc2::mp_watch_hook::parse(text, tickBudget, spec); !why.empty()) mc2::net::stop("MC2_MP_WATCH_HOOK: " + std::string(why));
    const unsigned slot = spec.slot;
    const long wantPart = spec.part;   // take this part even when it already has a number (the fixed run repeats the red pick)
    const std::string_view mode = spec.attack ? "attack" : "point";
    if (spec.tick > mc2::net::nextTick()) return;
    state.done = true;
    state.echoTick = mc2::net::nextTick() + mc2::mp_watch_hook::kEchoTicks;
    long unnumbered = 0;
    GameObjectPtr pick = nullptr;
    auto scan = [&](GameObjectPtr o) {
        if (o && wantPart && o->getPartId() == wantPart) pick = o;
        if (!o || !o->getExists() || o->isDestroyed() || o->getWatchID(false)) return;
        ++unnumbered;
        if (!pick && !wantPart && o->getTeamId() != Team::home->getId() && !Team::home->isFriendly(o->getTeam())) pick = o;
    };
    for (long i = 0; i < ObjectManager->numTurrets; ++i) scan(static_cast<GameObjectPtr>(ObjectManager->turrets[i]));
    for (long i = 0; i < ObjectManager->numBuildings; ++i) scan(static_cast<GameObjectPtr>(ObjectManager->buildings[i]));
    const bool acts = slot == mc2::net::localSlot();
    if (mc2_diag::tagRequested("MP_WATCH_HOOK")) mc2::fmt::print_err("[MP_WATCH_HOOK v1] slot={} local={} mode={} tick={} unnumbered={} pick={} next_wid={}\n", slot, mc2::net::localSlot(), mode,
        static_cast<unsigned long long>(mc2::net::nextTick()), unnumbered, pick ? static_cast<long>(pick->getPartId()) : -1L,
        static_cast<unsigned long>(ObjectManager->nextWatchID));
    if (!acts) return;
    if (!pick) mc2::net::stop("MC2_MP_WATCH_HOOK: no target");
    const long wid = static_cast<long>(pick->getWatchID());   // the mouse's own call: assigns a number when the object has none
    if (!spec.attack) {
        if (mc2_diag::tagRequested("MP_WATCH_HOOK")) mc2::fmt::print_err("[MP_WATCH_HOOK v1] point part={} wid={} next_wid={}\n", static_cast<long>(pick->getPartId()), wid,
            static_cast<unsigned long>(ObjectManager->nextWatchID));
        if (mc2_diag::tagRequested("MP_WATCH_HOOK")) mc2::fmt::print_err("[MP_WATCH_HOOK v1] acted slot={} mode=point orders=0\n", slot);
        return;
    }
    TacticalOrder order;
    order.init(ORDER_ORIGIN_PLAYER, TACTICAL_ORDER_ATTACK_OBJECT);
    order.targetWID = wid;
    order.attackParams.type = ATTACK_TO_DESTROY;
    order.attackParams.method = ATTACKMETHOD_RANGED;
    order.attackParams.range = FIRERANGE_OPTIMAL;
    order.attackParams.pursue = true;
    order.moveParams.wayPath.mode[0] = TRAVEL_MODE_FAST;
    long ordered = 0;
    for (long i = 0; i < ObjectManager->numMechs; ++i) {
        BattleMech* mech = ObjectManager->getMech(i);
        if (!mech || mech->getTeamId() != Team::home->getId() || mech->getCommanderId() != 0 || mech->isDestroyed() ||
            !mc2::net::selectable(mech->getWatchID(false))) continue;
        order.attackParams.range = static_cast<FireRangeType>(mech->attackRange);
        order.pack(nullptr, nullptr);
        if (mech->handleTacticalOrder(order)) continue;   // refused at the order queue: not an order the hook gave
        ++ordered;
        if (mc2_diag::tagRequested("MP_WATCH_HOOK")) mc2::fmt::print_err("[MP_WATCH_HOOK v1] attack part={} target_part={} twid={}\n", static_cast<long>(mech->getPartId()),
            static_cast<long>(pick->getPartId()), static_cast<long>(order.targetWID));
    }
    if (!ordered) mc2::net::stop("MC2_MP_WATCH_HOOK: no unit to order");
    if (mc2_diag::tagRequested("MP_WATCH_HOOK")) mc2::fmt::print_err("[MP_WATCH_HOOK v1] acted slot={} mode=attack orders={}\n", slot, ordered);
}
}

void Mission::updateMissionTest(bool report) {
    mpWatchHook();
    if (!mc2::gate::get<"MC2_PLAY_MISSION">() || MPlayer || mc2::net::active() || !Team::home || !Commander::home) return;
    auto& test = missionTest;
    if (test.finished) return;
    if (!test.planner) {
        test.planner = std::make_shared<State>();
        auto& state = *test.planner;
        state.spec = mc2::gate::str<"MC2_PLAY_MISSION_GOTO">();
        state.overrides = otherOverrides();
        if (!state.spec.contains(':') && state.spec != "stancemenu")
            state.invalid = !parseRoute(state.spec, state.route);
    }
    auto& bot = *test.planner;
    const auto& gotoSpec = bot.spec;
    bot.immune |= Team::noPain[Team::home->getId()] || mc2::gate::get<"MC2_PLAY_MISSION_INVULNERABLE">();
    bot.skip |= mc2::gate::get<"MC2_PLAY_MISSION_SKIP_CINEMATICS">();
    bot.forced |= gotoSpec.starts_with("complete:") || forcedTerminationResult != mis_PLAYING
        || mc2::gate::get<"MC2_SOAK_AUTOWIN">();
    bot.soak |= mc2::gate::get<"MC2_SOAK_KILL_ENEMY">() || mc2::gate::get<"MC2_SOAK_SALVAGE_TRADEMOVER">()
        || mc2::gate::get<"MC2_SOAK_PILOT_PROMOTE">() || mc2::gate::get<"MC2_FIXTURE_ORDER_LIVENESS">();
    if (!report) {
        if (mc2::gate::get<"MC2_PLAY_MISSION_INVULNERABLE">())
            Team::noPain[Team::home->getId()] = true;
        if (mc2::gate::get<"MC2_PLAY_MISSION_SKIP_CINEMATICS">() && eye && eye->inMovieMode)
            eye->forceMovieToEnd();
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
            auto& removed = bot.removed;
            const std::string rest = gotoSpec.substr(7);
            const auto colon = rest.rfind(':');
            const std::string want = rest.substr(0, colon);
            const float at = colon == std::string::npos ? 0.0f : static_cast<float>(std::atof(rest.c_str() + colon + 1));
            // Every mover is listed once, the first time it exists (a scripted unit may only appear mid-mission).
            // A mover that leaves the list (the game's own despawn, or this hook) is logged with its last position.
            const bool log = mc2_diag::tagRequested("MISSION_REMOVE");
            auto& listed = bot.listed;
            for (auto& [wid, seen] : listed) seen.present = false;
            for (long i = 0; log && i < ObjectManager->getNumMovers(); ++i)
                if (auto* m = ObjectManager->getMover(i); m && m->getExists()) {
                    const long wid = static_cast<long>(m->getWatchID());
                    const bool fresh = !listed.contains(wid);
                    auto& seen = listed[wid];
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
            auto& fired = bot.fired;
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
        return;
    }

    const int tick = bot.tick++;
    bool changed = false, previous = true, allPrevious = true;
    int id = 0, passed = 0, failed = 0, pending = 0, required = 0, completed = 0, requiredFailed = 0;
    std::vector<Goal> goals;
    std::vector<CObjective*> objectives;
    for (auto* objective : Team::home->objectives) {
        const int state = objective->ReportedStatus();
        const bool active = objective->IsActive(), primary = objective->Priority() == 1;
        const bool hidden = objective->IsHiddenTrigger();
        if (id == static_cast<int>(test.objectives.size())) {
            test.objectives.push_back(-1);
            bot.active.push_back(-1);
        }
        if (test.objectives[id] != state || bot.active[id] != active) {
            changed = true;
            bot.navigation.erase(static_cast<int>(bot.route.size()) + id);
            if (state == OS_UNDETERMINED && test.objectives[id] > 0)
                for (auto& leg : bot.route)
                    if (leg.objective == id) { leg.done = leg.engaged = false; leg.arrived = -1; }
            mc2::fmt::print_err("[MISSION_OBJECTIVES v1] id={} text_key={} state={} primary={} hidden={} x={} y={} active={} tick={}\n",
                id, objective->TitleUseResourceString() ? std::to_string(objective->TitleResourceStringID()) : std::format("fit:{}", id),
                missionTestStatus(state), primary, hidden, active && !hidden ? objective->MarkerX() : 0,
                active && !hidden ? objective->MarkerY() : 0, active, tick);
            test.objectives[id] = state;
            bot.active[id] = active;
        }
        const bool ready = active && !hidden && (!objective->PreviousPrimaryObjectiveMustBeComplete() || previous)
            && (!objective->AllPreviousPrimaryObjectivesMustBeComplete() || allPrevious);
        if (active && primary) {
            previous = state == OS_SUCCESSFUL;
            allPrevious &= previous;
        }
        if (!hidden) {
            passed += state == OS_SUCCESSFUL;
            failed += state == OS_FAILED;
            pending += state == OS_UNDETERMINED;
            if (primary) {
                ++required;
                completed += state == OS_SUCCESSFUL;
                requiredFailed += state == OS_FAILED;
            }
        }
        Goal goal{state == OS_UNDETERMINED, ready, primary};
        if (ready && goal.open) {
            if (!primary && m_timeLimit > 0) goal.seconds = m_timeLimit - static_cast<float>(actualTime);
            for (auto* condition : objective->m_failureConditionList)
                if (auto* timer = dynamic_cast<CElapsedMissionTime*>(condition))
                    goal.seconds = std::min(goal.seconds, timer->deadlineForMissionTest() - static_cast<float>(actualTime));
        }
        goals.push_back(goal);
        objectives.push_back(objective);
        ++id;
    }

    for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
        auto* mover = ObjectManager->getMover(i);
        if (!visible(mover) || !mover->getTeam() || Team::home->isFriendly(mover->getTeam())) continue;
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
        const float health = healthOf(mover);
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
    // Headless runs have no results UI. Read the engine's decision on the
    // first countdown tick, before the next mission script can overwrite it.
    const auto result = SmokeMode::state().headless && scenarioResult == mis_PLAYING ? getStatus() : scenarioResult;
    const bool ended = result != mis_PLAYING || terminationResult == 9999;
    if (ended || timeout) {
        const bool won = result == mis_PLAYER_WIN_BIG || result == mis_PLAYER_WIN_SMALL;
        int losses = 0, survivors = 0;
        for (long i = 0; i < Team::home->getRosterSize(); ++i) {
            auto* unit = Team::home->getMover(i);
            if (!unit || unit->getCommanderId() != Commander::home->getId()) continue;
            if (!unit->getExists() || unit->isDisabled() || unit->isDestroyed()) ++losses;
            else ++survivors;
        }
        printBattleResult(scenarioTime, static_cast<int>(result));
        mc2::fmt::print_err("[MISSION_VERDICT v1] verdict={} passed={} failed={} pending={} time={:.2f} enemies={} reacted={} disabled_or_dead={} damaged={} destroyed={} losses={} survivors={}\n",
            won ? "PASS" : timeout ? "TIMEOUT" : "FAIL", passed, failed, pending, scenarioTime, test.enemies.size(),
            std::ranges::count(test.enemies, true, &MissionTestState::Enemy::moved),
            std::ranges::count(test.enemies, true, &MissionTestState::Enemy::dead),
            std::ranges::count(test.enemies, true, &MissionTestState::Enemy::damaged),
            std::ranges::count(test.enemies, true, &MissionTestState::Enemy::destroyed), losses, survivors);
        using mc2::content::Kind;
        std::size_t errors = bot.invalid;
        for (auto kind : {Kind::Texture, Kind::Shape, Kind::ObjectType, Kind::WeaponAmmo,
                          Kind::MoveType, Kind::Sound, Kind::MissionData})
            errors += mc2::content::count(kind);
        bot.overrides |= otherOverrides();
        const Proof proof{won, timeout, errors != 0,
            bot.immune || bot.skip || bot.forced || bot.soak || bot.overrides || !gotoSpec.empty(), required, completed};
        // A process cannot certify its own exit or the wrapper verdict. The offline check
        // joins this receipt to the wrapper's final PASS and rejects missing evidence.
        mc2::fmt::print_err("[MISSION_AUDIT v1] engine={} result={} termination={} timeout={} errors={} assisted={} invulnerable={} forced={} skip={} soak={} diagnostic={} overrides={} required={} passed={} failed={} optional_passed={} optional_failed={} optional_pending={} inconsistent={} seed={} tick={} eligible={} harness={} fair={}\n",
            won ? "WIN" : ended ? "LOSS_OR_ABORT" : "TIMEOUT", result, terminationResult, timeout, errors,
            proof.assisted, bot.immune, bot.forced, bot.skip, bot.soak, !gotoSpec.empty(), bot.overrides,
            required, completed, requiredFailed, passed - completed, failed - requiredFailed,
            pending - required + completed + requiredFailed, proof.inconsistent(), SmokeMode::state().seed, tick,
            proof.eligible(), errors ? "ERROR" : "PENDING", proof.eligible() ? "PENDING" : "NO");
        test.finished = true;
        return;
    }
    if (terminationCounterStarted || !eye || eye->inMovieMode || !land || bot.invalid) return;
    if (!changed && tick < bot.next) return;
    bot.next = tick + hz;
    // Stable four-unit squads survive casualties; support units follow the nearest squad.
    std::vector<MoverPtr> units;
    bool hasRepair = false, needsRepair = false;
    for (long i = 0; i < Team::home->getRosterSize(); ++i) {
        auto* mover = Team::home->getMover(i);
        if (!controllable(mover)) continue;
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
    if (units.empty()) return;
    std::ranges::sort(units, {}, [](MoverPtr unit) { return keyOf(unit); });
    Point centre{};
    float speed = 1;
    for (auto* unit : units) {
        centre.x += unit->getPosition().x;
        centre.y += unit->getPosition().y;
        speed = std::max(speed, unit->calcMaxSpeed() * worldUnitsPerMeter);
    }
    centre.x /= units.size();
    centre.y /= units.size();

    Contacts seen;
    std::map<long, GameObjectPtr> objects;
    const auto observe = [&](GameObjectPtr object) {
        const long key = keyOf(object);
        objects[key] = object;
        const bool dead = object->isDestroyed(), ours = object->getTeam() == Team::home;
        const bool pilotGone = object->getObjectClass() == BATTLEMECH && (!object->getPilot() || !object->getPilot()->alive() || object->getPilot()->hasEjected());
        const bool hostile = object->getTeam() && Team::home->isEnemy(object->getTeam());
        seen[key] = {xy(object->getPosition()), dead || object->isDisabled(), ours,
            !dead && !ours && object->isCaptureable(Team::home->getId()), hostile, pilotGone, dead, !object->isMover()};
        if (hostile && seen[key].defeated && bot.beaten.insert(key).second) ++bot.kills;
    };
    for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
        auto* unit = ObjectManager->getMover(i);
        if (visible(unit)) observe(unit);
    }
    // Only the assisted batch can approach an undisclosed subject of an active objective.
    const bool assistedBatch = gotoSpec.empty() && mc2::gate::get<"MC2_PLAY_MISSION_INVULNERABLE">();
    auto buildingAt = [&](Point point, bool captureSite = false) -> long {
        if (!point.known()) return 0;
        long key = 0;
        float best = 32;
        for (long i = 0; i < ObjectManager->getNumBuildings(); ++i) {
            auto* building = ObjectManager->getBuilding(i);
            if (!building || !building->getExists()) continue;
            const float d = point.distance(xy(building->getPosition()));
            if (d > best || (!(captureSite && assistedBatch) && building->getTeam() != Team::home &&
                !Team::home->teamLineOfSight(building->getLOSPosition(), building->getAppearRadius()))) continue;
            observe(building);
            key = keyOf(building);
            best = d;
        }
        return key;
    };
    std::vector<Site> sites;
    std::set<long> noFire;
    std::vector<Task> tasks;
    auto protect = [&](int goal, long key, Point point, bool guard) {
        if (key) noFire.insert(key);
        const bool mandatory = goal < 0 || goals[goal].required;
        if (point.known()) sites.push_back({point, goal, key, mandatory, guard});
    };
    for (const auto& leg : bot.route) {
        const int g = leg.objective;
        if (g >= static_cast<int>(goals.size())) { bot.invalid = true; continue; }
        if (g >= 0 && (!goals[g].open || !goals[g].ready)) continue;
        if (leg.tag == 'b' || leg.tag == 'c' || (leg.tag == 'n' && leg.ids.empty())) {
            const long key = buildingAt(leg.point);
            if (leg.tag != 'b') protect(g, key, leg.point, leg.tag == 'n' || (key && seen.at(key).owned));
        }
        if (leg.tag == 'n' || leg.tag == 'p')
            for (auto key : leg.ids)
                protect(g, key, seen.contains(key) ? seen.at(key).point : Point{}, leg.tag == 'n');
    }
    if (bot.focus && !seen.contains(bot.focus) && bot.previousBuilding) buildingAt(bot.previous.point);
    for (auto& [key, progress] : bot.work) {
        if (!seen.contains(key)) continue;
        auto* object = objects.at(key);
        if (bot.blockedAt.contains(key) && bot.blockedAt.at(key).distance(seen.at(key).point) > 60) {
            progress = {};
            bot.blockedAt.erase(key);
        }
        progress.evidence(tick, healthOf(object), object->getTeamId(), bot.kills);
    }
    if (bot.waypoint >= 0 || (bot.focus && objects.contains(bot.focus))) {
        auto& progress = bot.focus ? bot.work[bot.focus] : bot.navigation[bot.waypoint];
        const Point position = bot.focus ? seen.at(bot.focus).point : bot.waypointPosition;
        std::vector<Path> paths;
        float distance = unlimited;
        for (auto* unit : units) {
            if (!bot.pilots.contains(keyOf(unit))) continue;
            distance = std::min(distance, xy(unit->getPosition()).distance(position));
            auto* path = unit->getPilot()->getMovePath();
            if (!path || path->curStep < 0 || path->curStep >= path->numSteps) continue;
            int row, col;
            land->worldToCell(unit->getPosition(), row, col);
            paths.push_back({keyOf(unit), row, col, path->curStep, path->globalStep,
                static_cast<float>(path->cost), path->getDistanceToGoal(path->curStep)});
        }
        progress.sample(tick, distance, paths);
        if (bot.focus && progress.attempts >= 2) bot.blockedAt[bot.focus] = position;
        if (!progress.available(tick)) {
            const char* missing = bot.previous.act == Action::Capture ? "ownership_transfer" :
                bot.focus ? "target_defeat" : "waypoint_arrival";
            mc2::fmt::print_err("[PLAYER_BLOCKED] tick={} goal={} part={} leg={} attempts={} missing={} retry={}\n",
                tick, bot.previous.goal, bot.focus, bot.previous.leg, progress.attempts, missing,
                progress.attempts < 2 ? progress.retry : -1);
        }
    }
    if (bot.focus) bot.work[bot.focus].lastSample = -1;
    if (bot.waypoint >= 0) bot.navigation[bot.waypoint].lastSample = -1;
    bot.pilots.clear();

    // Follow a flag only to a currently disclosed producer. Never call CObjective::Status()
    // here: it resolves objectives and runs their actions.
    std::vector<mc2::player::FlagProducer> producers;
    for (unsigned i = 0; i < objectives.size(); ++i) {
        if (!goals[i].ready || !goals[i].open) continue;
        for (auto* action : objectives[i]->m_actionList)
            if (auto* flag = dynamic_cast<CSetBooleanFlag*>(action))
                producers.push_back({flag->FlagID(), flag->FlagValue(), true, i});
    }
    for (int g = 0; g < id; ++g) {
        if (!goals[g].ready || !goals[g].open) continue;
        auto* destination = objectives[g];
        std::vector<mc2::player::FlagRequirement> flags;
        for (auto* condition : destination->m_conditionList)
            if (auto* flag = dynamic_cast<CBooleanFlagIsSet*>(condition))
                flags.push_back({flag->Status() == OS_SUCCESSFUL, flag->FlagID(), flag->FlagValue()});
        if (auto index = mc2::player::flagProducer(flags, producers)) destination = objectives[*index];
        Point scout;
        auto subject = [&](CObjectiveCondition* condition) -> long {
            if (auto* specific = dynamic_cast<CSpecificUnitObjectiveCondition*>(condition)) {
                auto* object = ObjectManager->getByWatchID(specific->UnitWatchID());
                if (object && object->isMover() && visible(static_cast<Mover*>(object))) return keyOf(object);
            } else if (dynamic_cast<CSpecificStructureObjectiveCondition*>(condition)) {
                return buildingAt(xy(condition->GetObjectivePosition()), condition->Species() == CAPTURE_STRUCTURE);
            }
            return 0;
        };
        for (auto* condition : destination->m_failureConditionList) {
            if (condition->Species() != DESTROY_SPECIFIC_STRUCTURE && condition->Species() != DESTROY_SPECIFIC_ENEMY_UNIT) continue;
            if (auto key = subject(condition)) protect(g, key, seen.at(key).point, true);
        }
        const auto before = tasks.size();
        for (auto* condition : destination->m_conditionList) {
            const auto kind = condition->Species();
            if (condition->Status() == OS_SUCCESSFUL) continue;
            if (dynamic_cast<CAreaObjectiveCondition*>(condition)) {
                tasks.push_back({kind == MOVE_ANY_UNIT_TO_AREA ? Action::Move : Action::Extract,
                    g, 0, xy(condition->GetObjectivePosition())});
                continue;
            }
            if (kind == DESTROY_ALL_ENEMY_UNITS || kind == DESTROY_NUMBER_OF_ENEMY_UNITS
                || kind == DEAD_OR_FLED_ALL_ENEMY_UNITS || kind == DEAD_OR_FLED_NUMBER_OF_ENEMY_UNITS
                || kind == CAPTURE_OR_DESTROY_ALL_ENEMY_UNITS || kind == CAPTURE_OR_DESTROY_NUMBER_OF_ENEMY_UNITS) {
                for (auto& [key, c] : seen)
                    if (!c.building && c.hostile && !c.defeated && bot.work[key].available(tick))
                        tasks.push_back({Action::Attack, g, key, c.point});
                continue;
            }
            const long key = subject(condition);
            if (!key) {
                if (dynamic_cast<CSpecificStructureObjectiveCondition*>(condition))
                    tasks.push_back({Action::Move, g, 0, xy(condition->GetObjectivePosition())});
                else if (!scout.known() && assistedBatch) {
                    // Assisted runs can scout an unmarked objective. Attacks still require contact.
                    auto* specific = dynamic_cast<CSpecificUnitObjectiveCondition*>(condition);
                    auto* unit = specific ? ObjectManager->getByWatchID(specific->UnitWatchID()) : nullptr;
                    if (unit && unit->getExists()) scout = xy(unit->getPosition());
                }
                continue;
            }
            const auto& c = seen.at(key);
            if (kind == GUARD_SPECIFIC_UNIT || kind == GUARD_SPECIFIC_STRUCTURE) {
                protect(g, key, c.point, true);
                tasks.push_back({Action::Guard, g, key, c.point});
                continue;
            }
            const bool capture = kind == CAPTURE_UNIT || kind == CAPTURE_STRUCTURE ||
                ((kind == CAPTURE_OR_DESTROY_SPECIFIC_STRUCTURE || kind == CAPTURE_OR_DESTROY_SPECIFIC_ENEMY_UNIT)
                    && c.capturable);
            if (capture) protect(g, key, c.point, false);
            if (bot.work[key].available(tick) && !c.owned && !c.destroyed && (capture || !c.defeated))
                tasks.push_back({capture ? Action::Capture : Action::Attack, g, key, c.point});
        }
        if (before == tasks.size()) {
            Point marker{destination->MarkerX(), destination->MarkerY()};
            if (destination->DisplayMarker() && marker.known()) tasks.push_back({Action::Move, g, 0, marker});
            else if (scout.known()) tasks.push_back({Action::Move, g, 0, scout});
            else mc2::fmt::print_err("[PLAYER_BLOCKED] tick={} goal={} missing=visible_subject_or_marker\n", tick, g);
        }
    }
    const bool mw4 = std::string_view(getMissionName()).starts_with("mw4_");
    const auto replay = bot.replay(goals, seen, centre, mw4);
    if (replay.act != Action::Wait) tasks.push_back(replay);
    for (auto& leg : bot.route) {
        if (leg.done || (leg.tag != 'e' && leg.tag != 'p')) continue;
        if (leg.objective >= 0 && (leg.objective >= id || !goals[leg.objective].ready)) continue;
        for (long part : leg.ids) {
            if (bot.beaten.contains(part) || bot.captured.contains(part)) continue;
            const auto found = seen.find(part);
            const bool missing = found == seen.end();
            if (missing || (leg.tag == 'p' && !found->second.capturable))
                mc2::fmt::print_err("[PLAYER_BLOCKED] tick={} goal={} part={} missing={}\n",
                    tick, leg.objective, part, missing ? "visible_contact" : "capturable");
        }
    }
    auto legalAttack = [&](long key) {
        if (!seen.contains(key) || noFire.contains(key)) return false;
        const auto& c = seen.at(key);
        return c.hostile && !c.defeated && !c.capturable && objects.at(key)->isSelectable()
            && bot.work[key].available(tick);
    };
    auto danger = [&](long key) -> const Site* {
        const float radius = blastRange(objects.at(key));
        for (const auto& site : sites)
            if (unsafe(seen.at(key).point, site.point, radius, site.mandatory)) return &site;
        return nullptr;
    };
    const auto captureSafeTarget = [&](GameObjectPtr enemy) {
        return enemy && legalAttack(keyOf(enemy)) && !danger(keyOf(enemy));
    };
    for (const auto& site : sites) {
        if (!site.mandatory) continue;
        for (auto& [key, c] : seen) {
            if (c.building || !legalAttack(key)) continue;
            const auto range = std::max(200.f, static_cast<Mover*>(objects.at(key))->getMaxFireRange());
            if (c.point.distance(site.point) <= range * worldUnitsPerMeter)
                tasks.push_back({Action::Attack, site.goal, key, c.point, true});
        }
    }
    const int routeSize = static_cast<int>(bot.route.size());
    std::erase_if(tasks, [&](const Task& t) {
        const int waypoint = waypointFor(t, routeSize);
        return (t.act == Action::Attack && !legalAttack(t.target)) ||
            (waypoint >= 0 && !bot.navigation[waypoint].available(tick));
    });
    const bool attackDiagnostic = gotoSpec.starts_with("attack:");
    auto stance = mc2::stance::UnitStance::Default;
    if (attackDiagnostic) {
        tasks.clear();
        auto want = std::string_view(gotoSpec).substr(7);
        if (auto pos = want.rfind(':'); pos != std::string_view::npos) {
            const auto tail = want.substr(pos + 1);
            if (tail == "aggressive") stance = mc2::stance::UnitStance::Aggressive;
            if (tail == "defensive") stance = mc2::stance::UnitStance::Defensive;
            want = want.substr(0, pos);
        }
        for (auto& [key, object] : objects) {
            if (!object->isMover() || !legalAttack(key)) continue;
            if (std::to_string(object->getWatchID()) == want ||
                (object->getName() && std::string_view(object->getName()).contains(want))) {
                tasks.push_back({Action::Attack, -1, key, seen.at(key).point});
                break;
            }
        }
    }

    const auto passable = [](glm::vec3 point) {
        if (!Terrain::IsGameSelectTerrainPosition(point)) return false;
        int row, col;
        land->worldToCell(point, row, col);
        return GameMap->getPassable(row, col);
    };
    auto task = selectTask(bot, goals, tasks, centre, speed);
    // A disclosed primary with no contact or marker needs reconnaissance.
    // Hold a local destination between decisions. Never query a hidden subject.
    if (task.act == Action::Wait && gotoSpec.empty() && tasks.empty() &&
        std::ranges::any_of(goals, [](const Goal& g) { return g.open && g.ready && g.required; })) {
        if (tick >= bot.scoutUntil || centre.distance(bot.scout) < 100.f) {
            bot.scout = {};
            const float angle = std::atan2(-centre.y, -centre.x) + (tick / (30 * hz)) * 1.57f;
            for (int i = 0; i < 8; ++i) {
                const float a = angle + i * 0.785398f;
                Point p{centre.x + 1200.f * std::cos(a), centre.y + 1200.f * std::sin(a)};
                if (p.known() && passable(world(p))) { bot.scout = p; break; }
            }
            bot.scoutUntil = tick + 30 * hz;
        }
        if (bot.scout.known()) task = {Action::Move, -1, 0, bot.scout};
    } else bot.scoutUntil = 0;
    const bool extracting = task.act == Action::Extract;
    const bool captureObjective = task.act == Action::Capture;
    GameObjectPtr objectiveTarget = task.target ? objects.at(task.target) : nullptr;
    // Keep only movement produced by the current decision. If no position is known,
    // cancel the old pursuit through the same admission path, never walk to (0,0).
    auto location = world(task.point);
    bot.previous = task;
    bot.previousBuilding = objectiveTarget && !objectiveTarget->isMover();
    bot.waypoint = waypointFor(task, routeSize);
    bot.waypointPosition = task.point;
    if (bot.waypoint >= 0) {
        auto& progress = bot.navigation[bot.waypoint];
        progress.lastSample = tick;
        if (progress.alternate()) {
            // A passable cell can still have no long-range path. Try a different approach on retry.
            const glm::vec3 shifts[] = {{160, 0, 0}, {-160, 0, 0}, {0, 160, 0}, {0, -160, 0}};
            for (int i = 0; i < 4; ++i) {
                const auto candidate = location + shifts[progress.attempts ? 3 - i : i];
                if (passable(candidate)) { location = candidate; break; }
            }
        }
    }
    if (objectiveTarget && task.act != Action::Guard) {
        auto& progress = bot.work[task.target];
        progress.evidence(tick, healthOf(objectiveTarget), objectiveTarget->getTeamId(), bot.kills);
        progress.lastSample = tick;
        const auto* risk = captureObjective ? nullptr : danger(task.target);
        if (risk || progress.alternate()) {
            glm::vec3 direction = location - (risk ? world(risk->point) : world(centre));
            direction = glm::length(direction) > 1 ? glm::normalize(direction) : glm::vec3(1, 0, 0);
            const glm::vec3 side{-direction.y, direction.x, 0};
            const float sideSign = progress.attempts ? -1.f : 1.f;
            for (float offset : {sideSign, -sideSign, 0.f}) {
                const auto delta = risk ? direction * (blastRange(objectiveTarget) + 100.f * worldUnitsPerMeter)
                    + side * (offset * 100) : side * (offset * 300) - direction * 150.f;
                if (!passable(location + delta)) continue;
                location += delta;
                task.act = Action::Draw;
                break;
            }
            if (risk) task.act = Action::Draw;
        } else if (task.act == Action::Attack && objectiveTarget->isMover()) {
            // Short lead from a current contact, never a lookup of its scripted path.
            const auto lead = location + static_cast<Mover*>(objectiveTarget)->getVelocity() * 2.f;
            if (passable(lead)) location = lead;
        }
    }
    bot.focus = task.act == Action::Guard ? 0 : task.target;
    if (task.act != Action::Wait && !Terrain::IsGameSelectTerrainPosition(location)) task.act = Action::Wait;
    if (task.act != Action::Wait) location.z = land->getTerrainElevation(location);
    std::map<long, float> candidates;
    if (task.act == Action::Capture && !objectiveTarget->isDisabled() && objectiveTarget->isSelectable() &&
        objectiveTarget->isCaptureable(Team::home->getId())) {
        for (auto* unit : units) {
            if (unit->isRefit() || unit->isRecover() || unit->isGuardTower()) continue;
            if (mc2cursor::isGroundCapturer(unit->getObjectClass(), unit->getMoveType(),
                objective_script_bridge::missionIsScriptHeld()) && !objectiveTarget->getCaptureBlocker(unit))
                candidates.emplace(keyOf(unit), unit->distanceFrom(location));
        }
    }
    bot.capturer = selectCapturer(bot.capturer, candidates);
    std::map<long, Point> guards;
    if (!extracting) {
        for (const auto& site : sites) {
            if (!site.mandatory || !site.guard || guards.size() + 1 >= units.size()) continue;
            if (std::ranges::any_of(guards, [&](auto& pair) { return pair.second.distance(site.point) < 200; })) continue;
            MoverPtr nearest = nullptr;
            for (auto* unit : units) {
                if (keyOf(unit) == bot.capturer || guards.contains(keyOf(unit)) || unit->getMaxFireRange() <= 0 || unit->isGuardTower()) continue;
                if (!nearest || unit->distanceFrom(world(site.point)) < nearest->distanceFrom(world(site.point))) nearest = unit;
            }
            if (nearest) guards.emplace(keyOf(nearest), site.point);
        }
    }
    if (captureObjective && !bot.capturer)
        mc2::fmt::print_err("[PLAYER_BLOCKED] tick={} goal={} part={} missing=eligible_unblocked_capturer_or_capturable_target\n",
            tick, task.goal, task.target);
    const bool recoverCapture = captureObjective && objectiveTarget
        && objectiveTarget->getObjectClass() == BATTLEMECH
        && objectiveTarget->isDisabled() && !objectiveTarget->isDestroyed();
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
                if (score > best || (score == best && static_cast<long>(enemy->getWatchID()) < squad.targetWatchId)) { best = score; squad.targetWatchId = enemy->getWatchID(); }
            }
        }
        mc2::fmt::print_err("[PLAYER_SQUAD v1] time={:.2f} squad={} leader={} members={} focus={} x={:.1f} y={:.1f}\n",
            scenarioTime, i, squad.leaderWatchId, members[i], squad.targetWatchId, squad.rally.x, squad.rally.y);
    }
    if (!extracting && task.act != Action::Wait && task.act != Action::Draw && !attackDiagnostic && scenarioTime >= test.nextSupport) {
        auto* gui = MissionInterfaceManager::instance();
        auto position = units.front()->getPosition();
        float ownStrength = 0, enemyStrength = 0;
        for (auto* ally : units)
            if (!ally->isRefit() && !ally->isRecover() && ally->distanceFrom(position) < 600)
                ownStrength += std::max(1.0f, static_cast<float>(ally->getThreatRating()));
        for (const auto& contact : test.enemies) {
            auto* enemy = ObjectManager->getByWatchID(contact.wid);
            if (enemy && enemy->isMover() && visible(static_cast<Mover*>(enemy)) && enemy->getTeam() && !Team::home->isFriendly(enemy->getTeam())
                && enemy->getExists() && !enemy->isDisabled() && !enemy->isDestroyed()
                && enemy->distanceFrom(position) < 600 && Team::home->teamLineOfSight(enemy->getPosition(), 0.0f))
                enemyStrength += std::max(1.0f, static_cast<float>(enemy->getThreatRating()));
        }
        const bool outmatched = enemyStrength > ownStrength * 1.5f;
        const auto safe = [&](const glm::vec3& point, float radius) {
            for (const auto& contact : test.enemies) {
                auto* enemy = ObjectManager->getByWatchID(contact.wid);
                if (enemy && enemy->isMover() && visible(static_cast<Mover*>(enemy)) && enemy->getTeam() && !Team::home->isFriendly(enemy->getTeam())
                    && enemy->getExists() && !enemy->isDisabled() && !enemy->isDestroyed()
                    && Team::home->teamLineOfSight(enemy->getPosition(), 0.0f)
                    && enemy->distanceFrom(point) < radius) return false;
            }
            return true;
        };
        bool purchased = false;
        if (gui && needsRepair && !hasRepair && safe(position, 250))
            purchased = gui->requestPlayerSupport(ControlGui::REPAIR_VEHICLE, position);
        const bool lostUnit = std::ranges::any_of(test.squadMembers, [](long wid) {
            auto* unit = ObjectManager->getByWatchID(wid);
            return !unit || !unit->getExists() || unit->isDisabled() || unit->isDestroyed();
        });
        if (gui && !purchased && (lostUnit || recoverCapture)) {
            for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
                auto* wreck = ObjectManager->getMover(i);
                if (!visible(wreck) || (recoverCapture && wreck != objectiveTarget)) continue;
                if (!wreck || !wreck->getExists() || !wreck->isDisabled() || wreck->isDestroyed()
                    || wreck->getObjectClass() != BATTLEMECH || wreck->recoverBuddyWID
                    || !safe(wreck->getPosition(), 300)) continue;
                if (gui->requestPlayerSupport(ControlGui::RECOVERY_TEAM, wreck->getPosition(), wreck)) {
                    purchased = true;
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
    int issued = 0, rejected = 0;
    for (auto* mover : units) {
        using mc2::player::UnitIntent;
        using mc2::player::Posture;
        using IntentGoal = mc2::player::Goal;
        auto* pilot = mover->getPilot();
        const auto* current = pilot->getCurTacOrder();
        const long wid = static_cast<long>(mover->getWatchID());
        auto index = squadIndex(mover);
        const long key = keyOf(mover);
        const auto duty = role(task.act, guards.contains(key), key == bot.capturer);
        const bool guard = duty == Role::Guard;
        if (attackDiagnostic) mc2::stance::set(pilot->getIndex(), stance);
        bool stop = false;
        long capture = 0;
        UnitIntent intent{wid, IntentGoal::Move, location};
        if (duty == Role::Extract) {
            // Bypass service AND combat selection. applyPlayerIntent cancels an active
            // service pair and powers up through player orders before moving.
        } else if (guard) {
            intent.location = world(guards.at(key));
            for (const auto& [target, c] : seen) {
                if (!c.building && c.point.distance(guards.at(key)) <= mover->getMaxFireRange() * worldUnitsPerMeter
                    && mover->distanceFrom(world(c.point)) <= mover->getMaxFireRange() && captureSafeTarget(objects.at(target))) {
                    intent.goal = IntentGoal::Attack;
                    intent.targetWatchId = objects.at(target)->getWatchID();
                    break; // Advance posture keeps pursuit off
                }
            }
        } else if (task.act == Action::Wait) {
            stop = true;
        } else if (duty == Role::Capture) {
            capture = objectiveTarget->getWatchID();
        } else if (task.act == Action::Draw) {
            intent.posture = Posture::Retreat;
        } else if (duty == Role::Cover || task.act == Action::Guard) {
            auto* target = ObjectManager->getByWatchID(squads[index].targetWatchId);
            if (target && mover->getMaxFireRange() > 0 && captureSafeTarget(target)
                && mover->distanceFrom(target->getPosition()) <= mover->getMaxFireRange()) {
                intent.goal = IntentGoal::Attack;
                intent.targetWatchId = target->getWatchID();
            } else if (mover->distanceFrom(location) < 75) stop = true;
        } else if (task.act == Action::Attack && mover->getMaxFireRange() > 0) {
            if (mover->distanceFrom(objectiveTarget->getPosition()) <= mover->getMaxFireRange() || attackDiagnostic) {
                intent.goal = IntentGoal::Attack;
                intent.targetWatchId = objectiveTarget->getWatchID();
                intent.posture = Posture::Engage;
            }
        } else if (task.leg < 0 && !attackDiagnostic) {
            if (mover->refitBuddyWID || mover->recoverBuddyWID) continue;
            intent = producePlayerIntent(pilot, location, 0, squads[index], scenarioTime);
            if (intent.goal == IntentGoal::Move && intent.posture == Posture::Advance &&
                !mover->isRefit() && !mover->isRecover() && !mover->isGuardTower())
                intent.location = location; // Do not inherit the previous objective's waypoint.
            auto* target = ObjectManager->getByWatchID(intent.targetWatchId);
            if ((intent.goal == IntentGoal::Attack && !captureSafeTarget(target)) ||
                (intent.goal == IntentGoal::Recover && (!target || !target->isMover() ||
                    !visible(static_cast<Mover*>(target)) || noFire.contains(keyOf(target)))) ||
                (intent.goal == IntentGoal::Repair && (!target || !target->isMover() ||
                    !controllable(static_cast<Mover*>(target)))))
                intent = {wid, IntentGoal::Move, location};
        }
        if (mover->isJumping()) continue;
        if (intent.goal == IntentGoal::Move && !capture) {
            if (mover->isGuardTower() || !Terrain::IsGameSelectTerrainPosition(intent.location)) stop = true;
            if (!stop) intent.location.z = land->getTerrainElevation(intent.location);
        }
        if (stop && (!current || current->origin != ORDER_ORIGIN_PLAYER || current->code == TACTICAL_ORDER_STOP)) continue;
        if (task.leg == 0 && bot.route.size() == 1 && !bot.route.front().tag &&
            mc2_diag::tagRequested("MISSION_GOTO"))
            mc2::fmt::print_err("[MISSION_GOTO v1] mech={} from={:.0f},{:.0f} to={:.0f},{:.0f}\n",
                key, mover->getPosition().x, mover->getPosition().y, intent.location.x, intent.location.y);
        const int previousCode = current ? static_cast<int>(current->code) : -1;
        int proposed = -1;
        bool reused = false;
        const long result = applyPlayerIntent(*this, intent, capture, stop, proposed, reused);
        if (result) ++rejected;
        else {
            ++issued;
            if (!guard && !stop && (bot.focus || bot.waypoint >= 0) && (duty != Role::Cover || !bot.capturer)) bot.pilots.insert(key);
        }
        mc2::fmt::print_err("[PLAYER_ORDER v2] tick={} seed={} wid={} goal={} leg={} part={} target={} proposed={} accepted={} current={} refusal={} reused={} x={} y={}\n",
            tick, SmokeMode::state().seed, wid, task.goal, task.leg, task.target, capture ? capture : intent.targetWatchId,
            proposed, result ? -1 : proposed, previousCode, result, reused, intent.location.x, intent.location.y);
    }
    mc2::fmt::print_err("[MISSION_COMMANDER v1] producer=TechBrain time={:.2f} issued={} rejected={} goal_target={} x={} y={} tick={} objective={} leg={} action={}\n",
        scenarioTime, issued, rejected, objectiveTarget ? objectiveTarget->getWatchID() : 0,
        location.x, location.y, tick, task.goal, task.leg, static_cast<int>(task.act));
}
#endif

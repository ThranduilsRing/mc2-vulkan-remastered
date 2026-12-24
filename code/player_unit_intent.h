#pragma once
#include "../mclib/math/glm_config.h"
#include <optional>
#include <array>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::player {
inline bool protectedCaptureTarget(long target, const std::vector<long>& required) {
    return target != 0 && std::find(required.begin(), required.end(), target) != required.end();
}
inline std::array<glm::vec3, 3> jumpApproaches(glm::vec3 position, glm::vec3 goal, float range) {
    auto direction = goal - position;
    direction.z = 0;
    const float length = glm::length(direction);
    const auto step = length > 0 ? direction * (std::min(length, range * 0.8f) / length) : glm::vec3{};
    const glm::vec3 side{-step.y, step.x, 0};
    return {position + step, position + side, position - side};
}
struct FlagProducer {
    std::string_view flag;
    bool value = true;
    bool available = false;
    unsigned objective = 0;
};
struct FlagRequirement {
    bool complete = false;
    std::string_view flag;
    bool value = true;
};
inline std::optional<unsigned> flagProducer(const std::vector<FlagRequirement>& conditions,
    const std::vector<FlagProducer>& producers) {
    for (const auto& condition : conditions) {
        if (condition.complete) continue;
        if (!condition.flag.empty())
            for (const auto& producer : producers)
                if (producer.available && producer.flag == condition.flag && producer.value == condition.value)
                    return producer.objective;
    }
    return std::nullopt;
}
// MC2_PLAY_MISSION_GOTO route: "x,y[@N[tag]];..." (tools/mc1_convert/drive.py). Tags: u dwell 30 s, k dwell 90 s,
// b a building to destroy (30 s), c a building to capture (90 s), e units to kill ("e704+705": the part ids, nearest living one first;
// held until all are dead), p units to capture (same ids, the capture order instead of the attack), a an area to stand in (held until
// objective N resolves), n objects the script needs alive (ids as for e; none = the building at x,y): never walked to, see keepAlive;
// none advance on arrival.
enum class LegOrder { None, Destroy, Capture, Engage, CaptureUnit, Area, Keep };
struct RouteLeg { float x = 0, y = 0; int objective = -1; float dwell = 0; LegOrder order = LegOrder::None; std::vector<long> ids; };
inline bool unitLeg(const RouteLeg& leg) { return leg.order == LegOrder::Engage || leg.order == LegOrder::CaptureUnit; }
inline std::vector<RouteLeg> parseLegs(std::string_view spec) {
    std::vector<RouteLeg> route;
    for (size_t at = 0; at < spec.size();) {
        const size_t end = std::min(spec.find(';', at), spec.size());
        const std::string text(spec.substr(at, end - at));
        RouteLeg leg;
        char tag = 0;
        int used = 0;
        if (std::sscanf(text.c_str(), "%f,%f@%d%c%n", &leg.x, &leg.y, &leg.objective, &tag, &used) >= 2) {
            leg.dwell = tag == 'k' || tag == 'c' ? 90.0f : tag == 'u' || tag == 'b' ? 30.0f : 0.0f;
            leg.order = tag == 'b' ? LegOrder::Destroy : tag == 'c' ? LegOrder::Capture
                : tag == 'e' ? LegOrder::Engage : tag == 'p' ? LegOrder::CaptureUnit : tag == 'a' ? LegOrder::Area : tag == 'n' ? LegOrder::Keep : LegOrder::None;
            for (size_t id = used; (unitLeg(leg) || leg.order == LegOrder::Keep) && id < text.size();) {
                char* stop = nullptr;
                const long value = std::strtol(text.c_str() + id, &stop, 10);
                if (stop == text.c_str() + id) break;
                leg.ids.push_back(value);
                id = static_cast<size_t>(stop - text.c_str()) + (*stop == '+' ? 1 : 0);
                if (*stop != '+') break;
            }
            route.push_back(leg);
        }
        at = end + 1;
    }
    return route;
}
inline std::vector<RouteLeg> parseRoute(std::string_view spec) {
    auto route = parseLegs(spec);
    std::erase_if(route, [](const RouteLeg& leg) { return leg.order == LegOrder::Keep; });   // the walker never goes to a keep-alive leg
    return route;
}
struct KeepAlive { int objective = -1; std::vector<long> ids; float x = 0, y = 0; };
// The objects the route says the script needs alive while their objective is open (drive.py: those whose death fails it).
inline std::vector<KeepAlive> keepAlive(std::string_view spec) {
    std::vector<KeepAlive> keep;
    for (const auto& leg : parseLegs(spec))
        if (leg.order == LegOrder::Keep) keep.push_back({leg.objective, leg.ids, leg.x, leg.y});
    return keep;
}
// A unit a route leg may attack: `alive` false = dead, `pending` = not on the map yet (the leg is not done while one is).
struct LegUnit { long watchId = 0; glm::vec2 position{}; bool alive = false; bool pending = false; };
struct EngageOrder { long target = 0; bool done = false; };
// The leg's nearest living unit to `from`; done once every unit is dead and none is still to arrive.
inline EngageOrder routeEngageOrder(const std::vector<LegUnit>& units, glm::vec2 from) {
    const LegUnit* best = nullptr;
    float bestDistance = 0;
    bool pending = false;
    for (const auto& unit : units) {
        pending |= unit.pending;
        if (!unit.alive) continue;
        const float distance = glm::length(unit.position - from);
        if (!best || distance < bestDistance) { best = &unit; bestDistance = distance; }
    }
    if (best) return {best->watchId, false};
    return {0, !pending};
}
// A leg that stops getting closer or doing damage for `window` seconds of game time is dropped (the walker says why).
struct LegProgress {
    float best = 1.0e9f;
    float since = 0;
    bool started = false;
};
inline bool legStalled(LegProgress& progress, float now, float score, float margin = 20.0f, float window = 60.0f) {
    if (!progress.started || score < progress.best - margin) {
        progress.started = true;
        progress.best = score;
        progress.since = now;
        return false;
    }
    return now - progress.since >= window;
}
struct LegBuilding { long watchId = 0; glm::vec2 position{}; bool destroyed = false; bool ours = false; };
struct BuildingOrder { long target = 0; bool capture = false; bool done = false; };
// The building a route leg names: the nearest one within `reach` of the leg point. A destroyed one (or, for a capture, one
// already ours) ends the leg; none found leaves the leg to its dwell.
inline BuildingOrder routeBuildingOrder(const RouteLeg& leg, const std::vector<LegBuilding>& buildings, float reach = 32.0f) {
    if (leg.order != LegOrder::Destroy && leg.order != LegOrder::Capture) return {};
    const LegBuilding* best = nullptr;
    float bestDistance = reach;
    for (const auto& building : buildings) {
        const float distance = glm::length(building.position - glm::vec2(leg.x, leg.y));
        if (distance <= bestDistance) { bestDistance = distance; best = &building; }
    }
    if (!best) return {};
    const bool capture = leg.order == LegOrder::Capture;
    if (best->destroyed || (capture && best->ours)) return {best->watchId, capture, true};
    return {best->watchId, capture, false};
}
// Commander assigns objectives; squads share focus/rally; pilots own execution.
struct SquadIntent {
    unsigned id = 0;
    long leaderWatchId = 0, targetWatchId = 0;
    glm::vec3 rally{};
    bool extracting = false;
};
enum class Goal { Move, Attack, Repair, Recover };
enum class Posture { Advance, Engage, Retreat };
struct UnitIntent {
    long unitWatchId = 0;
    Goal goal = Goal::Move;
    glm::vec3 location{};
    long targetWatchId = 0;
    Posture posture = Posture::Advance;
    bool longRange = false;
};
}

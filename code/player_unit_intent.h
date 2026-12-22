#pragma once
#include "../mclib/math/glm_config.h"
#include <optional>
#include <array>
#include <algorithm>
#include <cstdio>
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
// b a building to destroy (30 s), c a building to capture (90 s), none advance on arrival.
enum class LegOrder { None, Destroy, Capture };
struct RouteLeg { float x = 0, y = 0; int objective = -1; float dwell = 0; LegOrder order = LegOrder::None; };
inline std::vector<RouteLeg> parseRoute(std::string_view spec) {
    std::vector<RouteLeg> route;
    for (size_t at = 0; at < spec.size();) {
        const size_t end = std::min(spec.find(';', at), spec.size());
        const std::string text(spec.substr(at, end - at));
        RouteLeg leg;
        char tag = 0;
        if (std::sscanf(text.c_str(), "%f,%f@%d%c", &leg.x, &leg.y, &leg.objective, &tag) >= 2) {
            leg.dwell = tag == 'k' || tag == 'c' ? 90.0f : tag == 'u' || tag == 'b' ? 30.0f : 0.0f;
            leg.order = tag == 'b' ? LegOrder::Destroy : tag == 'c' ? LegOrder::Capture : LegOrder::None;
            route.push_back(leg);
        }
        at = end + 1;
    }
    return route;
}
struct LegBuilding { long watchId = 0; glm::vec2 position{}; bool destroyed = false; bool ours = false; };
struct BuildingOrder { long target = 0; bool capture = false; bool done = false; };
// The building a route leg names: the nearest one within `reach` of the leg point. A destroyed one (or, for a capture, one
// already ours) ends the leg; none found leaves the leg to its dwell.
inline BuildingOrder routeBuildingOrder(const RouteLeg& leg, const std::vector<LegBuilding>& buildings, float reach = 32.0f) {
    if (leg.order == LegOrder::None) return {};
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

#pragma once
#include "../mclib/math/glm_config.h"
#include <optional>
#include <array>
#include <algorithm>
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
        break;
    }
    return std::nullopt;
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

#pragma once
#include "../mclib/math/glm_config.h"
#include <optional>
#include <string_view>
#include <vector>

namespace mc2::player {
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

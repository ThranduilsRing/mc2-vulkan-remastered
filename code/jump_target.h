#pragma once
#include "../mclib/math/glm_config.h"

// Gameplay coordinates are XY horizontal, Z height; range is in world units. One rule for the cursor, the order and the group's
// landing cells. Squared distance: it runs in the simulation step, where no library call may decide a result.
inline bool jumpInRange(const glm::vec3& from, const glm::vec3& to, float range)
{
    const float dx = from.x - to.x, dy = from.y - to.y;
    return range >= 0.0f && dx * dx + dy * dy <= range * range;
}

inline bool jumpTargetValid(bool capable, bool passable, const glm::vec3& from,
                            const glm::vec3& to, float range)
{
    return capable && passable && range > 0.0f && jumpInRange(from, to, range);
}

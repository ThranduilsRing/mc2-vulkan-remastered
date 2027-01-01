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

// Where a jump ordered now takes off: the end of what the unit has queued (the running order included) when the order is queued
// behind it, else where the unit stands. The cursor, the group's landing cells and the order all ask this one place.
inline glm::vec3 jumpTakeoff(bool queuing, bool hasQueueEnd, const glm::vec3& queueEnd, const glm::vec3& position)
{
    return queuing && hasQueueEnd ? queueEnd : position;
}

// Layout of MechWarrior::getTacOrderQueue's list: the running queued order (when there is one) at 0, the waiting ones right behind it.
inline long tacQueueSlot(bool running, long waitingIndex) { return waitingIndex + (running ? 1 : 0); }
inline long tacQueueCount(bool running, long waiting) { return (running ? 1 : 0) + (waiting > 0 ? waiting : 0); }

// `list` is scratch for the pilot's queue (getTacOrderQueue fills it: the running queued order first, then the waiting ones).
template <class Pilot, class Queued>
glm::vec3 jumpTakeoffOf(Pilot& pilot, bool queuing, const glm::vec3& position, Queued* list)
{
    const long n = queuing ? pilot.getTacOrderQueue(list) : 0;
    return jumpTakeoff(queuing, n > 0, n > 0 ? list[n - 1].point : position, position);
}

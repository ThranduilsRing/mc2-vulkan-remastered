// The movers the home team cannot see (no body drawn: out of sensor/LOS range, fog, or a bare sensor contact). The simulation publishes
// each mech's state every update; the RT mover scene drops a hidden mover's BLAS and TLAS instance the same frame, so a hidden unit casts no
// shadow at its last known pose (an info leak). A mover merely off screen is NOT hidden and keeps its last pose.
#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <vector>

namespace mc2::movers {

class HiddenKeys {
public:
    void set(uint32_t key, bool hidden) {
        if (key == 0) return;
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = std::lower_bound(keys_.begin(), keys_.end(), key);
        const bool present = it != keys_.end() && *it == key;
        if (hidden && !present) keys_.insert(it, key);
        else if (!hidden && present) keys_.erase(it);
    }
    bool contains(uint32_t key) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return std::binary_search(keys_.begin(), keys_.end(), key);
    }
    bool empty() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return keys_.empty();
    }
    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        keys_.clear();
    }

private:
    mutable std::mutex mutex_;
    std::vector<uint32_t> keys_;
};

// The RT mover key of an actor with no render handle (a ground vehicle or infantry): a hash of its live shape pointer, the same key the mech
// batcher feeds the RT scene, so a hidden vehicle drops out of the TLAS like a hidden mech.
inline uint32_t shapePointerKey(const void* shape) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(shape) >> 4) | 0x80000000u;
}

inline HiddenKeys& hiddenKeys() {
    static HiddenKeys keys;
    return keys;
}

// The movers that left the pose the RT mover scene holds: an off-screen mover keeps its last drawn pose (its shadow may still reach the screen),
// but once it has walked away from that pose the held shadow lies where no unit stands (an orphan shadow). The scene drops such a mover until
// it is drawn again.
inline HiddenKeys& movedOffscreenKeys() {
    static HiddenKeys keys;
    return keys;
}

// How far (MC2 world units) an undrawn mover may stray from its last drawn pose before the held pose is a false shadow.
inline constexpr float kOffscreenPoseTolerance = 2.0f;

// The decision shared by every mover class: the held pose is stale once the unit's current position is farther than the tolerance from the
// position it was last drawn at.
inline bool offscreenPoseStale(float dx, float dy, float dz) {
    return dx * dx + dy * dy + dz * dz > kOffscreenPoseTolerance * kOffscreenPoseTolerance;
}

// Per-mover bookkeeping behind movedOffscreenKeys(): called once per frame with the unit's current position and whether its body was drawn
// since the last call. Returns the new "moved away while undrawn" state for the caller to publish.
struct OffscreenPoseTracker {
    float last[3] = {0, 0, 0};
    bool valid = false;
    bool settle(bool drawnSinceLast, float x, float y, float z) {
        if (drawnSinceLast) { last[0] = x; last[1] = y; last[2] = z; valid = true; return false; }
        return valid && offscreenPoseStale(x - last[0], y - last[1], z - last[2]);
    }
};

}  // namespace mc2::movers

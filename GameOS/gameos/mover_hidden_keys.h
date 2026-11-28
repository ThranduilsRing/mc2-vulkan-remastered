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

}  // namespace mc2::movers

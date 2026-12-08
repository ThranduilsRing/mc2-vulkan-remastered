// Static actors whose load-time light bake must be redone once mission lighting is final.
#pragma once

#include <algorithm>
#include <mutex>
#include <vector>

namespace mc2 {

// WHAT: the owners that baked their light row during mission load and must re-bake it once, when the mission
// lighting is final. Mission load bakes against placeholder lighting; only the single rebake-on-ready pass
// replaces it, and that pass cannot reach an actor that already routes through the static touch path.
// WHY: an owner waits here instead of dropping its static registration, so its baked shadow stays in the mask.
class LightRebakeEpoch {
public:
    // False once the epoch settled: the lighting those owners would bake against is already final.
    bool defer(void* actor) {
        std::lock_guard<std::mutex> g(mu_);
        if (settled_) return false;
        if (std::find(pending_.begin(), pending_.end(), actor) == pending_.end()) pending_.push_back(actor);
        return true;
    }

    void forget(void* owner) {
        std::lock_guard<std::mutex> g(mu_);
        pending_.erase(std::remove(pending_.begin(), pending_.end(), owner), pending_.end());
    }

    // Lighting is final: hand every waiting owner to `rebake` once, then stop accepting.
    template <class F>
    void settle(F&& rebake) {
        std::vector<void*> due;
        {
            std::lock_guard<std::mutex> g(mu_);
            settled_ = true;
            due.swap(pending_);
        }
        for (void* owner : due) rebake(owner);
    }

    // Mission unload: the next mission starts unsettled and empty.
    void reset() {
        std::lock_guard<std::mutex> g(mu_);
        settled_ = false;
        pending_.clear();
    }

private:
    std::mutex mu_;
    std::vector<void*> pending_;
    bool settled_ = false;
};

}  // namespace mc2

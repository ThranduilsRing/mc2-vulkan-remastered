// MC2_GROUND_LAST: the ground's colour (and the sky) wait for the opaque props and plants, so hidden ground is never shaded.
// Order rules only, no Vulkan (tests/unit/test_ground_last.cpp). The waiting draws belong to one frame slot of the terrain island.
#pragma once
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace mc2::ground_last {

// Draws that wait. peek() copies them; consume() only once the copy was submitted, so a failed submission leaves them for the next drain.
template <class Cb> class Waiting {
public:
    bool pending(uint64_t frame) const { return !parts_.empty() && frame_ == frame; }
    void hold(uint64_t frame, std::function<void(Cb)> first) { parts_.clear(); parts_.push_back(std::move(first)); frame_ = frame; }
    // Something that belongs behind the held draws (the sky). False = nothing is held, the caller draws at its usual place.
    bool attach(uint64_t frame, std::function<void(Cb)> more) {
        if (!pending(frame)) return false;
        parts_.push_back(std::move(more));
        return true;
    }
    std::function<void(Cb)> peek(uint64_t frame) const {
        if (!pending(frame)) return {};
        return [parts = parts_](Cb cb) { for (const auto& part : parts) part(cb); };
    }
    void consume() { parts_.clear(); }
private:
    std::vector<std::function<void(Cb)>> parts_;
    uint64_t frame_ = 0;
};

}  // namespace mc2::ground_last

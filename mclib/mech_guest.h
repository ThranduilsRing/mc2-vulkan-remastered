// Pure rules of a mech drawn with another mech's body (GUEST inside a HOST Mech3DAppearance). No engine types.
#pragma once
#include <algorithm>
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mc2::guest {

// The guest's frame for the host's: the same share of the gesture, at most its last frame. 0 when either has no frames.
inline float guestFrame(float hostFrame, long hostFrames, long guestFrames) {
    if (hostFrames <= 0 || guestFrames <= 0) return 0.0f;
    const float scaled = hostFrame * static_cast<float>(guestFrames) / static_cast<float>(hostFrames);
    return std::clamp(scaled, 0.0f, static_cast<float>(guestFrames - 1));
}

// A gesture the guest lacks (no frames) is drawn as Stand, frame 0.
inline int guestGesture(int hostGesture, long guestFrames, int standGesture) {
    return guestFrames > 0 ? hostGesture : standGesture;
}

// "1=a,2=b": part number to body name. Malformed or empty entries are left out.
inline std::vector<std::pair<int, std::string>> parseSwap(std::string_view text) {
    std::vector<std::pair<int, std::string>> out;
    while (!text.empty()) {
        const size_t comma = text.find(',');
        const std::string_view item = text.substr(0, comma);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos || eq == 0 || eq + 1 >= item.size()) continue;
        int part = 0;
        bool digits = true;
        for (const char c : item.substr(0, eq)) {
            if (c < '0' || c > '9') { digits = false; break; }
            part = part * 10 + (c - '0');
        }
        if (digits) out.emplace_back(part, std::string(item.substr(eq + 1)));
    }
    return out;
}

// Clean-up of the importer's per-actor states: guests count pictures and the simulation counts turns, so a caller removes only
// stale states of its own kind.
constexpr bool prunable(bool stateIsGuest, bool callerIsGuest, unsigned age, unsigned staleAfter) {
    return stateIsGuest == callerIsGuest && age < 0x80000000u && age > staleAfter;
}

// Live simulation users per imported type. Batching follows the simulation only: a guest keeps its type loaded but is no user.
// A stock type is no user either: only a mech with an object on a type the importer registered turns batching off.
constexpr bool countsAsSimUser(bool hasObject, bool typeRegistered) { return hasObject && typeRegistered; }

class SimUsers {
public:
    void add(const void* type, int delta) {
        if (!type) return;
        int& n = count_[type];
        n += delta;
        if (n <= 0) count_.erase(type);
    }
    bool any() const { return !count_.empty(); }
private:
    std::map<const void*, int> count_;
};

}  // namespace mc2::guest

#pragma once

#include "cockpit_glb.h"
#include "mc2str.h"
#include <algorithm>
#include <iterator>
#include <memory>
#include <vector>

namespace mc2::cockpit {
// A stand-in type can name a different chassis. Cache by the effective identity and the
// mounted file index, including a negative result, without retaining any BattleMech pointer.
class InteriorCache {
    std::string last;
    uint64_t generation = 0;
    std::shared_ptr<const Model> model;
public:
    template<class Load>
    const std::shared_ptr<const Model>& resolve(std::string_view chassis, const char* type, uint64_t mounted, Load load) {
        const std::string_view name = chassis.empty() ? std::string_view(type ? type : "") : chassis;
        if (name != last || mounted != generation) {
            last = name;
            generation = mounted;
            const auto stem = mc2::str::ascii_lower(mc2::str::file_stem(name));
            model = stem.empty() ? nullptr : load("data/cockpits/cockpit_interior_" + stem + ".glb");
        }
        return model;
    }
};

// World effects (`worldFx`) travel in the HUD tail but belong behind the interior. Leaves those in `draws` and returns
// the screen HUD, both in their old order: the present draws `draws`, the cockpit, then the returned ones.
template<class Draw>
std::vector<Draw> takeScreenDraws(std::vector<Draw>& draws) {
    const auto screen = std::stable_partition(draws.begin(), draws.end(), [](const Draw& d) { return d.worldFx; });
    std::vector<Draw> out(std::make_move_iterator(screen), std::make_move_iterator(draws.end()));
    draws.erase(screen, draws.end());
    return out;
}

// Main publishes this value alongside the HUD. The present worker never follows a sim pointer.
struct Frame {
    std::shared_ptr<const Model> model;
    float toSun[3], sun[3], sky[3];
    float focal; // horizontal cotangent
};
void queueFrame(Frame frame);
}

#pragma once

#include "cockpit_glb.h"
#include "mc2str.h"
#include <memory>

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

// Main publishes this value alongside the HUD. The present worker never follows a sim pointer.
struct Frame {
    std::shared_ptr<const Model> model;
    float toSun[3], sun[3], sky[3];
    float focal; // horizontal cotangent
};
void queueFrame(Frame frame);
}

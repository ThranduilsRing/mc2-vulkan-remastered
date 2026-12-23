// water_atoll_bake.h -- which atoll fields the baked shore surface holds (vulkan_water_island_images.cpp, water_shore_surface.comp.slang).
//
// The water level is a height like any other: 0 and below are valid. So "there is an atoll sea" is a value of its own and never read from the level.
#ifndef MC2_WATER_ATOLL_BAKE_H
#define MC2_WATER_ATOLL_BAKE_H

#include <optional>

namespace mc2::water {

struct AtollBake {
    bool  on  = false;
    float sea = 0.0f;   // the water level the fields were baked for; no meaning while `on` is false
    bool operator==(const AtollBake& o) const { return on == o.on && (!on || sea == o.sea); }
};

// key: the waterAtoll tuning key (0 = off). level: empty while the mission is still loading and the water level is not known.
inline AtollBake atollBakeFor(float key, std::optional<float> level) {
    return key > 0.0f && level ? AtollBake{true, *level} : AtollBake{};
}
// What the water shader gets: the key, once the fields it reads are there.
inline float atollStrength(const AtollBake& baked, float key) { return baked.on ? key : 0.0f; }

}  // namespace mc2::water

#endif  // MC2_WATER_ATOLL_BAKE_H

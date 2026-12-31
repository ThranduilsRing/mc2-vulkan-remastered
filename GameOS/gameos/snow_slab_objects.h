// snow_slab_objects.h -- the standing objects of a mission (outline and height), for where snow melts off paving
// (GroundRockLook 262144, spreadPavingSnow). Filled when a mission has loaded (code/snow_footprints.h); drawing only.
#pragma once
#include <cstdint>
#include <vector>

namespace mc2terrain {
struct SlabObject { float p[4][2]; float height; };
inline std::vector<SlabObject> g_slabObjects;
inline uint32_t g_slabObjectVersion = 0;
}

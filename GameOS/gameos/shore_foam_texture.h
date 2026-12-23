// The foam lace of the surf (shaders/shore_foam.rgba, 512 x 512 RGBA8), read by the water and by the ground: one pattern on both sides of the
// waterline. The texture service keys it by content, so both islands hold the same image. Defined in vulkan_water_island_images.cpp.
#pragma once
#include "vk_texture_residency.h"

namespace mc2vk {
ResidentTextureRef acquireShoreFoam(bool* found);   // *found = false: the file is missing or cut short, and the texture is one texel of no foam
}   // namespace mc2vk

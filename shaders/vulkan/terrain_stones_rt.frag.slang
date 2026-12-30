// slang-allow-glsl: bridge, as terrain_tier1_baked_rt.frag.slang.
// Ray-query variant of terrain_stones.frag.slang: the stones get the tree, building and mech shadows the ground gets.
import terrain_sun_vbo;
#define MC2_RT_SUN_SHADOWS 1
#include "terrain_stones.frag.slang"

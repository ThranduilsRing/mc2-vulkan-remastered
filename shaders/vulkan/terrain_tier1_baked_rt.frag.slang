// Ray-query sun-shadow variant of terrain_tier1_baked.frag.slang (the GLSL path bakes terrain_tier1_rt.frag the same way: -DMC2_RT_SUN_SHADOWS=1).
// slang-allow-glsl: bridge, see terrain_tier1_baked.frag.slang
import terrain_sun_vbo;
#define MC2_RT_SUN_SHADOWS 1
#include "terrain_tier1_baked.frag.slang"

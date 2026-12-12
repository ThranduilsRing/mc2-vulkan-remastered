// slang-allow-glsl
// The shared RT sun helper still uses the GLSL ray-query intrinsics.
#define MC2_RT_SUN_SHADOWS 1
#define MC2_SUN_TLAS_SET 2
float sunVboLoad(uint2 address, uint index) {
    float* f = spirv_asm { result : $$float* = OpBitcast $address };
    return f[index];
}
#include "terrain_overlay_tier1.frag.slang"

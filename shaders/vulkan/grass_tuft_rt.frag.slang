// slang-allow-glsl
// Ray-traced sun variant of grass_tuft.frag.slang (the rt_sun_shadow.glsl bridge, as in vfx_vegetation_shade_rt.frag.slang, which
// explains the local sunVboLoad).
#define MC2_RT_SUN_SHADOWS 1
#define MC2_SUN_TLAS_SET 4
float sunVboLoad(uint2 address, uint index)
{
    float* f = spirv_asm { result : $$float* = OpBitcast $address };
    return f[index];
}
#include "grass_tuft.frag.slang"

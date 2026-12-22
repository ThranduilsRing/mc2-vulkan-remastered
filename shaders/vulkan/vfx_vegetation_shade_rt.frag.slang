// slang-allow-glsl
// Early-tests + RT sun variant of vfx_vegetation.frag.slang (CMake GLSL alias:
// -DVEGETATION_SHADE_EARLY_TESTS=1 -DMC2_RT_SUN_SHADOWS=1 -DMC2_SUN_TLAS_SET=4).
// Thin wrapper so the Slang glob emits vfx_vegetation_shade_rt.frag.spv unchanged
// (batch 07). The slang-allow-glsl marker opts this variant into the existing
// rt_sun_shadow.glsl bridge (as in terrain_tier1_baked_rt.frag.slang); the non-RT
// variants compile fully native with the strict checker. sunVboLoad is spelled
// locally with the rt_scene_probe.comp.slang OpBitcast form (uint2 device address ->
// float*) instead of importing terrain_sun_vbo.slang: the import's uint64_t cast
// would add an Int64 capability the GLSL buffer_reference baseline does not carry
// (and the warm gate fails closed on it); the bitcast needs only
// PhysicalStorageBufferAddresses, like the baseline.
#define VEGETATION_SHADE_EARLY_TESTS 1
#define MC2_RT_SUN_SHADOWS 1
#define MC2_SUN_TLAS_SET 4
float sunVboLoad(uint2 address, uint index)
{
    float* f = spirv_asm { result : $$float* = OpBitcast $address };
    return f[index];
}
#include "vfx_vegetation.frag.slang"

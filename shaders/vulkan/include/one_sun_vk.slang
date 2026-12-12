#ifndef MC2_ONE_SUN_VK_SLANG
#define MC2_ONE_SUN_VK_SLANG
// Native Slang twin of one_sun_vk.glsl -- SLANG-CONVERT batch 09.
// Needs uEnv (environment UBO at the pipeline-specific set) in scope, as the GLSL.
// GLSL mat3(c0, c1, c2) fills columns; Slang's float3x3(c0, c1, c2) fills
// rows, so transposing yields the GLSL matrix and mul(M, v) keeps the
// per-component sums of the GLSL M * v. See the header for the one-sun rule.
float3x3 oneSunAuthFromLive() {
    return transpose(float3x3(uEnv.sunAuthFromLive[0].xyz, uEnv.sunAuthFromLive[1].xyz, uEnv.sunAuthFromLive[2].xyz));
}
#endif

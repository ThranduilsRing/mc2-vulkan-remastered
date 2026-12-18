// fog_froxel.slang -- Native Slang port of fog_froxel.glsl -- see SLANG-CONVERT batch 06.
// The invViewProj matrix carries `row_major` so its SPIR-V storage is ColMajor,
// byte-identical to the GLSL mat4 CPU upload; fogWorldAt's GLSL `M * v` becomes
// mul(transpose(M), v) (docs/shaders-slang.md).
#ifndef MC2_FOG_FROXEL_SLANG
#define MC2_FOG_FROXEL_SLANG
// Slice boundaries are quadratic in distance from the near plane. A stores one minus transmittance from the eye;
// RGB is unused (the lamps' in-scatter is integrated per pixel by the composite).
// std140, lockstep with vulkan_post_fog_native.cpp FroxelParams (1776 B).
struct ShaftCone {
    float4 aimEdge;   // xyz aim, w cos of the cone half angle
    float4 lens;      // x core angle, y lens back distance
    float4 rect;      // NDC bounds of the lit cone (minx, miny, maxx, maxy)
};
struct FroxelParams {
    row_major float4x4 invViewProj;
    int4 grid; // xyz dimensions, w = range in world units
    float4 medium; // density per world unit, anisotropy, shaft intensity, w = beam-study medium seconds (MODDING-11.1 toy)
    int4 shaft; // x = coned pool lights listed in shaftLights, y = tile mask row stride, z = beam profile (0 stock, 1 glsl-studies 07: toy only)
    uint4 shaftLights[8]; // pool indices of the coned lights in view, nearest first, four per vector
    ShaftCone cone[32];   // per listed light, same order
};
[[vk::binding(1, 0)]]
ConstantBuffer<FroxelParams> volume;

float3 fogWorldAt(float2 ndc, float depth) {
    float4 p = mul(transpose(volume.invViewProj), float4(ndc, depth, 1.0));
    return p.xyz / p.w;
}
#endif

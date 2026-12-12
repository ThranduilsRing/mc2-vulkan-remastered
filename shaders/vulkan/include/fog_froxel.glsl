#ifndef MC2_FOG_FROXEL_GLSL
#define MC2_FOG_FROXEL_GLSL
// Slice boundaries are quadratic in distance from the near plane. A stores one minus transmittance from the eye;
// RGB is unused (the lamps' in-scatter is integrated per pixel by the composite).
// std140, lockstep with vulkan_post_fog_native.cpp FroxelParams (10480 B).
struct ShaftCone {
    vec4 aimEdge;   // xyz aim, w cos of the cone half angle
    vec4 lens;      // x core angle, y lens back distance
    vec4 rect;      // NDC bounds of the lit cone (minx, miny, maxx, maxy)
};
layout(set = 0, binding = 1, std140) uniform FroxelParams {
    mat4 invViewProj;
    ivec4 grid; // xyz dimensions, w = range in world units
    vec4 medium; // density per world unit, anisotropy, shaft intensity, unused
    ivec4 shaft; // x = coned pool lights listed in shaftLights
    uvec4 shaftLights[8]; // pool indices of the coned lights in view, nearest first, four per vector
    ShaftCone cone[32];   // per listed light, same order
    uvec4 tileMask[544];  // PERF-53: 64x34 NDC tiles, bit k = lamp k's rect may cover the tile
} volume;

vec3 fogWorldAt(vec2 ndc, float depth) {
    vec4 p = volume.invViewProj * vec4(ndc, depth, 1.0);
    return p.xyz / p.w;
}
#endif

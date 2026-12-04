#ifndef MC2_FOG_FROXEL_GLSL
#define MC2_FOG_FROXEL_GLSL
// Slice boundaries are quadratic in distance from the near plane. RGB stores
// accumulated incident scattering and A stores one minus transmittance.
layout(set = 0, binding = 1, std140) uniform FroxelParams {
    mat4 invViewProj;
    ivec4 grid; // xyz dimensions, w = range in world units
    vec4 medium; // density per world unit, anisotropy, shaft intensity, unused
} volume;

vec3 fogWorldAt(vec2 ndc, float depth) {
    vec4 p = volume.invViewProj * vec4(ndc, depth, 1.0);
    return p.xyz / p.w;
}
#endif

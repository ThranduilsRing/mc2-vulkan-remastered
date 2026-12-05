#ifndef MC2_FOG_MEDIUM_GLSL
#define MC2_FOG_MEDIUM_GLSL
// The night fog medium, shared by the froxel extinction grid (volumetric_fog.comp) and the per-pixel in-scatter
// (volumetric_fog.frag) so both see the same density. The includer brings terrain_frame_vk.glsl with
// TERRAIN_RESOURCE_SET 1 (uT) and fog_froxel.glsl (volume.medium).
layout(set = 1, binding = 1, std430) readonly buffer TerrainHeight { float heights[]; };

float fogGroundHeight(vec2 cell) {
    ivec2 a = ivec2(floor(cell));
    ivec2 b = min(a + 1, ivec2(uT.mapSide - 1));
    vec2 f = fract(cell);
    return mix(mix(heights[a.y * uT.mapSide + a.x], heights[a.y * uT.mapSide + b.x], f.x),
               mix(heights[b.y * uT.mapSide + a.x], heights[b.y * uT.mapSide + b.x], f.x), f.y);
}

// Extinction per world unit at a world point (MC2 frame): a layer hugging the terrain, thinning with height.
float fogDensity(vec3 world) {
    vec2 cell = (vec2(world.x, -world.y) + uT.halfMap) / 128.0;
    if (any(lessThan(cell, vec2(0.0))) || any(greaterThan(cell, vec2(uT.mapSide - 1)))) return 0.0;
    float height = world.z - fogGroundHeight(cell);
    if (height <= -24.0 || height >= 1400.0) return 0.0;
    return volume.medium.x * smoothstep(-24.0, 12.0, height) * exp(-max(height, 0.0) / 360.0);
}
#endif

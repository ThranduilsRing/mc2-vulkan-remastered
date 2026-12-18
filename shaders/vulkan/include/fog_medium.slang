// fog_medium.slang -- Native Slang port of fog_medium.glsl -- see SLANG-CONVERT batch 06.
#ifndef MC2_FOG_MEDIUM_SLANG
#define MC2_FOG_MEDIUM_SLANG
// The night fog medium, shared by the froxel extinction grid (volumetric_fog.comp) and the per-pixel in-scatter
// (volumetric_fog.frag) so both see the same density. The includer brings
// terrain_frame_vk_set1.slang (uT, set 1) and fog_froxel.slang (volume.medium).
[[vk::binding(1, 1)]]
StructuredBuffer<float> heights;

#ifdef MC2_FOG_HEIGHT_GATHER
[[vk::binding(6, 0)]] Sampler2D<float4> heightImage;
#endif

float fogGroundHeight(float2 cell) {
    int2 a = int2(floor(cell));
    float2 f = frac(cell);
#ifdef MC2_FOG_HEIGHT_GATHER
    if (volume.shaft.z != 0) {
        // The footprint starts at a. Clamp-to-edge duplicates the final row/column just like b.
        float4 taps = heightImage.GatherRed((float2(a) + 1.0) / float(uT.mapSide));
        return lerp(lerp(taps.w, taps.z, f.x), lerp(taps.x, taps.y, f.x), f.y);
    }
#endif
    int2 b = min(a + 1, int2(uT.mapSide - 1));
    return lerp(lerp(heights[a.y * uT.mapSide + a.x], heights[a.y * uT.mapSide + b.x], f.x),
                lerp(heights[b.y * uT.mapSide + a.x], heights[b.y * uT.mapSide + b.x], f.x), f.y);
}

// Extinction per world unit at a world point (MC2 frame): a layer hugging the terrain, thinning with height.
float fogDensity(float3 world) {
    float2 cell = (float2(world.x, -world.y) + uT.halfMap) / 128.0;
    if (any(cell < float2(0.0)) || any(cell > float2(float(uT.mapSide - 1)))) return 0.0;
    float height = world.z - fogGroundHeight(cell);
    if (height <= -24.0 || height >= 1400.0) return 0.0;
    return volume.medium.x * smoothstep(-24.0, 12.0, height) * exp(-max(height, 0.0) / 360.0);
}
#endif

#include "glsl_compat.slang"
// One filtered ground-mask sample and the shared current-frame mover seam.
#ifndef MC2_GROUND_SHADOW_GLSL
#define MC2_GROUND_SHADOW_GLSL
[[vk::binding(17, 0)]] Sampler2D<float4> u_staticMask;

// World units of water over which the ground's static shadow fades out.
static const float TERRAIN_WATER_SHADOW_DEPTH = 24.0;

bool terrainStaticMaskBound() { return texSize2D(u_staticMask).x > 1; }

float2 terrainStaticMaskUv(float2 xy) {
    float span = 128.0 * float(max(uT.mapSide - 1, 1));
    return float2(xy.x + uT.halfMap, uT.halfMap - xy.y) / span;
}

// Raw mask visibility in [0, 1] at a world XY (1 off the map).
float terrainStaticMask(float2 xy) {
    float2 uv = terrainStaticMaskUv(xy);
    if (any(((uv) < (float2(0.0)))) || any(((uv) > (float2(1.0))))) return 1.0;
    return u_staticMask.Sample(uv).r;
}

float terrainStaticShadow(float3 worldPos) {
    if (!terrainStaticMaskBound()) return 1.0;
    float under=smoothstep(0.0,TERRAIN_WATER_SHADOW_DEPTH,uT.shorelineWaterElev-worldPos.z);
    float shadow = terrainStaticMask(worldPos.xy);
    return lerp(lerp(sunShadowFloor(0.4), 1.0, shadow), 1.0, under);
}
// The particle caller evaluates gradients before its first discard.
float terrainStaticShadowGrad(float3 worldPos, float2 uv, float2 uvDx, float2 uvDy) {
    if (!terrainStaticMaskBound()) return 1.0;
    float under = smoothstep(0.0, TERRAIN_WATER_SHADOW_DEPTH, uT.shorelineWaterElev - worldPos.z);
    float shadow = 1.0;
    if (!any(uv < float2(0.0)) && !any(uv > float2(1.0)))
        shadow = u_staticMask.SampleGrad(uv, uvDx, uvDy).r;
    return lerp(lerp(sunShadowFloor(0.4), 1.0, shadow), 1.0, under);
}

float terrainDynamicShadow(float3 worldPos,float3 N) {
    float shadow = moverVisibility(worldPos, N);
    return lerp(moverShadowFloor(0.4), 1.0, shadow);
}
#endif

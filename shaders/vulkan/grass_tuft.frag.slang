// Ground grass blades, shading only: opaque, never discards, and the depth pre-pass runs no fragment stage at all.
#include "include/terrain_frame_vk_set3.slang"
[[vk::constant_id(2)]] const bool kDebugViewSpec = true;
#define DV_ENABLED kDebugViewSpec
#include "terrain/debug_view.slang"
#ifdef MC2_RT_SUN_SHADOWS
#include "include/rt_sun_shadow.glsl"
#endif
#include "terrain/ground_lighting.slang"

struct FOut {
    float4 color : SV_Target0;
    float4 normal : SV_Target1;
};

[earlydepthstencil]
[shader("fragment")]
FOut main(
    [[vk::location(0)]] nointerpolation float3 v_foot,
    [[vk::location(1)]] nointerpolation float3 v_top,
    [[vk::location(2)]] float v_tip,
    [[vk::location(3)]] float3 v_cardNormal,
    [[vk::location(4)]] float3 v_worldPos,
    [[vk::location(5)]] nointerpolation float3 v_rootN,
    [[vk::location(6)]] nointerpolation float3 v_footPos)
{
    FOut o;
#ifdef MC2_RT_SUN_SHADOWS
    rtSunPixelWorld = rtSunFinestPixelWorld(ddx(v_worldPos.xy), ddy(v_worldPos.xy));   // sun cache screen-footprint switch
    rtSunPixelDx = ddx(v_worldPos); rtSunPixelDy = ddy(v_worldPos);
#endif
    float3 albedo = lerp(v_foot, v_top, smoothstep(0.0, 0.85, v_tip));
    float3 cardN = normalize(dot(v_cardNormal, uEnv.sunDirLive.xyz) >= 0.0 ? v_cardNormal : -v_cardNormal);
    float3 N = normalize(lerp(v_rootN, cardN, 0.30 * v_tip));
    float staticS = uT.enableShadows != 0 ? terrainStaticShadow(v_worldPos) : 1.0;
    float dynS = terrainDynamicShadow(v_worldPos, v_rootN);
#ifdef MC2_RT_SUN_SHADOWS
    // The ray-traced sun is read where the tuft stands (the ground's cached value when there is one, else one hard ray): a ring of
    // rays for every blade pixel cost 2 ms. Mech and building shadows still fall across the grass, tuft by tuft.
    if (uT.enableShadows != 0 && v_footPos.z >= uT.shorelineWaterElev)
        staticS = min(staticS, rtSunShadowFactorCeilEx(v_footPos, v_rootN, moverFrame.sun.xyz, false, min(staticS, dynS), true));
#endif
    float shadow = min(staticS, dynS);
#ifdef GRASS_SHADOW
    // What the ground loses in shadow, down to the floor every sun shadow has (none at night); 1 where it is in shadow already.
    float level = computeNdotLBand(v_rootN, uEnv.sunDirLive.xyz);
    float3 sunny = shadeGround(float3(0.3), v_rootN, level, shadow, 0.0, v_worldPos, v_rootN, false, 0.0);
    float3 dark = shadeGround(float3(0.3), v_rootN, level, min(shadow, sunShadowFloor(0.4)), 0.0, v_worldPos, v_rootN, false, 0.0);
    o.color = float4(lerp(float3(1.0), saturate(dark / max(sunny, float3(1e-4))), v_tip), 1.0);
    o.normal = float4(0.0);
    return o;
#endif
    // Thin-leaf transmission, bounded and shadowed with direct light once.
    float normalLight = computeNdotLBand(N, uEnv.sunDirLive.xyz) + 0.24 * max(dot(-cardN, uEnv.sunDirLive.xyz), 0.0) * v_tip;
    const float3 dvSrcAlbedo = albedo;
    albedo = dvAlbedo(albedo);
    float3 lit = uT.lightingEnabled != 0 ? shadeGround(albedo, v_rootN, normalLight, shadow, 0.0, v_worldPos, v_rootN, false, 0.0) : albedo;
    float3 dvRgb;
    if (dvUnlit(dvSrcAlbedo, N, dvRgb)) lit = dvRgb;
    o.color = float4(lit, 1.0);
    o.normal = float4(N * 0.5 + 0.5, 0.9375);   // shadow handled, distinct from solid trees for ground UI
    return o;
}

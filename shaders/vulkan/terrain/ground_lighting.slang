#include "glsl_compat.slang"
#ifndef GROUND_LIGHTING_GLSL
#define GROUND_LIGHTING_GLSL
#ifndef GROUND_POOL_ENABLED
#define GROUND_POOL_ENABLED true
#endif
#ifndef GROUND_MOVER_CONTACT
#define GROUND_MOVER_CONTACT uT.moverContactShadow
#endif
// One terrain/cover compose. Existing sun-band, pool, ambient and contact inputs;
// no new light producer or terrain cover term. Preserve terrain operation order.
float3 composeGroundLighting(float3 baseColor, float3 ambient, float3 direct, float shadow, float3 localLight) {
    return incidentLight(baseColor * ambient, baseColor * direct, float3(1), shadow) + localLight;
}
// Ground AO: the ambient-share occlusion (1 = none) the caller resolves before shadeGround; scales the prelit body, never the pool lights.
static float g_groundAoMul = 1.0;
float3 shadeGround(float3 baseColor, float3 N, float normalLight, float shadow,
                 float flatLitShare, float3 worldPos, float3 macroNormal, bool resolveNormal, float normalLod) {
        // VK-PARITY-TERRAIN-2: NIGHT-LIGHT-POOLS-1..4 / LIGHT-CLUSTER-PERF-1 /
        // MOVER-CONTACT-SHADOW-1 — the SAME shared body GL runs (terrain_lod_chunk.frag
        // :2056-2066), ADDITIVE after the shadow multiply. Cone spill / LIGHT-REALISM
        // reshape is baked into the pool by the shared CPU producer.
        float moverContact = 0.0;
        float3 poolAdd = float3(0.0);
        if (GROUND_POOL_ENABLED && uT.numPoolLights > 0) {
            float3 pool = tlp_terrainPoolLight(worldPos, uT.numPoolLights,
                                        uT.lightGridDim, float2(uT.lightGridMinX, uT.lightGridMinY),
                                        float2(uT.lightGridInvCellX, uT.lightGridInvCellY),
                                        uT.lightPoolSoft, uT.lightPoolMoverDim, uT.lightPoolMoverScale,
                                        uT.lightPoolMoverMax, uT.lightPoolCompress,
                                        GROUND_MOVER_CONTACT, moverContact, N, macroNormal, resolveNormal, normalLod);
            // Burnin darkness is baked illumination, not lamp reflectance. A shared
            // modest night response keeps pools continuous across road/tile seams.
            poolAdd = pool * (uEnv.sceneLight.x < 1.0 ? float3(0.3) : float3(1.0));
        }
        // Lamp light fills the moon/sun shadow it lands in (owner 12-05, searchlight); outside the lamp's light the shadow is untouched.
        float lampFill = uEnv.sceneLight.x < 1.0 ? clamp(dot(poolAdd, float3(0.2126, 0.7152, 0.0722)) * 6.0, 0.0, 1.0) : 0.0;
        float3 lit = composeGroundLighting(baseColor, float3(0), float3(normalLight), lerp(shadow, 1.0, lampFill), float3(0));
        lit *= lerp(uEnv.sceneLight.x * uEnv.sceneLight.yzw, float3(1.0), flatLitShare);   // .yzw: the sun keys' live/authored flat-light ratio (1 without keys)
#ifdef TERRAIN_BAKED_GI
        if (kBakedGi != 0) lit *= g_groundAoMul + g_groundBounce;
        else
#endif
        lit *= g_groundAoMul;
        lit += poolAdd;
        // The burnin already contains mission ambient; no second ambient floor.

        // MOVER-CONTACT-SHADOW-1 (terrain_lod_chunk.frag:2287-2288): contact-AO on the
        // fully composited lighting. moverContact==0 unless MC2_MOVER_CONTACT_SHADOW>0.
        if (moverContact > 0.0)
            lit *= (1.0 - 0.55 * moverContact);

    return lit;
}
#endif

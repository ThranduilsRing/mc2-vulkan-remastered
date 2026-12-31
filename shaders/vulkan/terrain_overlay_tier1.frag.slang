#define TERRAIN_OVERLAY_RECEIVER 1
#include "terrain/terrain_frame.slang"
#include "terrain/debug_view.slang"
#include "include/terrain_overlay_pc.slang"
#ifdef MC2_RT_SUN_SHADOWS
#define MC2_TERRAIN_RT_TREE_RECEIVER 1
#include "include/rt_sun_shadow.glsl"
#endif
#include "terrain/concrete_detail.slang"

#include "include/retain_bindings.slang"
[[vk::binding(0, 1)]] Sampler2D<float4> tex1;

// GL overlayCementWord(): this fragment's own 128wu cement word, 0 when the adopt path is
// disarmed / the cement words are not resident (uT.useCement == 0).
uint overlayCementWord(float2 wp) {
    if (pc.cementAdopt == 0 || uT.useCement == 0) return 0u;
    int cx = clamp(int(floor((wp.x + uT.halfMap) / 128.0)), 0, uT.mapSide - 1);
    int cy = clamp(int(floor((uT.halfMap - wp.y) / 128.0)), 0, uT.mapSide - 1);
    return uC_cementWordsF[cx + cy * uT.mapSide];
}

// Cement art sample: one texture-array layer per catalog cell (CEMENT-ARRAY-1).
float3 overlayCementAlbedo(uint cw, float2 wp, float2 dx, float2 dy) {
    uint cLayerIdx = cw & 0xFFFFu;
    float2 cTileUV   = frac(float2(wp.x, -wp.y) / uT.cementWUPT);
    return u_cementArt.SampleGrad(float3(cTileUV, float(cLayerIdx)), dx * float2(1, -1) / uT.cementWUPT, dy * float2(1, -1) / uT.cementWUPT).rgb * cementReceiverLight();
}

[shader("fragment")]
void main([[vk::location(0)]] float3 WorldPos,
          [[vk::location(1)]] float2 Texcoord,
          [[vk::location(2)]] float FogValue,
          [[vk::location(3)]] float4 Color,
          out float4 FragColor : SV_Target0,
          out float4 GBuffer1 : SV_Target1) {
    if (pc._pad0 == 2) {
        int2 size = texSize2D(tex1);
        int2 at = clamp(int2(floor(Texcoord * float2(size))), int2(0), size - 1);
        float4 mine = tex1.Load(int3(at, 0));
        if (mine.a < 0.5) discard;
        FragColor = mine;
        GBuffer1 = float4(0.5, 0.5, 1.0, 1.0); // Unlit mine sprites handle their own lighting.
        return;
    }
    float4 tex_color = tex1.Sample(Texcoord);
    float2 cdWpDx = ddx(WorldPos.xy), cdWpDy = ddy(WorldPos.xy);   // CONCRETE-ROAD-PBR-DETAIL: uniform-flow derivatives
#ifdef MC2_RT_SUN_SHADOWS
    rtSunPixelWorld = rtSunFinestPixelWorld(cdWpDx, cdWpDy);   // sun cache screen-footprint switch (rt_terrain_sun_cache.glsl)
    rtSunPixelDx = ddx(WorldPos); rtSunPixelDy = ddy(WorldPos);   // the pixel's ground footprint for the cutout filter
#endif
    float3 missionFlat = cementReceiverLight();

    uint ovCw          = overlayCementWord(WorldPos.xy);
    bool ovCementTile  = (ovCw & 0x80000000u) != 0u;          // bit 31 valid
    bool ovAuthoredArt = (ovCw & 0x00200000u) != 0u;          // bit 21: authored art on this tile
    bool ovAdoptAlbedo = ovCementTile && !ovAuthoredArt && uT.cementLayerCount > 0;

    float4 c;
    c.a = tex_color.a;                                         // shape always from the decal texture
    if (c.a < 0.5) discard;
    uint road = raTileWord(WorldPos.xy);
    bool asphalt = !ovAdoptAlbedo && raEligible(road, RA_DECAL, WorldPos.xy);
    if (asphalt) tex_color.rgb = raArt(tex_color.rgb, road, WorldPos.xy, cdWpDx, cdWpDy);
    if (ovAdoptAlbedo) {
        c.rgb = overlayCementAlbedo(ovCw, WorldPos.xy, cdWpDx, cdWpDy);
    } else {
        c.rgb = (pc.cementAdopt != 0) ? tex_color.rgb : tex_color.rgb * float3(0.82, 0.80, 0.76);
        c.rgb *= lerp(missionFlat, float3(1.0), pc.artFlatExempt);   // RUNWAY-CLOSE-1 arm
    }

    float3 lightDir3 = normalize(uEnv.sunDirLive.xyz);
    const float3 shadowN = float3(0.0, 0.0, 1.0);                  // flat-up, matches GL overlay
    float ovlStatic=uT.enableShadows!=0?terrainStaticShadow(WorldPos):1.0;
    float ovlDyn=terrainDynamicShadow(WorldPos,shadowN);
#ifdef MC2_RT_SUN_SHADOWS
    float treeWeight = rtSunTreeWeight(WorldPos.xy, 128.0 * float(max(uT.mapSide - 1, 1)) / float(texSize2D(u_staticMask).x));
    if (uT.enableShadows!=0) ovlStatic = rtSunTerrainTreeShadow(WorldPos, shadowN, ovlStatic, treeWeight);
    if (uT.enableShadows!=0 && WorldPos.z>=uT.shorelineWaterElev)
        ovlStatic=min(ovlStatic,rtSunShadowFactorCeil(WorldPos,shadowN,moverFrame.sun.xyz,false,min(ovlStatic,ovlDyn)));
#endif
    float shadow=min(ovlStatic,ovlDyn);
    // CONCRETE-ROAD-PBR-DETAIL: MC2's own overlay colour stays; asphalt (roads, runway) or concrete (adopted cement tiles) detail
    // adds occlusion, relative sun shading and a roughness sheen.
    float3 cdSpec = float3(0.0);
    float3 surfaceN = shadowN;
    if (uT.concreteDetail != 0) {
        MaterialDetail cd;
        if (asphalt) cd = raGrain(WorldPos.xy, cdWpDx, cdWpDy);
        else cd = cdEval(ovAdoptAlbedo ? CD_LAYER_PAD : CD_LAYER_ROAD, WorldPos.xy, cdWpDx, cdWpDy);
        float cdDiff; float3 cdSp;
        cdShade(cd, lightDir3, uT.ambientDayGate, cdDiff, cdSp);
        c.rgb *= lerp(1.0, cd.ao, 0.5) * cd.lum * cdDiff;
        if (!ovAdoptAlbedo) cdRoadWear(WorldPos.xy, cdWpDx, cdWpDy, cd.lum, c.rgb);
        cdSpec = cdSp;
        surfaceN = cd.n;
    }
    c.rgb = max(c.rgb * shadow + cdSpec * shadow, float3(0.0));
    c.rgb *= lerp(float3(1.0), uEnv.sceneLight.x * uEnv.sceneLight.yzw, pc.artFlatExempt); // Live mission light already carries the night profile.

    // Local radiance is composed before the single opaque fog pass.
    if (uT.numPoolLights > 0) {
        float moverContactUnused = 0.0;
        c.rgb += (uEnv.sceneLight.x < 1.0 ? float3(0.3) : float3(1.0)) * tlp_terrainPoolLight(WorldPos, uT.numPoolLights,
                                      uT.lightGridDim, float2(uT.lightGridMinX, uT.lightGridMinY),
                                      float2(uT.lightGridInvCellX, uT.lightGridInvCellY),
                                      uT.lightPoolSoft, uT.lightPoolMoverDim, uT.lightPoolMoverScale,
                                      uT.lightPoolMoverMax, uT.lightPoolCompress,
                                      0.0, moverContactUnused, surfaceN, shadowN, false, 0.0);
    }
    // The impossible branch preserves GLSL's inactive descriptors in SPIR-V.
    // No texture, buffer or size reads execute on their behalf.
    int mode = dvMode();
    if (mode == 1 || mode >= 3 || dvHidden(DV_TERRAIN)) discard;
    if (retainUnusedBindings()) {
        if (texSize2D(u_colormap).x == 0) discard;
    }
    FragColor = c;
    GBuffer1  = float4(0.5, 0.5, 1.0, (248.0 + 7.0 * shadow) / 255.0);   // shadowHandled flat-up; the shadow term rides the terrain class band (248..255 of 255) for ShadowSoften
}

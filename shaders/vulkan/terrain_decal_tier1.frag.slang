#define TERRAIN_OVERLAY_RECEIVER 1
#include "terrain/terrain_frame.slang"
#include "terrain/debug_view.slang"
#include "include/terrain_overlay_pc.slang"
#ifdef MC2_RT_SUN_SHADOWS
#define MC2_TERRAIN_RT_TREE_RECEIVER 1
#include "include/rt_sun_shadow.glsl"
#endif

#include "include/retain_bindings.slang"
[[vk::binding(0, 1)]] Sampler2D<float4> tex1;

// The terrain set is shared with the overlay pass. Keep even the unused
// descriptors in reflection without reading any texture or buffer contents.
bool unusedDecalBindings() {
    uint count, stride;
    poolLights.GetDimensions(count, stride);
    uint cells;
    lightGridCells.GetDimensions(cells, stride);
    uint sizes = count | cells | uint(bufLength(lightGridIndices)) | uint(bufLength(uC_cementWordsF))
               | uint(texSize2D(u_colormap).x) | uint(texSize2D(u_cementArt).x) | uint(texSize2D(u_localShadowAtlas).x);
    return sizes == 0u;
}

[shader("fragment")]
void main([[vk::location(0)]] float3 WorldPos,
          [[vk::location(1)]] float2 Texcoord,
          [[vk::location(2)]] float FogValue,
          [[vk::location(3)]] float4 Color,
          out float4 FragColor : SV_Target0,
          out float4 GBuffer1 : SV_Target1) {
#ifdef MC2_RT_SUN_SHADOWS
    rtSunPixelWorld = rtSunFinestPixelWorld(ddx(WorldPos.xy), ddy(WorldPos.xy));   // sun cache screen-footprint switch, in uniform flow
    rtSunPixelDx = ddx(WorldPos); rtSunPixelDy = ddy(WorldPos);   // the pixel's ground footprint for the cutout filter
#endif
    float4 tex_color = (Texcoord.x < -0.5) ? float4(1.0) : tex1.Sample(Texcoord);
    float4 c = Color * tex_color;

    bool skipInlineShadow = (Texcoord.y < -0.5);
    float decalTerm = 1.0;
    if (!skipInlineShadow) {
        const float3 shadowN = float3(0.0, 0.0, 1.0);
        float decalStatic = uT.enableShadows!=0?terrainStaticShadow(WorldPos):1.0;
        float decalDyn = terrainDynamicShadow(WorldPos,shadowN);
#ifdef MC2_RT_SUN_SHADOWS
        float treeWeight = rtSunTreeWeight(WorldPos.xy, 128.0 * float(max(uT.mapSide - 1, 1)) / float(texSize2D(u_staticMask).x));
        if (uT.enableShadows!=0) decalStatic = rtSunTerrainTreeShadow(WorldPos, shadowN, decalStatic, treeWeight);
        if (uT.enableShadows!=0 && WorldPos.z>=uT.shorelineWaterElev)
            decalStatic=min(decalStatic,rtSunShadowFactorCeil(WorldPos,shadowN,moverFrame.sun.xyz,false,min(decalStatic,decalDyn)));
#endif
        decalTerm = min(decalStatic,decalDyn);
        c.rgb *= decalTerm;
    }
    c.rgb *= uEnv.sceneLight.x * uEnv.sceneLight.yzw;   // LOCAL-LIGHTS-4: same night scale as the ground under it

    // The impossible branch preserves GLSL's inactive descriptors in SPIR-V.
    // No texture, buffer or size reads execute on their behalf.
    int mode = dvMode();
    if (mode == 1 || mode >= 3 || dvHidden(DV_TERRAIN)) discard;
    if (retainUnusedBindings()) {
        if (unusedDecalBindings()) discard;
    }
    FragColor = c;
    GBuffer1  = float4(0.5, 0.5, 1.0, (248.0 + 7.0 * decalTerm) / 255.0);   // shadowHandled flat-up; the shadow term rides the terrain class band (248..255 of 255) for ShadowSoften
}

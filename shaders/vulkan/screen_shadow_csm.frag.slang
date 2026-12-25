// Unified object receiver: one static D16 gather and the moverVisibility seam.
#include "../include/axis.slang"
#include "terrain/glsl_compat.slang"
#include "include/mover_shadow.slang"
#ifdef MC2_RT_SUN_SHADOWS
#define MC2_SUN_TLAS_SET 1
#define MC2_RT_RAY_CENSUS_PASS 1   // PERF-52 census pass id: ShadowResolve (rt_ray_census.glsl; inert unless MC2_RT_RAY_CENSUS)
#include "include/rt_sun_shadow.slang"
#endif
[[vk::binding(0, 0)]] Sampler2D<float4> sceneDepthTex;
[[vk::binding(1, 0)]] Sampler2D<float4> sceneNormalTex;
[[vk::binding(2, 0)]] Sampler2DShadow shadowMap;
#ifdef MC2_RT_SUN_SHADOWS
[[vk::binding(4, 0)]] Sampler2DShadow treeFreeShadowMap;
#endif
struct ScreenShadowParams {
    row_major float4x4 inverseViewProj;
    row_major float4x4 lightSpaceMatrix;
    int enableShadows;
    int enableDynamicShadows;
    float mechSoft;
    int debugMode;
    row_major float4x4 treeFreeLightMatrix;
    float terrainMaskTexel;
    row_major float4x4 viewProj;   // screen_shadow_soften.frag
    float4 soften;     // x: ShadowSoften option (one hard ray here, softened after); y: the sun's share of an unshadowed pixel's light
};
[[vk::binding(3, 0)]] ConstantBuffer<ScreenShadowParams> u;
float objectStaticVisibility(Sampler2DShadow map, float4x4 lightMatrix, float3 worldPos) {
    float4 p=mul(transpose(lightMatrix), float4(worldPos,1.0));
    float3 q=p.xyz/p.w; q.xy=q.xy*0.5+0.5;
    if (any(q!=clamp(q,0.0,1.0))) return 1.0;
    float4 taps=shadowGather(map, q.xy,q.z-3.0/65535.0);
    float2 f=frac(q.xy*float2(shadowMapSize(map))-0.5);
    float shadow = lerp(lerp(taps.w,taps.z,f.x),lerp(taps.x,taps.y,f.x),f.y);
    return lerp(sunShadowFloor(0.4), 1.0, shadow);
}
bool rc_pixelHandlesOwnShadow(float4 gbuf1) { return gbuf1.a>0.5; }
bool rc_isStaticPropNoSelfShadow(float4 gbuf1) { return gbuf1.a>0.1 && gbuf1.a<=0.5; }
[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0 {
    float4 normalData=sceneNormalTex.Sample(TexCoord);
    float depth=sceneDepthTex.Sample(TexCoord).r;
    // The pass multiplies the scene color (DST_COLOR/ZERO; the term pipes write a target cleared to 1.0): a factor of exactly 1.0 is the identity.
    if (depth<=0.0001 || rc_pixelHandlesOwnShadow(normalData)) discard;
    float4 p=mul(transpose(u.inverseViewProj), float4(TexCoord*2.0-1.0,depth,1.0));
    float3 worldPos=p.xyz/p.w;
    bool prop=rc_isStaticPropNoSelfShadow(normalData);
    // Props store Stuff-space normals; skinned mechs already write MC2 normals.
    // Converting a mech twice suppresses body reception through mechSoft.
    float3 decodedNormal=normalize(normalData.rgb*2.0-1.0);
    float3 N=prop?mc2ToRender(decodedNormal):decodedNormal;
    // The stored normal is the shading normal (smooth, normal-mapped): on a faceted rock or a low-poly mech it can face the sun where the
    // facet does not, and the shadow lookup then lands inside the surface as dark facet-shaped wedges (the shadow terminator). The facet's
    // own normal, rebuilt from the depth neighbours, replaces it for a static prop's lookups and carries a mech's mover ray.
    float3 Nf = N;
    {
        float2 extent = float2(texSize2D(sceneDepthTex));
        float2 px = 1.0 / extent;
        float2 pixel = floor(TexCoord * extent);
        // Gather order is bottom-left, bottom-right, top-right, top-left.
        // Centre each footprint between its four texels; the depth sampler clamps at the screen edge.
        float4 downRight = sceneDepthTex.GatherRed((pixel + 1.0) * px);
        float4 upLeft = sceneDepthTex.GatherRed(pixel * px);
        float dr = downRight.z, dl = upLeft.x;
        float du = upLeft.z, dd = downRight.x;
        bool right = abs(dr - depth) < abs(dl - depth), down = abs(dd - depth) < abs(du - depth), facetFound = true;
        if (!prop) {
            // On a mech the nearer-depth neighbour beside a crease, silhouette or mesh crack can lie on the next facet, whose normal then
            // lights or darkens a dotted seam along that edge. Depth is linear in screen space across a plane, so the side whose two pixels
            // extrapolate to this pixel's depth lies on this pixel's own facet; with neither side planar the shading normal is kept.
            float dr2 = sceneDepthTex.Sample(TexCoord + float2(2.0 * px.x, 0.0)).r, dl2 = sceneDepthTex.Sample(TexCoord - float2(2.0 * px.x, 0.0)).r;
            float du2 = sceneDepthTex.Sample(TexCoord - float2(0.0, 2.0 * px.y)).r, dd2 = sceneDepthTex.Sample(TexCoord + float2(0.0, 2.0 * px.y)).r;
            float eR = abs(2.0 * dr - dr2 - depth), eL = abs(2.0 * dl - dl2 - depth);
            float eD = abs(2.0 * dd - dd2 - depth), eU = abs(2.0 * du - du2 - depth);
            right = eR < eL;
            down = eD < eU;
            float tolX = 0.1 * abs((right ? dr : dl) - depth) + 4e-7 * depth;
            float tolY = 0.1 * abs((down ? dd : du) - depth) + 4e-7 * depth;
            facetFound = min(eR, eL) <= tolX && min(eD, eU) <= tolY;
        }
        // Only the chosen neighbour on each axis is reconstructed (the side choice reads depths alone): the same expression on the
        // same texcoord and depth the four-position version evaluated, so ex and ey are unchanged.
        float4 q = mul(transpose(u.inverseViewProj), float4((right ? TexCoord + float2(px.x, 0.0) : TexCoord - float2(px.x, 0.0)) * 2.0 - 1.0, right ? dr : dl, 1.0));
        float3 pX = q.xyz / q.w;
        q = mul(transpose(u.inverseViewProj), float4((down ? TexCoord + float2(0.0, px.y) : TexCoord - float2(0.0, px.y)) * 2.0 - 1.0, down ? dd : du, 1.0));
        float3 pY = q.xyz / q.w;
        float3 ex = right ? pX - worldPos : worldPos - pX;
        float3 ey = down ? pY - worldPos : worldPos - pY;
        float3 Ng = cross(ex, ey);
        if (facetFound && dot(Ng, Ng) > 1e-12) {
            Ng = normalize(Ng);
            if (dot(Ng, N) < 0.0) Ng = -Ng;
            if (dot(Ng, N) > 0.3) Nf = Ng;
        }
    }
    if (prop) N = Nf;
    float shadow=u.enableShadows!=0 && !prop?objectStaticVisibility(shadowMap,u.lightSpaceMatrix,worldPos):1.0;
#ifdef MC2_RT_SUN_SHADOWS
    // Buildings keep the same live tree reception at every camera distance.
    float treeWeight = prop ? 1.0 : rtSunTreeWeight(worldPos.xy, u.terrainMaskTexel);
    RT_CENSUS(RT_CENSUS_PIXELS);
    if (u.terrainMaskTexel > 0.0 && u.enableShadows != 0 && (sunParams.sunTreesPresent & 3u) != 0u && treeWeight > 0.0 && sunShadowFloor(0.4) < 0.999) {
        float baseShadow = prop ? 1.0 : objectStaticVisibility(treeFreeShadowMap,u.treeFreeLightMatrix,worldPos);
        RT_CENSUS_IF(baseShadow <= sunShadowFloor(0.4), RT_CENSUS_TREE_FLOOR_SKIP);
        shadow = lerp(shadow, baseShadow <= sunShadowFloor(0.4) ? baseShadow : min(baseShadow, rtSunTreeShadow(worldPos, N, 512.0)), treeWeight);
    }
    // Object receivers trace from their own surface, including at ground contact.
    // A mech is in the movers TLAS itself: its mover ray leaves the facet and fades in over the facet's terminator (the mechSoft fade the
    // raster mover map applies below), so a low-poly facet turning past the sun fades instead of flipping dark/lit whole.
    float moverWeight = prop || u.mechSoft <= 0.0 ? 1.0 : smoothstep(0.0, 0.15 + 0.30 * u.mechSoft, max(dot(Nf, moverFrame.sun.xyz), 0.0));
    shadow=min(shadow,rtSunShadowFactorCeilMover(worldPos,N,Nf,moverWeight,moverFrame.sun.xyz,true,shadow,u.soften.x>0.5,!prop));
    // A prop face turned from the live sun gets none of it: the self-shadow fix-2 gave buildings and turrets through the raster map,
    // exact per pixel here. The sun rays skip back faces, and the prop's vertex-baked light (static light direction) would leave
    // such a face sunlit (fog-shadow-fix-3: the compound walls read lit with the sun behind them).
    if (prop && dot(N, moverFrame.sun.xyz) <= 0.0) shadow = min(shadow, sunShadowFloor(0.4));
#endif
    if (u.enableDynamicShadows!=0 && shadow > moverShadowFloor(prop ? 0.4 : 0.55)) {
        float v=moverVisibilityEx(worldPos,N,prop?1.0:0.0);
        if (!prop && u.mechSoft>0.0)
            v=lerp(1.0,v,smoothstep(0.0,0.15+0.30*u.mechSoft,max(dot(N,moverFrame.sun.xyz),0.0)));
        float moverShadow = v;
        shadow = min(shadow, lerp(moverShadowFloor(prop ? 0.4 : 0.55), 1.0, moverShadow));
    }
    if (shadow==1.0) discard;
    return float4(float3(shadow),1.0);
}

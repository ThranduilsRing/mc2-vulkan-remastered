// Unified object receiver: one static D16 gather and the moverVisibility seam.
#version 460
#ifdef MC2_RT_SUN_SHADOWS
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#endif
#extension GL_GOOGLE_include_directive : require
#include "../include/axis.hglsl"
#include "include/mover_shadow.glsl"
#ifdef MC2_RT_SUN_SHADOWS
#define MC2_RT_RAY_CENSUS_PASS 1   // PERF-52 census pass id: ShadowResolve (rt_ray_census.glsl; inert unless MC2_RT_RAY_CENSUS)
#include "include/rt_sun_shadow.glsl"
#endif
layout(location=0) in vec2 TexCoord;
layout(location=0) out vec4 FragColor;
layout(set=0,binding=0) uniform sampler2D sceneDepthTex;
layout(set=0,binding=1) uniform sampler2D sceneNormalTex;
layout(set=0,binding=2) uniform sampler2DShadow shadowMap;
#ifdef MC2_RT_SUN_SHADOWS
layout(set=0,binding=4) uniform sampler2DShadow treeFreeShadowMap;
#endif
layout(std140,set=0,binding=3) uniform ScreenShadowParams {
    mat4 inverseViewProj;
    mat4 lightSpaceMatrix;
    int enableShadows;
    int enableDynamicShadows;
    float mechSoft;
    int debugMode;
    mat4 treeFreeLightMatrix;
    float terrainMaskTexel;
    mat4 viewProj;   // screen_shadow_soften.frag
    vec4 soften;     // x: ShadowSoften option (one hard ray here, softened after); y: the sun's share of an unshadowed pixel's light
} u;
float objectStaticVisibility(sampler2DShadow map, mat4 lightMatrix, vec3 worldPos) {
    vec4 p=lightMatrix*vec4(worldPos,1.0);
    vec3 q=p.xyz/p.w; q.xy=q.xy*0.5+0.5;
    if (q!=clamp(q,0.0,1.0)) return 1.0;
    vec4 taps=textureGather(map,q.xy,q.z-3.0/65535.0);
    vec2 f=fract(q.xy*vec2(textureSize(map,0))-0.5);
    float shadow = mix(mix(taps.w,taps.z,f.x),mix(taps.x,taps.y,f.x),f.y);
    return mix(sunShadowFloor(0.4), 1.0, shadow);
}
bool rc_pixelHandlesOwnShadow(vec4 gbuf1) { return gbuf1.a>0.5; }
bool rc_isStaticPropNoSelfShadow(vec4 gbuf1) { return gbuf1.a>0.1 && gbuf1.a<=0.5; }
void main() {
    vec4 normalData=texture(sceneNormalTex,TexCoord);
    float depth=texture(sceneDepthTex,TexCoord).r;
    if (depth<=0.0001 || rc_pixelHandlesOwnShadow(normalData)) { FragColor=vec4(1.0); return; }
    vec4 p=u.inverseViewProj*vec4(TexCoord*2.0-1.0,depth,1.0);
    vec3 worldPos=p.xyz/p.w;
    bool prop=rc_isStaticPropNoSelfShadow(normalData);
    // Props store Stuff-space normals; skinned mechs already write MC2 normals.
    // Converting a mech twice suppresses body reception through mechSoft.
    vec3 decodedNormal=normalize(normalData.rgb*2.0-1.0);
    vec3 N=prop?mc2ToRender(decodedNormal):decodedNormal;
    // The stored normal is the shading normal (smooth, normal-mapped): on a faceted rock or a low-poly mech it can face the sun where the
    // facet does not, and the shadow lookup then lands inside the surface as dark facet-shaped wedges (the shadow terminator). The facet's
    // own normal, rebuilt from the depth neighbours, replaces it for a static prop's lookups and carries a mech's mover ray.
    vec3 Nf = N;
    {
        vec2 px = 1.0 / vec2(textureSize(sceneDepthTex, 0));
        vec3 pr = vec3(0.0), pl = vec3(0.0), pu = vec3(0.0), pd = vec3(0.0);
        float dr = texture(sceneDepthTex, TexCoord + vec2(px.x, 0.0)).r, dl = texture(sceneDepthTex, TexCoord - vec2(px.x, 0.0)).r;
        float du = texture(sceneDepthTex, TexCoord - vec2(0.0, px.y)).r, dd = texture(sceneDepthTex, TexCoord + vec2(0.0, px.y)).r;
        vec4 q;
        q = u.inverseViewProj * vec4((TexCoord + vec2(px.x, 0.0)) * 2.0 - 1.0, dr, 1.0); pr = q.xyz / q.w;
        q = u.inverseViewProj * vec4((TexCoord - vec2(px.x, 0.0)) * 2.0 - 1.0, dl, 1.0); pl = q.xyz / q.w;
        q = u.inverseViewProj * vec4((TexCoord - vec2(0.0, px.y)) * 2.0 - 1.0, du, 1.0); pu = q.xyz / q.w;
        q = u.inverseViewProj * vec4((TexCoord + vec2(0.0, px.y)) * 2.0 - 1.0, dd, 1.0); pd = q.xyz / q.w;
        bool right = abs(dr - depth) < abs(dl - depth), down = abs(dd - depth) < abs(du - depth), facetFound = true;
        if (!prop) {
            // On a mech the nearer-depth neighbour beside a crease, silhouette or mesh crack can lie on the next facet, whose normal then
            // lights or darkens a dotted seam along that edge. Depth is linear in screen space across a plane, so the side whose two pixels
            // extrapolate to this pixel's depth lies on this pixel's own facet; with neither side planar the shading normal is kept.
            float dr2 = texture(sceneDepthTex, TexCoord + vec2(2.0 * px.x, 0.0)).r, dl2 = texture(sceneDepthTex, TexCoord - vec2(2.0 * px.x, 0.0)).r;
            float du2 = texture(sceneDepthTex, TexCoord - vec2(0.0, 2.0 * px.y)).r, dd2 = texture(sceneDepthTex, TexCoord + vec2(0.0, 2.0 * px.y)).r;
            float eR = abs(2.0 * dr - dr2 - depth), eL = abs(2.0 * dl - dl2 - depth);
            float eD = abs(2.0 * dd - dd2 - depth), eU = abs(2.0 * du - du2 - depth);
            right = eR < eL;
            down = eD < eU;
            float tolX = 0.1 * abs((right ? dr : dl) - depth) + 4e-7 * depth;
            float tolY = 0.1 * abs((down ? dd : du) - depth) + 4e-7 * depth;
            facetFound = min(eR, eL) <= tolX && min(eD, eU) <= tolY;
        }
        vec3 ex = right ? pr - worldPos : worldPos - pl;
        vec3 ey = down ? pd - worldPos : worldPos - pu;
        vec3 Ng = cross(ex, ey);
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
    if (u.terrainMaskTexel > 0.0 && u.enableShadows != 0 && sunTreesPresent != 0u && treeWeight > 0.0 && sunShadowFloor(0.4) < 0.999) {
        float baseShadow = prop ? 1.0 : objectStaticVisibility(treeFreeShadowMap,u.treeFreeLightMatrix,worldPos);
        RT_CENSUS_IF(baseShadow <= sunShadowFloor(0.4), RT_CENSUS_TREE_FLOOR_SKIP);
        // The tree ray's result is never below the sun floor, so a tree-free shadow already at the floor is the minimum: no ray.
        shadow = mix(shadow, baseShadow <= sunShadowFloor(0.4) ? baseShadow : min(baseShadow, rtSunTreeShadow(worldPos, N, 512.0)), treeWeight);
    }
    // Object receivers trace from their own surface, including at ground contact.
    // A mech is in the movers TLAS itself: its mover ray leaves the facet and fades in over the facet's terminator (the mechSoft fade the
    // raster mover map applies below), so a low-poly facet turning past the sun fades instead of flipping dark/lit whole.
    float moverWeight = prop || u.mechSoft <= 0.0 ? 1.0 : smoothstep(0.0, 0.15 + 0.30 * u.mechSoft, max(dot(Nf, moverFrame.sun.xyz), 0.0));
    shadow=min(shadow,rtSunShadowFactorCeilMover(worldPos,N,Nf,moverWeight,moverFrame.sun.xyz,true,shadow,u.soften.x>0.5));
    // A prop face turned from the live sun gets none of it: the self-shadow fix-2 gave buildings and turrets through the raster map,
    // exact per pixel here. The sun rays skip back faces, and the prop's vertex-baked light (static light direction) would leave
    // such a face sunlit (fog-shadow-fix-3: the compound walls read lit with the sun behind them).
    if (prop && dot(N, moverFrame.sun.xyz) <= 0.0) shadow = min(shadow, sunShadowFloor(0.4));
#endif
    // The mover term is never below its floor: a result already at or under it cannot be lowered, so the gather is skipped.
    if (u.enableDynamicShadows!=0 && shadow > moverShadowFloor(prop ? 0.4 : 0.55)) {
        float v=moverVisibilityEx(worldPos,N,prop?1.0:0.0);
        if (!prop && u.mechSoft>0.0)
            v=mix(1.0,v,smoothstep(0.0,0.15+0.30*u.mechSoft,max(dot(N,moverFrame.sun.xyz),0.0)));
        float moverShadow = v;
        shadow = min(shadow, mix(moverShadowFloor(prop ? 0.4 : 0.55), 1.0, moverShadow));
    }
    FragColor=vec4(vec3(shadow),1.0);
}

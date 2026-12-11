// VK-PARITY-OVERLAY-1 TERRAIN DECAL TIER-1 -- FS.
// =============================================================================
// Port of shaders/decal.frag (bomb craters, mech footprints, ground-contact blobs, dynamic
// impact decals): texture x vertex colour, inline sun shadow = min(static, dynamic) unless
// the GROUND-CONTACT-BLOB self-darkening marker (Texcoord.y < -0.5), untextured when
// Texcoord.x < -0.5, vertex-fog mix against the renderer fog colour. Pipeline: SRC_ALPHA /
// ONE_MINUS_SRC_ALPHA on MRT0, depth test GEQUAL / no depth write, MRT1 REPLACED with
// shadowHandled flat-up (0.5,0.5,1,1) (GL: SRC_ALPHA = 1 of that value => replace).
#version 460
#ifdef MC2_RT_SUN_SHADOWS
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#endif
#extension GL_GOOGLE_include_directive : require
#ifndef PREC
#define PREC highp
#endif
#include "include/terrain_frame_vk.glsl"
#include "include/debug_view_vk.glsl"
#ifdef MC2_RT_SUN_SHADOWS
#define MC2_TERRAIN_RT_TREE_RECEIVER 1
#include "include/rt_sun_shadow.glsl"
#endif

layout(location = 0) in vec3  WorldPos;
layout(location = 1) in vec2  Texcoord;
layout(location = 2) in float FogValue;
layout(location = 3) in vec4  Color;

layout(location = 0) out vec4 FragColor;
layout(location = 1) out vec4 GBuffer1;

layout(set = 1, binding = 0) uniform sampler2D tex1;

layout(push_constant) uniform OverlayPC {
    vec4  fogColor;
    float artFlatExempt;
    float mapHalfExtent;
    int   biasLegacy;
    int   cementAdopt;
    int   seamFix;
    int   _pad0;
    int   _pad1;
    int   _pad2;
} pc;

void main() {
#ifdef MC2_RT_SUN_SHADOWS
    rtSunPixelWorld = rtSunFinestPixelWorld(dFdx(WorldPos.xy), dFdy(WorldPos.xy));   // sun cache screen-footprint switch, in uniform flow
#endif
    vec4 tex_color = (Texcoord.x < -0.5) ? vec4(1.0) : texture(tex1, Texcoord);
    vec4 c = Color * tex_color;

    bool skipInlineShadow = (Texcoord.y < -0.5);
    float decalTerm = 1.0;
    if (!skipInlineShadow) {
        const vec3 shadowN = vec3(0.0, 0.0, 1.0);
        vec3 lightDir3 = uEnv.sunDirLive.xyz;
        float decalStatic = uT.enableShadows!=0?terrainStaticShadow(WorldPos):1.0;
        float decalDyn = terrainDynamicShadow(WorldPos,shadowN);
#ifdef MC2_RT_SUN_SHADOWS
        float treeWeight = rtSunTreeWeight(WorldPos.xy, 128.0 * float(max(uT.mapSide - 1, 1)) / float(textureSize(u_staticMask, 0).x));
        if (uT.enableShadows!=0) decalStatic = rtSunTerrainTreeShadow(WorldPos, shadowN, decalStatic, treeWeight, decalDyn);
        if (uT.enableShadows!=0 && WorldPos.z>=uT.shorelineWaterElev)
            decalStatic=min(decalStatic,rtSunShadowFactorCeil(WorldPos,shadowN,moverFrame.sun.xyz,false,min(decalStatic,decalDyn)));
#endif
        decalTerm = min(decalStatic,decalDyn);
        c.rgb *= decalTerm;
    }
    c.rgb *= uEnv.sceneLight.x * uEnv.sceneLight.yzw;   // LOCAL-LIGHTS-4: same night scale as the ground under it

    // Opaque screen fog owns distance/height attenuation.

    if (dvMode() == 1 || dvMode() >= 3 || dvHidden(DV_TERRAIN)) discard;   // scene debug views: the ground decals are texture detail (clay, normals, lighting)
    FragColor = c;
    GBuffer1  = vec4(0.5, 0.5, 1.0, (248.0 + 7.0 * decalTerm) / 255.0);   // shadowHandled flat-up; the shadow term rides the terrain class band (248..255 of 255) for ShadowSoften
}

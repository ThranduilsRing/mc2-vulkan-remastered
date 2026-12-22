// VK-P14 MECH TIER-1 — 2-output GBuffer FS.
// =============================================================================
// Co-writes skinned mechs IN-PLACE into the SHARED scene GBuffer (LOAD-preserve,
// GEQUAL reverse-Z, no blend). A winning mech fragment fully overwrites the pixel.
//
// VK-PARITY-MECH-1: ports the GL DEFAULT mech shading = mech.frag compiled with
// MC2_USE_VIEW_UNIFORMS (MC2_MECH_VIEWUNIFORMS default ON) + MC2_IMPORTED_MECH_MATERIAL
// (always defined), u_standardLitEnabled = 0 (MC2_STANDARD_LIT_V1 default OFF):
//     tex = textureLod(u_tex, uv, 0); alpha-test discard (ALPHA_TEST material bit)
//     imported:  tex.rgb = gamma/albedo-scale              (GAMMA-1)
//     c = tex * v_litColor + highlight                       (per-vertex calc_light)
//     imported+HAS_AO:     c *= mix(1, ao, aoStrength)       (AO-1)
//     imported+HAS_NORMAL: Nshade = normal-mapped            (NORMALS-1)
//     c += hemisphere ambient fill                           (MECH-AMBIENT-1)
//     c += Blinn sun sheen / glass heuristic                 (MECH-SPECULAR-V1)
//     c += tex * object light pools                          (POOL-CONSUMERS-1)
//     c = mix(c, fogColor, haze)
// The terms are the SAME functions as GL: shaders/include/mech_shading.hglsl and
// shaders/include/object_light_pool.hglsl. Knobs come from the same C++ producers
// (gpuMechShadingParams / GetObjectLightPoolParams) via the frame feed.
// NOT ported (GL default-OFF): StandardLit GGX + PBR detail maps + SH-IBL +
// back-fill (all inside the u_standardLitEnabled branch), u_debugMode views.
//
//   location=0 lit color  -> sceneColorTex_  (MRT0, RGBA16F).
//     * material OFF: flat silhouette fill (the skinning/axis-swap proof).
//   location=1 GBuffer1   -> sceneNormalTex_ (MRT1, RGBA16F). Matches mech.frag:
//       rc_gbuffer1_screenShadowEligible(N_gbuf) = vec4(N*0.5+0.5, 0.0), N_gbuf = Nshade.
// The GLSL include order puts uEnv in set 0 even though terrain uses set 1.
#include "include/mech_frame_ubo_vk.slang"
#include "include/environment_ubo_vk.slang"
#include "terrain/lighting.slang"
#include "include/texture_table_vk.slang"

struct MechRunPC {
    uint materialFlags;    // bit0 = ALPHA_TEST (mech.frag ALPHA_TEST_BIT)
    uint poolFirst;
    uint poolCount;
    uint albedoAo;
    uint normal;
};

[[vk::push_constant]]
MechRunPC uRun;

#ifndef MECH_PREVIEW
#define TERRAIN_OBJECT_RECEIVER 1
#define MC2_OBJECT_TERRAIN_GRID 1
#include "include/terrain_frame_vk_set1.slang"
#include "../include/object_light_pool.slang"
#endif

#include "../include/mech_shading.slang"
#include "include/mech_material_vk.slang"
#include "terrain/debug_view.slang"

#ifndef MECH_PREVIEW
// Authored-ORM GGX (same lobe as prop_lighting_compat_vk.glsl propAuthoredColor). Added to display-space rgb like
// msh_blinnSpecular (no sRGB decode). kernelVar is the Kaplanyan-Hoffman normal variance (water_geom.frag:585-587).
float3 mechGgxSpecular(float3 N, float3 V, float3 negSunDir, float3 albedo, float metallic, float roughness, float kernelVar, float strength)
{
    float3 L = normalize(-negSunDir);
    float ndl = dot(N, L);
    float3 H = L + V;
    if (ndl <= 0.0 || dot(H, H) < 1e-8) return float3(0.0);
    H = normalize(H);
    float nh = max(dot(N, H), 0.0), nv = max(dot(N, V), 1e-3);
    float r = max(roughness, 0.15);
    float a2 = clamp(r * r * r * r + min(2.0 * kernelVar, 0.18), 0.0, 0.36);
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float D = a2 / max(3.14159265 * d * d, 1e-5);
    float k = (r + 1.0) * (r + 1.0) / 8.0;
    float G = nv / (nv * (1.0 - k) + k) * ndl / (ndl * (1.0 - k) + k);
    float3 F0 = lerp(float3(0.04), albedo, metallic);
    float3 F = F0 + (1.0 - F0) * pow(1.0 - clamp(dot(V, H), 0.0, 1.0), 5.0);
    return F * (D * G * ndl / max(4.0 * nv * ndl, 1e-4)) * strength;
}
#endif

struct FSOut
{
    float4 oColor : SV_Target0;     // MRT0
    float4 oGBuffer1 : SV_Target1;  // MRT1
#ifndef MECH_PREVIEW
    float2 oMotion : SV_Target2;    // per-object motion vector (previousUV - currentUV, unjittered)
#endif
};

#ifndef MECH_PREVIEW
// Scene debug view "Mech damage" (code 6): GpuMechInstance.visualDamage01 (1 - status rating) as the albedo the lit path shades,
// green pristine -> yellow half -> red wrecked. Bright enough that msh_isGlass never fires, like clay's grey.
float3 mechDamageRamp(float d)
{
    d = saturate(d);
    return d < 0.5 ? lerp(float3(0.15, 0.75, 0.20), float3(0.85, 0.75, 0.15), d * 2.0)
                   : lerp(float3(0.85, 0.75, 0.15), float3(0.85, 0.12, 0.10), d * 2.0 - 1.0);
}
#endif

[shader("fragment")]
[earlydepthstencil]
FSOut main([[vk::location(0)]] float2 vUv,
           [[vk::location(1)]] float3 vNormalGL,
           [[vk::location(2)]] float3 vLitColor,
           [[vk::location(3)]] float4 vHighlight,
           [[vk::location(5)]] float3 vWorldPos,
           [[vk::location(6)]] nointerpolation float3 vMechSunDirGL,
           [[vk::location(7)]] nointerpolation int  vMechSunFound,
           [[vk::location(8)]] float3 vTangentGL,
           [[vk::location(9)]] nointerpolation uint vImportedMech,
           [[vk::location(10)]] nointerpolation uint vLegacyVehicle,
           [[vk::location(11)]] nointerpolation float vTangentW
#ifndef MECH_PREVIEW
           , [[vk::location(12)]] float4 vCurClip,
           [[vk::location(13)]] float4 vPrevClip,
           [[vk::location(14)]] nointerpolation float vDamage01
#endif
           )
{
    FSOut output;
    float3 Nshade = normalize(vNormalGL);
#ifndef MECH_PREVIEW
    // Before the discard below so the derivatives stay in uniform control flow.
    float3 dNx = ddx(Nshade), dNy = ddy(Nshade);
    float kernelVar = 0.25 * (dot(dNx, dNx) + dot(dNy, dNy));
#endif
    float3 rgb;
    float3 dvAlb = float3(0.5);
    if (uFrame.materialReady != 0) {
        // Service images expose a complete mip chain for regenerated paint.
        float4 tex_color = sampleMechMaterial(uRun.albedoAo & 65535u, vUv);
        if ((uRun.materialFlags & 1u) != 0u && tex_color.a < 0.5) discard;
        if ((vImportedMech & 1u) != 0u)
            tex_color.rgb = msh_importedAlbedo(tex_color.rgb, uFrame.shadeB.z, uFrame.shadeB.w);
        tex_color.rgb = dvAlbedo(tex_color.rgb);   // scene debug views: clay / lighting only
#ifndef MECH_PREVIEW
        if (dvMode() == 6) tex_color.rgb = mechDamageRamp(vDamage01);   // scene debug view "Mech damage": the damage, lit like paint
#endif
        dvAlb = tex_color.rgb;

        // Material inputs (SurfaceMaterial); the composition below is the lighting lane's.
        SurfaceMaterial surface = mechSurface(tex_color.rgb, Nshade, vImportedMech, (uRun.materialFlags & 1u) != 0u,
                                              vUv, vTangentGL, vTangentW, uFrame.shadeC);
        rgb = tex_color.rgb * vLitColor;
        rgb += vHighlight.rgb * vHighlight.a;
        if (uFrame.miscI.y >= 2 && vLegacyVehicle == 0u) {
        }
        if ((vImportedMech & 2u) != 0u)
            rgb *= surface.ao;
        Nshade = surface.normal;
#ifdef MECH_PREVIEW
        {
            // Mech-lab studio rig, fixed relative to the camera (the turntable spins the mech, not the lights):
            // neutral key upper-left, soft fill right, restrained rim, a sky/ground hemisphere ambient and a
            // procedural softbox environment for the specular term.
            float3 Vs = normalize(uFrame.cameraWorldPos.xyz - vWorldPos);
            float3 cf = normalize(uFrame.cameraWorldPos.xyz);
            // vWorldPos and Nshade are in the same Z-up MC2 frame as the mission pass.
            float3 cr = normalize(cross(float3(0.0, 0.0, 1.0), cf));
            float3 cu = cross(cf, cr);
            float3 Lk = normalize(-0.60 * cr + 0.70 * cu + 0.50 * cf);
            float3 Lf = normalize( 0.80 * cr + 0.05 * cu + 0.55 * cf);
            float3 Lr = normalize( 0.20 * cr + 0.55 * cu - 0.85 * cf);
            float3 albedo = tex_color.rgb;
            float nk = max(dot(Nshade, Lk), 0.0);
            float nf = max(dot(Nshade, Lf), 0.0);
            float nr = max(dot(Nshade, Lr), 0.0);
            float hemi = 0.5 + 0.5 * Nshade.z;
            float3 amb = lerp(float3(0.16), float3(0.42, 0.44, 0.48), hemi) * 0.65;
            // glslang folded the key and rim RGB scales before float32 conversion.
            float3 diff = amb + float3(0.85, 0.833, 0.8075) * nk
                            + float3(0.75, 0.80, 0.90) * 0.50 * nf
                            + float3(0.315, 0.3325, 0.35) * nr;
            rgb = albedo * diff;
            rgb += vHighlight.rgb * vHighlight.a;
            if ((vImportedMech & 2u) != 0u)
                rgb *= surface.ao;
            float ndv = clamp(dot(Nshade, Vs), 0.0, 1.0);
            float3 R = reflect(-Vs, Nshade);
            bool authoredOrm = (vImportedMech & 8u) != 0u;
            float rough = clamp(authoredOrm ? surface.roughness : uFrame.shadeA.z, 0.15, 0.9);
            // Stock textures without authored PBR roughness: paint should read as satin.
            if (vImportedMech == 0u) rough = max(rough, 0.60);
            float shin = clamp(2.0 / (rough * rough) - 2.0, 4.0, 400.0);
            float lobe = pow(max(dot(R, Lk), 0.0), shin) * 1.6
                       + pow(max(dot(R, Lr), 0.0), shin * 0.7) * 1.1
                       + pow(max(dot(R, Lf), 0.0), shin * 0.5) * 0.3;
            float3 envRefl = lerp(float3(0.05, 0.045, 0.04), float3(0.30, 0.34, 0.42), 0.5 + 0.5 * R.z);
            float fres = 0.05 + 0.95 * pow(1.0 - ndv, 5.0);
            // Authored ORM: f0-weighted (dielectric 0.04), so it keeps the original 2.0 scale; untextured stock paint 0.65.
            float3 f0 = authoredOrm ? lerp(float3(0.04), albedo, surface.metallic) : float3(1.0);
            rgb += f0 * (envRefl * (0.25 + fres) + float3(lobe)) * (0.10 + 0.25 * fres) * (authoredOrm ? 2.0 : 0.65);
        }
#endif


        // Ground vehicles retain their material response and receive shared local pools.
#ifndef MECH_PREVIEW
        if (uFrame.shadeA.y > 0.0 && vMechSunFound != 0 && (vLegacyVehicle == 0u || (vImportedMech & 8u) != 0u)) {
            bool isGlass = msh_isGlass(tex_color.rgb, uFrame.shadeB.x, uFrame.shadeB.y);
            if (uFrame.miscI.x != 0) {
                rgb = isGlass ? float3(0.0, 1.0, 0.0) : float3(0.15);
            } else {
                float3 V = normalize(uFrame.cameraWorldPos.xyz - vWorldPos);
                bool authored = (vImportedMech & 8u) != 0u;
                float3 f0 = authored ? lerp(float3(0.04), tex_color.rgb, surface.metallic) : float3(1.0);
                if (authored)
                    rgb += mechGgxSpecular(Nshade, V, vMechSunDirGL, tex_color.rgb, surface.metallic, surface.roughness, kernelVar, uFrame.shadeA.y) * uEnv.sunRelight.rgb;   // takes the sun keys' colour (1 without keys)
                else
                rgb += f0 * msh_blinnSpecular(Nshade, V, vMechSunDirGL, !authored && isGlass,
                                         authored ? surface.roughness : uFrame.shadeA.z, uFrame.shadeA.w, uFrame.shadeA.y);
            }
        }
#endif

#ifndef MECH_PREVIEW
        if (uFrame.poolI.x > 0) {
            rgb += tex_color.rgb * olp_objectPoolLight(vWorldPos, uFrame.poolI.x, uFrame.poolI.y,
                                                       uFrame.poolF.x, uFrame.poolF.y,
                                                       uFrame.poolI.z, uFrame.poolI.w,
                                                       uFrame.poolF.z, normalize(Nshade));
        }
#endif

        // World fog is applied once by the opaque pass; studio stays exempt.
    } else {
        // FLAT silhouette fill — the axis-swap / skinning proof (distinct hue vs props).
        rgb = float3(0.75, 0.45, 0.25) * (0.6 + 0.4 * vUv.y);
    }
#ifdef MECH_PREVIEW
    // Panel exposure (fogColorRGB.w; the world pass leaves it 0) + a Reinhard shoulder so
    // the spec sheen rolls off instead of clipping on the 8-bit panel target.
    rgb *= max(uFrame.fogColorRGB.w, 0.0) * 0.80; // Preview-only studio exposure.
    // ACES (Narkowicz fit) filmic curve.
    rgb = clamp((rgb * (2.51 * rgb + 0.03)) / (rgb * (2.43 * rgb + 0.59) + 0.14), 0.0, 1.0);
#endif
    float3 dvRgb;
    rgb *= 1.0 - uEnv.lightingParams.w * (0.10 + 0.12 * max(Nshade.z, 0.0));
    rgb = lerp(rgb, uEnv.hemiSky.rgb * float3(0.72, 0.79, 0.88),
              uEnv.nightState.w * smoothstep(0.5, 0.95, Nshade.z) * 0.55);
    if (dvUnlit(dvAlb, Nshade, dvRgb)) rgb = dvRgb;
    // glslang keeps these unused bindings and preview inputs in the raw
    // module. A zero mask preserves them without executing any extra reads.
    // spirv-opt removes this branch and keeps the descriptors.
    if ((uRun.materialFlags & 0u) != 0u) {
        rgb = gTexArr[0].Load(int4(0)).rgb;
#ifdef MECH_PREVIEW
        rgb += vLitColor + vMechSunDirGL + float(vMechSunFound) + float(vLegacyVehicle);
#else
        rgb += u_colormap.Load(int3(0)).rgb + u_cementArt.Load(int4(0)).rgb;
        rgb += moverShadowMap.Load(int3(0)).rgb + moverFrame.light.xyz + float(uC_cementWordsF[0]);
#endif
    }
    output.oColor = float4(rgb, 1.0);

    // GBuffer1: MC2/GL-world shading normal, a=0.0 (screen-shadow-eligible).
    output.oGBuffer1 = float4(Nshade * 0.5 + 0.5, 0.0);
#ifndef MECH_PREVIEW
    output.oMotion = (vPrevClip.w > 0.0 && vCurClip.w > 0.0) ? 0.5 * (vPrevClip.xy / vPrevClip.w - vCurClip.xy / vCurClip.w) : float2(0.0);
#endif
    return output;
}

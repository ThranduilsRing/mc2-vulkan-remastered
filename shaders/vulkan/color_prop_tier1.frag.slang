// VK-P11 STATIC-PROP COLOR — TIER-1 (parity) 2-output GBuffer FS.
// =============================================================================
// Co-writes props IN-PLACE into the SHARED scene GBuffer attachments (no side-image,
// no composite): the VK renderpass LOADs the GL-authored color(MRT0) + normal(MRT1)
// + shared depth, depth-tests GEQUAL reverse-Z, and only overwrites where the prop
// wins the depth test. No blend (opaque, colorWriteMask 0xF, a=1) — a winning prop
// fragment fully replaces the terrain GBuffer pixel exactly as the GL prop pass does.
//
//   location=0 lit color -> shared scene color (MRT0, RGBA16F).
//     Albedo multiplies the authored vertex light and shared mission environment.
//   location=1 GBuffer1    -> sceneNormalTex_ (MRT1, RGBA16F). BIT-ADJACENT to the GL
//                            producer static_prop.frag:657-661, which selects between
//                            TWO classes off the packet alpha-test bit:
//                              solid      rc_gbuffer1_screenShadowEligible_noSelfShadow(N)
//                                         = float4(normalize(N)*0.5+0.5, 0.25)
//                              alpha-test ..._noSelfShadow_alphaTest(N)
//                                         = float4(normalize(N)*0.5+0.5, 0.1875)
//                            ★N is the STUFF-SPACE (un-swapped) normal from the VS.
//                            Both are the static-prop shadow class (static-map shadow
//                            OK, no dynamic-cascade self-shadow); shadow_screen.frag
//                            gates rc_isStaticPropNoSelfShadow (0.1 < a <= 0.5), which
//                            matches both. 0.1875 exists ONLY so the default-OFF
//                            MC2_PROP_SHADOW_RECEIVE opt-in can exclude lattices.
//                            VK-GBUFFER1-CENSUS-1 made VK emit both; see main().
//
// ===== CENSUS WITNESS / DECOY -- DO NOT DELETE (VK-GBUFFER1-CENSUS-1) =========
// The next line is a COMMENT that quotes a complete, semicolon-terminated
// attachment-1 write whose value is deliberately NOT this shader's and is NOT in
// scripts/check-render-contract-gbuffer1.allowlist:
//
//     oGBuffer1 = float4(0.0, 0.0, 0.0, 0.9);
//
// scripts/check-render-contract-gbuffer1.sh asserts this file censuses to EXACTLY
// ONE attachment-1 write. If its `//` comment stripper ever breaks, this decoy is
// counted as code: the count becomes 2 AND the unlisted 0.9 value trips the
// forward ratchet, so the check fails LOUDLY instead of quietly scanning prose as
// if it were live code. A scanner that has gone blind reports a clean tree, which
// is indistinguishable from a correct one until someone trusts it.
// Deleting these lines, or adding a second real write here, fails the check.
// =============================================================================
struct StageInput {
    [[vk::location(0)]] float2 vUv;
    [[vk::location(1)]] float3 vFrontNormalStuff;
    [[vk::location(18)]] float3 vBackNormalStuff;
    [[vk::location(19)]] float3 vBackArgb;
    [[vk::location(20)]] nointerpolation float vLodBlend;
    [[vk::location(21)]] nointerpolation float3 vLodOrigin;
    [[vk::location(22)]] nointerpolation float3 vCoreGlow;   // WINDOWS-1221: night light of the lit-window core behind this leaf's glass
    [[vk::location(2)]] nointerpolation int vLayer;
    [[vk::location(3)]] float3 vFrontArgb; // VERTEX-BAKED lit color
    [[vk::location(4)]] nointerpolation int vLayerOn;  // alpha-ON albedo array layer (-1 = none)
    [[vk::location(5)]] nointerpolation float2 vUvScale;  // FENCE-UVSCALE-1: this packet's uvScaleX/Y
    [[vk::location(6)]] float3 vWorldPos;
    [[vk::location(8)]] nointerpolation float3 vSunColor;
    [[vk::location(9)]] nointerpolation float4 vHighlight;   // objective / selection highlight (static_prop.frag: c.rgb += rgb * a)
    [[vk::location(10)]] float3 vMaterialSeed;
    [[vk::location(12)]] nointerpolation float3 vMaterialSun;
    [[vk::location(13)]] nointerpolation uint vMaterialFlags;
    [[vk::location(14)]] float4 vTree;
    [[vk::location(15)]] nointerpolation uint2 vWindow;
    [[vk::location(16)]] nointerpolation uint3 vTeam;
    [[vk::location(17)]] nointerpolation uint vPacketIdx;
};
struct StageOutput {
    float4 oColor : SV_Target0;     // MRT0 lit color
    float4 oGBuffer1 : SV_Target1;  // MRT1 normal + shadow class
    uint oObjectId : SV_Target2;   // MRT2 R32_UINT object id (RenderWorld handle bits, 0 = background)
};

static float2 vUv;
static float3 vFrontNormalStuff;
static float3 vBackNormalStuff;
static float3 vBackArgb;
static float vLodBlend;
static float3 vLodOrigin;
static float3 vCoreGlow;
static int vLayer;
static float3 vFrontArgb;
static int vLayerOn;
static float2 vUvScale;
static float3 vWorldPos;
static float3 gDWx, gDWy;
static float3 vSunColor;
static float4 vHighlight;
static float3 vMaterialSeed;
static float3 vMaterialSun;
static uint vMaterialFlags;
static float4 vTree;
static uint2 vWindow;
static uint3 vTeam;
static bool frontFacing;

[[vk::constant_id(0)]] const int kBaseQuality = 2; // Potato / Low / Medium+High
// 1 = the opaque core pipeline: its packets have no per-packet alpha-test bit (an alpha-ON type's trunk is one) and
// are not fringe rows, so every discard below is dead for them. Compiling the discards out lets the driver run early Z.
[[vk::constant_id(2)]] const int kOpaqueOnly = 0;
[[vk::constant_id(10)]] const int kPlanarReflection = 0;
// 1 = the core depth pre-pass pipeline: the same discards and coverage cut as the colour pass, then no shading (colour writes are masked).
[[vk::constant_id(15)]] const int kDepthOnly = 0;
// 1 = the double-sided pipeline (cull none; the packet's material has kDoubleSided): back faces are shaded with the back-face lighting.
// 0 = the single-sided pipelines (CULL_BACK): only front faces reach the fragment shader, so there is no back-face branch or discard.
[[vk::constant_id(11)]] const int kTwoSided = 1;
[[vk::constant_id(12)]] const int kReflectCutDetail = 1;
[[vk::constant_id(13)]] const int kReflectCutPools = 1;
[[vk::constant_id(14)]] const int kReflectCutMovers = 1;
// MC2_TREE_SUN_RAY: the tree receivers' sun ray look. 0 = A (16-ray ring), 1 = B (one hard ray), 2 = C (movers only); kTreeSunNear = world units from the camera inside which A is kept.
[[vk::constant_id(21)]] const int kTreeSunRay = 0;
[[vk::constant_id(22)]] const int kTreeSunNear = 0;

// Per-frame UBO: generated from RenderCore/gpu_abi/GpuColorFrameUBO.h.
#include "include/retain_bindings.slang"
#include "include/color_frame_ubo_vk.slang"

// PROP-ARRAY-BUCKETS: each albedo group is one array per size bucket; vLayer / vLayerOn carry the bucket.
#include "include/prop_array_bucket.slang"
// VK-P11 STATIC-PROP MATERIAL: alpha-OFF albedo arrays (copy-once import).
[[vk::binding(3, 0)]] Sampler2DArray<float4> uAlbedo[PROP_ALPHA_ON_BUCKETS];
// VK-P11 STATIC-PROP MATERIAL alpha-ON: alpha-MIXED prop arrays (copy-once import of
// s_texArrayOn). Sampled with a 0.5 alpha-test discard, matching GL static_prop.frag.
[[vk::binding(6, 0)]] Sampler2DArray<float4> uAlbedoOn[PROP_ALPHA_ON_BUCKETS];

#define vNormalStuff ((kTwoSided == 0 || frontFacing) ? vFrontNormalStuff : vBackNormalStuff)
// OWNERFB-1218-LIGHT: static props (fences, quonsets, buildings) read near-black on their shaded sides; lift the baked lit colour toward
// white by uFrame.sway.y (MC2_LIGHT_LIFT), scaled by day so a night mission keeps its dark ambient.
float3 propAmbientLift(float3 lit) {
    float k = uFrame.sway.y * (1.0 - uEnv.nightState.z);
    return lit + k * (float3(1.0) - clamp(lit, float3(0.0), float3(1.0)));
}
#define vArgb propAmbientLift((kTwoSided == 0 || frontFacing) ? vFrontArgb : vBackArgb)

// This draw's PropPacket row (VS: packetBase + gl_DrawID); the packet table the include declares is read through it.
#include "include/prop_packet_vk.slang"
static PropPacket uPacket;

// PROP-COVERAGE-1: partial alpha (tree cards, fences, alpha-mixed buildings) is resolved by a two-pass
// draw, not by the Bayer 4x4 screen-door dither this island used to share with GL static_prop.frag. The
// stipple read as a fixed checkerboard over every partly covered texel (leaf edges, and at distance
// whole canopies and lattices, whose box-filtered mips average to mid alpha), and nothing in the VK
// chain (no MSAA, no TAA) resolves it.
//   core pass   (coverageFringePass 0): hard cutout at kCoverCut, opaque, writes depth and GBuffer1.
//   fringe pass (coverageFringePass 1): drawn after every core, alpha-tested packets only. The fragments
//     the core cut are alpha-blended over the scene with alpha a/kCoverCut (continuous at the cut);
//     the pipeline depth-tests without writing depth and masks GBuffer1, so a fringe never punches
//     a hole in what is behind it and never rewrites the normal or shadow class.
// The cut rises with the mip level: at mip 0 alpha is the authored cutout (crisp 0.5 edge); once
// the texture is minified, alpha is box-filtered COVERAGE (a chain-link fence at distance averages
// to ~0.5-0.7), and a 0.5 cut would turn it into a solid slab -- so minified partial coverage goes
// to the blended fringe at close to its true alpha instead.
static const float kCoverMin = 0.02;   // below this a fringe is invisible; skip the blend
float propCoverage(float a, float lod) {
    // Leaves are masked surfaces, not translucent cards. The same cut applies
    // to stock, imported and coarse foliage; transmission is lighting below.
    if (vTree.y > 0.5) {
        if (uPacket.coverageFringePass != 0 || a < (1.0 / 3.0)) discard;
        return 1.0;
    }
    // Mode 2 uses this same LOD-aware coverage; only its fringe scheduling
    // differs (after vegetation). A fixed cutoff loses minified wire entirely.
    // Canopies retain depth-writing leaf cores against bright sky at every mip.
    float cut = lerp(0.5, 0.9, clamp(lod * 0.5, 0.0, 1.0));
    if (uPacket.coverageFringePass == 0) {
        if (a < cut) discard;
        return 1.0;
    }
    if (a >= cut || a < kCoverMin) discard;
    return a / cut;
}
#include "../include/axis.slang"

// Night light pools: CPU copy of the GL binding-28 pool array (GpuTerrainLight, 48B), the same set GL static_prop.frag reads.
#define MC2_OBJECT_TERRAIN_GRID 1
#define MC2_OBJECT_SHORT_POOL (kBaseQuality == 2)
#include "include/terrain_frame_vk_set1.slang"
#include "include/one_sun_vk.slang"
[[vk::constant_id(20)]] const int kDebugViewSpec = 1;
#define DV_ENABLED (kDebugViewSpec != 0)
#include "terrain/debug_view.slang"   // before rt_sun_shadow.slang: a hidden category drops out of the sun ray's instance mask
#ifdef MC2_RT_SUN_SHADOWS
#define MC2_SUN_TLAS_SET 2
#define MC2_RT_RAY_CENSUS_PASS 2   // TT-0 census pass id: tree receivers (rt_ray_census.glsl; inert unless MC2_RT_RAY_CENSUS)
#include "include/rt_sun_shadow.slang"   // mechs are not in the raster mover map: the sun ray traces them, as on the terrain
#endif
[[vk::binding(14, 0)]] Sampler2DShadow uTreeObjectMap;
#include "../include/object_light_pool.slang"

// GL static_prop.frag's pool term: albedo-modulated additive pool light at the MC2-frame world position.
float3 propPoolLight(float3 albedo) {
    if ((kPlanarReflection != 0 && kReflectCutPools != 0 && uEnv.nightState.z <= 0.0) || uFrame.poolI.x <= 0) return float3(0.0);
    float3 olpNormal = normalize(vNormalStuff + float3(1e-6));
    return albedo * olp_objectPoolLight(vWorldPos, uFrame.poolI.x, uFrame.poolI.y,
                                        uFrame.poolF.x, uFrame.poolF.y,
                                        uFrame.poolI.z, uFrame.poolI.w,
                                        uFrame.poolF.z, olpNormal);
}

#include "include/prop_sh_l2.slang"
#include "include/prop_material_vk.slang"
#include "include/prop_lighting_compat_vk.slang"

static float gTreeShadowBias = 3.0/65535.0;
static float gTreeShadowNormalOffset = 0.25;   // world units the shadow lookup steps along the normal; bark (bit 128) uses a few shadow-map texels, a thin trunk is otherwise inside its own map texels
float treeVisibility(float3 N) {
    float visibility = kPlanarReflection != 0 && kReflectCutMovers != 0 ? 1.0 : moverVisibility(vWorldPos, N);
    if (uFrame.poolF.w > 1.0 && uT.enableShadows != 0) {
        float4 p = mul(transpose(uT.staticLightSpaceMatrix), float4(vWorldPos + N * gTreeShadowNormalOffset, 1.0));
        float3 q = p.xyz / p.w; q.xy = q.xy * 0.5 + 0.5;
        if (all(q == clamp(q,0.0,1.0))) {
            float4 taps = shadowGather(uTreeObjectMap, q.xy, q.z - gTreeShadowBias);
            float2 f = frac(q.xy * float2(shadowMapSize(uTreeObjectMap)) - 0.5);
            visibility = min(visibility, lerp(lerp(taps.w,taps.z,f.x),lerp(taps.x,taps.y,f.x),f.y));
        }
    }
#ifdef MC2_RT_SUN_SHADOWS
    // The ray returns [0,1]: where raster visibility is already 0 it cannot change the result, so skip the trace.
    RT_CENSUS_IF(!(visibility > 0.0) && kPlanarReflection == 0 && uT.enableShadows != 0, RT_CENSUS_TREE_RASTER_ZERO);
    if (visibility > 0.0 && kPlanarReflection == 0 && uT.enableShadows != 0) {
        int rayMode = (kTreeSunRay != 0 && kTreeSunNear > 0 && distance(vWorldPos, uFrame.cameraWorldPos.xyz) < float(kTreeSunNear)) ? 0 : kTreeSunRay;
        visibility = min(visibility, rayMode == 0 ? rtMoverSunVisibility(vWorldPos, N, moverFrame.sun.xyz) : rtTreeSunVisibility(vWorldPos, N, moverFrame.sun.xyz, rayMode));
    }
#endif
    return visibility;
}
// Isotropic mip level (texels) of a UV footprint: the coverage cut must follow the box-filtered alpha the footprint averages,
// not the finer level an anisotropic sampler picks along the short axis (that kept minified fences opaque: slabs).
float propIsoLod(float2 gx, float2 gy, float2 ts) {
    gx *= ts; gy *= ts;
    return max(0.5 * log2(max(max(dot(gx, gx), dot(gy, gy)), 1e-12)), 0.0);
}
// Gradients with the same isotropic footprint: an anisotropic sampler then filters exactly like trilinear (tree canopy alpha).
void propIsoGrad(inout float2 gx, inout float2 gy, float2 ts) {
    float rho = exp2(propIsoLod(gx, gy, ts));
    gx = float2(rho / ts.x, 0.0); gy = float2(0.0, rho / ts.y);
}
[shader("fragment")]
StageOutput main(StageInput input, bool isFront : SV_IsFrontFace) {
    StageOutput output = {};
    vUv = input.vUv;
    vFrontNormalStuff = input.vFrontNormalStuff;
    vBackNormalStuff = input.vBackNormalStuff;
    vBackArgb = input.vBackArgb;
    vLodBlend = input.vLodBlend;
    vLodOrigin = input.vLodOrigin;
    vCoreGlow = input.vCoreGlow;
    vLayer = input.vLayer;
    vFrontArgb = input.vFrontArgb;
    vLayerOn = input.vLayerOn;
    vUvScale = input.vUvScale;
    vWorldPos = input.vWorldPos;
    vSunColor = input.vSunColor;
    vHighlight = input.vHighlight;
    vMaterialSeed = input.vMaterialSeed;
    vMaterialSun = input.vMaterialSun;
    vMaterialFlags = input.vMaterialFlags;
    vTree = input.vTree;
    vWindow = input.vWindow;
    vTeam = input.vTeam;
    frontFacing = isFront;
    // Preserve the shared terrain cement slots, never sampled by a prop.
    if (retainUnusedBindings()) {
        output.oColor = u_cementArt.Load(int4(0)) + float(uC_cementWordsF[0]);
        return output;
    }
    // Every derivative before the first discard, in uniform control flow.
    float2 uvGradX = ddx(vUv * vUvScale), uvGradY = ddy(vUv * vUvScale);
    gDWx = ddx(vWorldPos); gDWy = ddy(vWorldPos);   // leaf seen side (lab bit 128): true face normal from the screen derivatives, before any discard
    // Specular AA (player option PropSpecularAA, bit 8 of cameraWorldPos.w clears it): screen-space normal variance for propAuthoredColor.
    float3 geomN = normalize(vNormalStuff + float3(1e-6));
    float3 dNx = ddx(geomN), dNy = ddy(geomN);
    float kernelVar = (int(uFrame.cameraWorldPos.w) & 256) != 0 ? 0.0 : 0.25 * (dot(dNx, dNx) + dot(dNy, dNy));
    if (abs(vLodBlend) >= 2.0) {
        // Pixel-sized cells anchored to the instance's projected origin. A pan
        // translates both ends equally; both LODs share the origin and seed.
        float4 p = mul(transpose(uFrame.worldToClipGL), float4(vWorldPos, 1.0));
        float4 anchor = mul(transpose(uFrame.worldToClipGL), float4(vLodOrigin, 1.0));
        float2 ndc = p.xy / p.w;
        float2 key = floor((ndc - anchor.xy / anchor.w) / max(fwidth(ndc), float2(1e-7)));
        key += float2(vWindow.y & 65535u, vWindow.y >> 16);
        float rank = frac(52.9829189 * frac(dot(key, float2(0.06711056, 0.00583715))));
        float blend = abs(vLodBlend) - 2.0;
        if (vLodBlend > 0.0 ? rank >= blend : rank < blend) discard;
    }
    if (kPlanarReflection != 0 && vWorldPos.z < uT.shorelineWaterElev) discard;
    if (dvHidden(vTree.y > 0.5 ? DV_TREES : DV_PROPS)) discard;   // scene debug view: trees / props hidden
    int4 packet = packetHalf(input.vPacketIdx, 1u);
    uPacket.packetAlphaTest = packet.x;
    uPacket.coverageFringePass = packet.y & 1;
    // WINDOWS-1221: above the fringe bit, the packet's night glass mask layer + 1 in its albedo bucket (prop_lit_core.h packFringeGlass).
    // Only a leaf with a lit core behind it and a packet with a mask layer samples it; every other fragment's weight is exactly 0.
    const int glassLayer = (packet.y >> 1) - 1;
    const bool sampleGlass = glassLayer >= 0 && any(vCoreGlow > 0.0);
    uPacket.materialId = packet.z;
    uPacket.objectId = packet.w;

    float3 rgb;
    float3 materialAlbedo = float3(0);
    float3 poolLight = float3(0);
    bool haveAlbedo = false;
    float glassWeight = 0.0;   // the filled-glass fraction under this fragment, from the packet's own mask layer (WINDOWS-1221)
    float materialAO = 1.0;
    float3 outputNormalStuff = vNormalStuff;
    // VK-GBUFFER1-CENSUS-1: which GBuffer1 shadow CLASS this fragment belongs to.
    // Set true by the alpha-ON branch below -- see the output.oGBuffer1 write at the end
    // of main() for why the distinction exists and what its granularity is.
    bool alphaTestClass = false;
    float cover = 1.0;   // PROP-COVERAGE-1 blend alpha (1 in the core pass)
    if (uFrame.materialReadyOn != 0 && vLayerOn >= 0) {
        alphaTestClass = true;
        // ALPHA-ON group (alpha-MIXED buildings): sample the alpha-ON array and apply the
        // SAME 0.5 alpha-test discard the GL producer uses (static_prop.frag:236:
        // (materialFlags & ALPHA_TEST_BIT) && tex_color.a < 0.5 -> discard). A discarded
        // fragment leaves the LOADed terrain GBuffer pixel untouched (in-place co-write).
        // Explicit LOD from the sub-region-scaled UV gradients, not clamped above: GL samples the deep box-filtered mips too, whose averaged alpha
        // the Bayer dither below turns into the see-through stipple of thin lattices (hex props, fences) at distance; a level-1 clamp
        // kept the lattice bars opaque and dark where GL reads see-through.
        // FENCE-UVSCALE-1: the crop to this packet's sub-region of the group's max-dims layer mirrors GL's
        // `frac(v_uv) * float2(uvScaleX, uvScaleY)`.
        float2  uvSampledOn = frac(vUv) * vUvScale;
        const int bucketOn = propBucketOf(vLayerOn);
        float2  tsOn = uFrame.albedoExtent[bucketOn].zw;
        float lodOn = propIsoLod(uvGradX, uvGradY, tsOn);
        // Gradient sampling so the player's prop anisotropy applies; tree cards keep the isotropic footprint (canopy alpha unchanged).
        float2 gxOn = uvGradX, gyOn = uvGradY;
        if (vTree.y > 0.5) propIsoGrad(gxOn, gyOn, tsOn);
        float4 texc = uAlbedoOn[NonUniformResourceIndex(bucketOn)].SampleGrad(float3(uvSampledOn, float(propBucketLayer(vLayerOn))), gxOn, gyOn);
        if (sampleGlass) glassWeight = uAlbedoOn[NonUniformResourceIndex(bucketOn)].SampleGrad(float3(uvSampledOn, float(glassLayer)), gxOn, gyOn).r;
        // kOpaqueOnly: an opaque packet of an alpha-mixed type (a trunk): same sample, light floor and class, no cut.
        // An opaque packet routed to the alpha core list for ordering (after an alpha-tested one) samples uncut too.
        if (kOpaqueOnly == 0 && uPacket.packetAlphaTest != 0) cover = propCoverage(texc.a, lodOn);   // PROP-COVERAGE-1 (replaces the Bayer screen-door dither)
        // ★VK-FLIP-FIELD-REPORT-1 BLACK-FENCE FIX: the alpha-ON group is the ALPHA_TEST
        // class (tree cards / fences / foliage). GL static_prop.frag:339 floors their lit
        // color at max(litRgb, float3(0.5)) so the dark, light-facing-falloff side doesn't
        // read pure black. VK omitted this -> alpha-test fences/cards rendered BLACK. Apply
        // the SAME floor verbatim before multiplying the albedo.
        materialAlbedo = dvAlbedo(texc.rgb); haveAlbedo = true;
        rgb = materialAlbedo * max(vArgb, float3(lerp(0.5, 0.33, uEnv.nightState.z)));   // night: one dim floor shared with every static prop (below)
        rgb += vHighlight.rgb * vHighlight.a;
    } else if (uFrame.materialReady != 0 && (vLayer >= 0 || propHasObjectAlbedo(uPacket.materialId))) {
        // ALPHA-OFF group. Real albedo texture (GL_REPEAT restored via frac, then
        // cropped to this packet's sub-region -- FENCE-UVSCALE-1, mirrors GL's
        // static_prop.frag:206 `frac(v_uv) * float2(uvScaleX, uvScaleY)` verbatim;
        // uvScale defaults to 1.0 for the common single-texture types so this is a
        // no-op there).
        const int bucketOff = vLayer >= 0 ? propBucketOf(vLayer) : 0;
        const float2 tsOff = uFrame.albedoExtent[bucketOff].xy;
        float2 gxOff = uvGradX, gyOff = uvGradY;
        if (vTree.y > 0.5) propIsoGrad(gxOff, gyOff, tsOff);   // tree cards: isotropic, as for the alpha-ON group
        const float2 uvSampledOff = frac(vUv) * vUvScale;
        float4 texOff = vLayer >= 0 ? uAlbedo[NonUniformResourceIndex(bucketOff)].SampleGrad(float3(uvSampledOff, float(propBucketLayer(vLayer))),
                                               gxOff, gyOff) : float4(1.0);
        float3 albedo = texOff.rgb;
        if (sampleGlass && vLayer >= 0)
            glassWeight = uAlbedo[NonUniformResourceIndex(bucketOff)].SampleGrad(float3(uvSampledOff, float(glassLayer)), gxOff, gyOff).r;
        float3 objectAlbedo;
        if (propAlbedoOverride(uPacket.materialId, objectAlbedo)) albedo = objectAlbedo;
        albedo = dvAlbedo(propTeamTint(uPacket.materialId, albedo, vTeam));
        materialAlbedo = albedo; haveAlbedo = true;

        // GL DEFAULT PROP MODEL (static_prop.frag:346): tex_color * v_argb, where v_argb
        // is the VERTEX-BAKED lit color (base_light seed + ambient + sun*NdotL). NOT PBR.
        // Night lift: buildings and pads read instead of going pitch black. The lift fades out by twice its own size
        // (smoothly, not a flat max floor), so the dark sides keep their gradient and the form they had.
        float3 nightLift = float3(0.2 * uEnv.nightState.z);
        rgb = albedo * (vArgb + nightLift * (float3(1.0) - smoothstep(float3(0.0), 2.0 * nightLift + 1e-5, vArgb)));
        // A packet GL alpha-tests although its type sits in the alpha-OFF group (its texture's alpha flag is set after the arrays
        // were built, e.g. the hex lattice props): GL's dither discard, its alpha-test light floor and its alpha-test shadow class.
        if (kOpaqueOnly == 0 && uPacket.packetAlphaTest != 0) {
            cover = propCoverage(texOff.a, vLayer >= 0 ? propIsoLod(uvGradX, uvGradY, tsOff) : 0.0);   // PROP-COVERAGE-1
            rgb = albedo * max(vArgb, float3(lerp(0.5, 0.33, uEnv.nightState.z)));
            alphaTestClass = true;
        }
        rgb += vHighlight.rgb * vHighlight.a;
    } else {
        // Fail-soft flat teal placeholder. IN-PLACE opaque write.
        rgb = float3(0.35, 0.62, 0.68) * (0.6 + 0.4 * vUv.x);
    }
    // PROP-COVERAGE-1: an opaque (non-alpha-tested) fragment belongs to the core pass only.
    if (kOpaqueOnly == 0 && uPacket.coverageFringePass != 0 && !alphaTestClass) discard;
    if (kDepthOnly != 0) return output;
    // One pool walk for both albedo groups (was inlined once per branch), after the fringe discard:
    // halves the shader's code and skips the walk for fragments the fringe pass drops.
    if (haveAlbedo) {
        poolLight = propPoolLight(float3(1));
        rgb += materialAlbedo * poolLight;
    }
    bool treeMaterial = haveAlbedo && vTree.y > 0.5;
    float3 treeDbg = float3(0.0); bool treeDbgOn = false;   // FOLIAGE-LIGHT lab: MC2_TREE_LIGHT >> 8 shows one lighting term
    // Low/Potato reuse the VS's existing SH + sun + authored-light result.
    // Re-evaluating diffuse material lighting per fragment wastes the 24-EU budget.
    if (haveAlbedo && uPacket.materialId >= 0 && uPacket.materialId < propMaterialCount()) {
        if (kBaseQuality == 2) {
            float materialCoverage;
            SurfaceMaterial surface = propSurface(uPacket.materialId, materialAlbedo, materialCoverage, !treeMaterial);
            if (materialCoverage > 0.0) {
                materialAO = lerp(1.0, surface.ao, materialCoverage);
                if (!treeMaterial) rgb = lerp(rgb, propAuthoredColor(surface, alphaTestClass,
                              propHasAuthoredOrm(uPacket.materialId), poolLight, kernelVar), materialCoverage);
                outputNormalStuff = lerp(vNormalStuff, renderToMc2(surface.normal), materialCoverage);
            }
        }
        // Detail-map coverage cannot turn off an authored lamp surface.
        if (uPropMaterials[uPacket.materialId].metadata.x == SURF_CLASS_EMISSIVE && (vMaterialFlags & 3u) == 0u)
            rgb = propAddWindowEmission(rgb, propDecodeColor(materialAlbedo) * uEnv.nightState.z);
    }
    // WINDOWS-1221: the original draws a lit-window core untextured in its window colour and shows it through the wall's window holes.
    // BUILDING-GLASS-1 fills those holes with dark glass (its own mask layer, glassWeight above), so at night the glass of a building with a lit core takes
    // the core's light, and the core itself drops the dark glass texture. By day neither branch runs (vCoreGlow is zero, nightFactor 0).
    if (sampleGlass) rgb = lerp(rgb, max(rgb, vCoreGlow), glassWeight);
    if ((vMaterialFlags & 3u) == 2u && (uEnv.nightState.x != 0.0 || uEnv.nightState.y > 1e-4)) rgb = vArgb;
    // Self-lit card: the albedo itself is the light (marker set by the vertex shader), whatever the material pass did.
    if (haveAlbedo && vMaterialSeed.r > 1.5) rgb = materialAlbedo * 1.5;
    if (treeMaterial) {
        bool foliage = uPacket.packetAlphaTest != 0;
        const int tlBits = int(uFrame.sway.z + 0.5) & 16777215;   // FOLIAGE-LIGHT lab
        float baseBlend = clamp((1.0 - vTree.y) * 2.5, 0.0, 1.0);   // root plate / flare: see color_prop_tier1.vert
        if ((tlBits & 128) != 0) baseBlend = 0.0;   // plain model: no ground blend on the root plate, the texel is the albedo
        // The ground plate's authored normals do not face the sky: light it as the ground it lies on.
        outputNormalStuff = normalize(lerp(outputNormalStuff, renderToMc2(float3(0.0, 0.0, 1.0)), baseBlend));
        float3 N = normalize(mc2ToRender(outputNormalStuff));
        bool gSeenBack = false;
        if (foliage && (tlBits & 128) != 0) {   // a leaf shows the side the viewer sees: face normal from the derivatives, turned to the viewer; the shading normal follows it (Cycles turns the normal the same way)
            float3 Ng = normalize(cross(gDWx, gDWy) + float3(1e-12));
            float3 Vw = uFrame.cameraWorldPos.xyz - vWorldPos;
            if (dot(Ng, Vw) < 0.0) Ng = -Ng;
            if (dot(N, Ng) < 0.0) { N = -N; gSeenBack = true; }
            if ((tlBits & 8388608) != 0) N = Ng;   // lab test: light with the face normal
        }
        float3 Lauth = mul(oneSunAuthFromLive(), uEnv.sunDirLive.xyz);   // authored sun direction (one-sun rule)
        float3 L = Lauth / max(length(Lauth),1e-6);
        float2 uv = float2((vWorldPos.x-uT.atlasTopLeftX)*uT.atlasOneOverWorldUnits,
                       (uT.atlasTopLeftY-vWorldPos.y)*uT.atlasOneOverWorldUnits);
        float3 macro = u_colormap.SampleLevel(uv,0.0).rgb;
        float3 tint = macro / max(dot(macro,float3(0.299,0.587,0.114)),0.01);
        float3 treeAlbedo = lerp(materialAlbedo, macro * 0.85, 0.85 * baseBlend);
        float3 albedo = propDecodeColor(treeAlbedo * lerp(float3(1),tint,(tlBits & 1024) != 0 ? 0.0 : 0.25));   // bit 1024: no 25 % terrain hue on the tree albedo (the root plate keeps its ground blend)
        if ((tlBits & 4096) != 0 && foliage) {   // bit 4096: brown, dark stock leaf texels take the ground's green hue at 1.6x luminance
            float lum = dot(albedo, float3(0.299, 0.587, 0.114));
            float brown = smoothstep(0.0, 0.2, (albedo.r - albedo.g) / max(albedo.r + albedo.g, 1e-3));
            float3 hue = pow(tint / max(dot(tint, float3(0.299, 0.587, 0.114)), 1e-3), float3(2.2));
            albedo = lerp(albedo, lum * 1.6 * hue, brown * 0.85);
        }
        if ((tlBits & 16384) != 0 && foliage) {   // bit 16384: each tree its own tint and brightness, seeded by where it stands (fresh green, olive, yellow-brown)
            float2 sd = floor(vLodOrigin.xy * 0.5);
            float h1 = frac(sin(dot(sd, float2(12.9898, 78.233))) * 43758.5453);
            float h2 = frac(sin(dot(sd, float2(39.3468, 11.135))) * 24634.6345);
            albedo *= lerp(float3(1.07, 1.02, 0.82), float3(0.96, 1.02, 0.95), h1) * lerp(0.9, 1.1, h2);   // yellow-green .. green, never blue; a third of the first try
        }
        if ((tlBits & 65536) != 0 && (tlBits & 128) == 0 && !foliage) albedo *= lerp(2.4, 1.0, baseBlend);   // bit 65536: bark about 0.1 linear (Poly Haven bark reads 0.1-0.2, ours 0.04); eased into the root plate (a hard step at the flare line before)
        float3 sh[9]; for (int k=0;k<9;++k) sh[k]=uEnv.shDiffuse[k].xyz;
        // The environment carries the unrotated probe. Evaluate it in the sun's
        // frame so its strong directional sky fill agrees with the shadow map.
        float3 skyNormal = normalize(outputNormalStuff);
        float2 sunAxis = float2(-L.x, L.y), probeAxis = float2(sh[3].r, sh[2].r);
        if (dot(sunAxis,sunAxis) > 1e-8 && dot(probeAxis,probeAxis) > 1e-8) {
            // Relative unit axes give the same rotation without per-fragment trigonometry.
            float invLengths = rsqrt(dot(sunAxis,sunAxis) * dot(probeAxis,probeAxis));
            float c = dot(sunAxis,probeAxis) * invLengths;
            float s = (sunAxis.y*probeAxis.x - sunAxis.x*probeAxis.y) * invLengths;
            skyNormal.xz = mul(glsl_mat2(c,-s,s,c), skyNormal.xz);
        }
        float sunGain = 1.0;
        if ((tlBits & 64) != 0 && uFrame.iblShStrength > 0.0) { sunGain = shProbeSunGain(sh, propDecodeColor(vMaterialSun), L.z); shRemoveProbeSun(sh); }   // bit 64: the sun only once
        float3 ambient = uFrame.iblShStrength > 0.0 ? evalShL2(skyNormal,sh)*uFrame.iblShStrength : float3(0);
        // Thin leaves scatter sky irradiance from both sides. Keep the front
        // lobe dominant so crown normals still describe the canopy's shape.
        if (foliage && uFrame.iblShStrength > 0.0)
            ambient = (max(ambient, float3(0)) + 0.25 * max(evalShL2(-skyNormal,sh), float3(0)) * uFrame.iblShStrength) / 1.25;
        if ((tlBits & 8192) != 0) {   // bit 8192: the sky is the mission ambient the ground and mechs use (hemisphere, no probe sun, no cold SH tint)
            float3 hemi = uEnv.hemiSky.rgb * uEnv.ambRelight.rgb * lerp(0.5, 1.0, clamp(0.5 + 0.5 * N.z, 0.0, 1.0)) * 3.14159265;
            ambient = foliage ? hemi * lerp(0.8, 1.0, clamp(0.5 + 0.5 * N.z, 0.0, 1.0)) : hemi * lerp(0.8, 1.0, baseBlend);   // bark in shade does not get the full sky
            if (foliage && (tlBits & 128) != 0) ambient = uEnv.hemiSky.rgb * uEnv.ambRelight.rgb * 3.14159265 * (((tlBits & 8388608) != 0) ? 1.0 : clamp(0.5 + 0.5 * N.z, 0.0, 1.0));   // plain leaf (128; baked 8388608: the baked openness already holds the facing): the open dome's cosine irradiance of the seen side, no 0.5 / 0.8 floors (a leaf facing the ground sees no sky)
        }
        // Crown normals describe the canopy volume: keep the terrain sun's side.
        // Backlit leaves receive transmission and sky fill below.
        float wrap = foliage ? max((dot(N,L)+0.5)/1.5,0.0) : max(dot(N,L),0.0);
        float transmission = foliage ? 0.25*max(dot(-N,L),0.0) : 0.0;
        float3 direct = propDecodeColor(vMaterialSun) * (sunGain * propNightSunWeight(wrap, N) + transmission * propNightDirectShare());
        float3 leafGlow = float3(0.0);
        if ((tlBits & 256) != 0 && foliage) {   // bit 256: thin leaves pass 40 % of the sun, yellow-green, through a thinner shadow of their own
            direct = propDecodeColor(vMaterialSun) * sunGain * propNightSunWeight(wrap, N);
            leafGlow = propDecodeColor(vMaterialSun) * float3(0.85, 1.0, 0.45) * (0.4 * max(dot(-N, L), 0.0) * propNightDirectShare());
        }
        if ((tlBits & 1048576) != 0 && foliage) {   // bit 1048576: light from behind, the leaf model of NVIDIA's open forest demo (vk_forest_ray_tracing, bsdf_functions.h; Apache-2.0, NVIDIA copyright): constants and form only, our own code
            // baseColor * tint(0.85,1.35,0.45) * scatter * S * sun, scatter = mix(0.25,1,pow(max(dot(L,-N),0),1.5)), S = 0.38 * mix(1.5,0.3,t*t), t = 0.5 here.
            // Their sun term has no 1/pi, ours does (albedo * irradiance / pi): the factor pi keeps the lit-side : back-side ratio.
            direct = propDecodeColor(vMaterialSun) * sunGain * propNightSunWeight(wrap, N);
            float scatter = lerp(0.25, 1.0, pow(max(dot(L, -N), 0.0), 1.5));
            leafGlow = propDecodeColor(vMaterialSun) * float3(0.85, 1.35, 0.45) * (scatter * ((tlBits & 4194304) != 0 ? 0.2 : 0.456) * 3.14159265 * (1.0 - smoothstep(0.0, 0.25, dot(N, L))) * propNightDirectShare());
        }
        if ((tlBits & 2097152) != 0 && foliage) direct *= float3(1.08, 1.0, 0.78);   // bit 2097152: sunlit leaves warm yellow-green
        // SH contains irradiance. Apply the same diffuse BRDF as other props;
        // clamping to albedo flattened every sufficiently lit leaf to one colour.
        // The root plate sits on the ground: it takes the terrain's lighting (full sky, real sun visibility, no forest
        // bake floor) so it matches the ground around it instead of reading as a black patch under the canopy.
        float forestSky = lerp(vTree.z, 1.0, baseBlend);
        float vis = (vTree.w < 1.0 || baseBlend > 0.0 || (tlBits & 8) != 0) ? treeVisibility(N) : 1.0;
        float sunFactor = lerp(vTree.w*lerp(vis, 1.0, vTree.w), vis, baseBlend); // above the baked shadow line the crown is lit
        if ((tlBits & 8) != 0) sunFactor = lerp(vTree.w * vis, vis, baseBlend);   // bit 8: the volume/bake term and the shadow map each count once
        float skyOcc = vTree.x*materialAO*forestSky;
        if ((tlBits & 512) != 0) skyOcc = (tlBits & 2) != 0 ? vTree.x : forestSky;   // bit 512: one sky factor, not three
        if ((tlBits & 131072) != 0 && foliage) ambient *= 1.3;   // calibration probes: sky x1.3, sun x2 (ground reads 0.9 of its albedo in the sun, crowns 0.3)
        if ((tlBits & 262144) != 0) direct *= ((tlBits & 4194304) != 0 ? 4.5 : 2.6);   // 4194304 = candidate B: sun gain 4.5, leaf glow x0.44, inner crown sky 0.08 (see L/SUMMARY.md)
        float3 irradiance = incidentLight(max(ambient,float3(0))*skyOcc, direct, float3(1), sunFactor);
        irradiance += leafGlow * lerp(sunFactor, 1.0, 0.35);
        if ((tlBits & 2048) != 0) irradiance = incidentLight(max(evalShL2(float3(0.0, 1.0, 0.0), sh), float3(0)) * uFrame.iblShStrength, direct, float3(1), 1.0);   // test: constant unshadowed ambient
        if (DV_ENABLED && dvMode() >= 7) {   // scene debug views 7..12: the light parts of this tree fragment
            float3 gIrr = max(evalShL2(float3(0.0, 1.0, 0.0), sh), float3(0)) * uFrame.iblShStrength
                        + propDecodeColor(vMaterialSun) * max(L.z, 0.0) * 0.5 * (1.0 - uEnv.nightState.z);
            gDvSun = (direct * sunFactor + leafGlow * lerp(sunFactor, 1.0, 0.35)) / 3.14159265;
            gDvSky = max(ambient, float3(0)) * skyOcc / 3.14159265;
            gDvBounce = propDecodeColor(macro) * gIrr * (0.5 - 0.5 * N.z) * 0.5 / 3.14159265;
            gDvStored = float3(vTree.w);
            gDvLive = float3(dvMode() == 11 ? treeVisibility(N) : 1.0);
            gDvOcc = float3(skyOcc);
            gDvLightKnown = true;
        }
        if ((tlBits & 16) != 0) {   // bit 16: one ground bounce from the terrain colour under the tree
            float3 groundIrr = max(evalShL2(float3(0.0, 1.0, 0.0), sh), float3(0)) * uFrame.iblShStrength
                             + propDecodeColor(vMaterialSun) * max(L.z, 0.0) * 0.5 * (1.0 - uEnv.nightState.z);
            irradiance += propDecodeColor(macro) * groundIrr * (0.5 - 0.5 * N.z) * 0.5;
        }
        // Mission SH already carries the night sky. A second fixed fill overwhelms
        // that dim ambient on lighter foliage, independently of the mission light.
        if ((tlBits & 128) != 0) {   // bit 128: plain leaf light, the ground's units (albedo * (sky + sun), no 1/pi): sky (bit 8192 hemisphere) * crown-depth openness; sun * shadow ray * (reflected + transmitted)
            const float transShare = foliage ? 0.3 : 0.0;   // the share of sunlight a leaf passes to the far side (Cycles reference leaf 0.3); the near side reflects the albedo
            float c = dot(N, L);
            float3 sunC = propDecodeColor(vMaterialSun);
            float3 plainDirect = sunC * propNightDirectShare() * ((foliage && (tlBits & 8388608) != 0 ? 1.0 - transShare : 1.0) * max(c, 0.0) + transShare * max(-c, 0.0));   // baked leaf: Cycles reference = (1 - t) * diffuse + t * translucent: the near side reflects 0.7, not 1
            if (!foliage) {   // bark: step out by 2 shadow-map texels (the map's world texel from its matrix), or a thin trunk shadows itself (dark speckle)
                float4x4 lsT = transpose(uT.staticLightSpaceMatrix);
                gTreeShadowNormalOffset = max(0.25, 2.0 / (0.5 * float(shadowMapSize(uTreeObjectMap).x) * max(length(lsT[0].xyz), 1e-6)));
            }
            if (foliage) {   // lab tests with 128 (these bits mean something else without it): 2048 leaf shadow step 0.05, 65536 step 0, 262144 depth bias 0
                if ((tlBits & 2048) != 0) gTreeShadowNormalOffset = 0.05;
                if ((tlBits & 65536) != 0) gTreeShadowNormalOffset = 0.0;
                if ((tlBits & 262144) != 0) gTreeShadowBias = 0.0;
            }
            float vis = (tlBits & 8) != 0 ? 1.0 : treeVisibility(N);   // bit 8 with 128: lab test, no shadow
            float openSky = vTree.x;
            float3 bakedBounce = float3(0.0);
            if ((tlBits & 8388608) != 0 && foliage) { openSky = gSeenBack ? lerp(vTree.z, vTree.x, transShare) : lerp(vTree.x, vTree.z, transShare);   // seen side (1 - t) + far side through the leaf (t) bakedBounce = float3(max(vTree.y - 1.0, 0.0)); }   // baked: openness of the seen side; vTree.y - 1 = bounced light inside the crown + from the ground
            vTree.x = openSky;
            irradiance = (max(ambient, float3(0)) / 3.14159265) * vTree.x + bakedBounce + plainDirect * vis * (((tlBits & 8388608) != 0 && foliage) ? vTree.w : 1.0);   // 8388608: vTree.w = the baked own-crown sun share
            if ((tlBits & 32) != 0) {   // bit 32 (with 128): light bounced once between the leaves: what an enclosed leaf sees is other leaves, each lit like the crown surface on average (half the sky, a quarter of the sun: a sphere's mean) and returning the leaf colour
                float enclosed = (1.0 - saturate(vTree.x / 0.5)) * (1.0 - baseBlend);
                float bSunShare = foliage ? vis * (((tlBits & 8388608) != 0) ? vTree.w : 1.0) : 1.0;   // leaf: the leaves it sees are lit by the sun only as far as this leaf is (same crown shadow) and by the sky only as far as it is open
                float bSkyShare = foliage ? vTree.x : 1.0;
                irradiance += enclosed * albedo * ((max(ambient, float3(0)) / 3.14159265) * 0.5 * bSkyShare + sunC * propNightDirectShare() * 0.25 * bSunShare);
            }
            if (DV_ENABLED && dvMode() >= 7) { gDvSun = plainDirect * vis * (((tlBits & 8388608) != 0 && foliage) ? vTree.w : 1.0); gDvSky = (max(ambient, float3(0)) / 3.14159265) * vTree.x; gDvLive = float3(vis); gDvOcc = float3(vTree.x); gDvStored = float3(((tlBits & 8388608) != 0 && foliage) ? vTree.w : 1.0); gDvBounce = float3(dot(sunC, float3(0.2126, 0.7152, 0.0722)) * propNightDirectShare() * max(c, 0.0) * vis * (((tlBits & 8388608) != 0 && foliage) ? vTree.w : 1.0), dot(sunC, float3(0.2126, 0.7152, 0.0722)) * propNightDirectShare() * transShare * max(-c, 0.0) * vis * (((tlBits & 8388608) != 0 && foliage) ? vTree.w : 1.0), dot(((tlBits & 32) != 0 ? (1.0 - saturate(vTree.x / 0.5)) * (1.0 - baseBlend) : 0.0) * ((max(ambient, float3(0)) / 3.14159265) * 0.5 * vTree.x + sunC * propNightDirectShare() * 0.25 * vis * (((tlBits & 8388608) != 0) ? vTree.w : 1.0)), float3(0.2126, 0.7152, 0.0722))); gDvLightKnown = true; }   // dv9 under 128 = (a sun reflected, b sun through the leaf, d leaf-to-leaf bounce) as light, before albedo
            rgb = propEncodeColor(albedo * irradiance);
        } else
        rgb = propEncodeColor(albedo * (irradiance / 3.14159265));
        {
            int tlDbg = (int(uFrame.sway.z + 0.5) >> 24) & 15;
            if (tlDbg != 0) {
                treeDbgOn = true;
                float3 sunOnly = direct * sunFactor / 3.14159265;
                float3 skyOnly = max(ambient, float3(0)) * vTree.x * materialAO * forestSky / 3.14159265;
                if (tlDbg == 1) treeDbg = sunOnly;
                else if (tlDbg == 2) treeDbg = skyOnly;
                else if (tlDbg == 3) treeDbg = float3(vTree.x);
                else if (tlDbg == 4) treeDbg = float3(forestSky);
                else if (tlDbg == 5) treeDbg = float3(vTree.w);
                else if (tlDbg == 6) treeDbg = float3(treeVisibility(N));
                else if (tlDbg == 7) treeDbg = albedo;
                else if (tlDbg == 8) treeDbg = N * 0.5 + 0.5;
                else if (tlDbg == 9) treeDbg = float3(materialAO);
                else if (tlDbg == 10) treeDbg = float3(sunFactor);
                else treeDbg = irradiance / 3.14159265;
            }
        }
        float3 treePoolLight = float3(0);
        if (any(poolLight != float3(0))) treePoolLight = propEncodeColor(albedo) * poolLight;
        rgb += treePoolLight + vHighlight.rgb*vHighlight.a;
    }
    if (vWindow.x != 0u && uEnv.nightState.z > 0.0 && (vMaterialFlags & 1u) == 0u) {
        uint h = vWindow.x ^ vWindow.y;
        h ^= h >> 16; h *= 0x7feb352du;
        h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
        if (float(h & 0xffffu) < 0.35 * 65536.0) {
            float warmth = float(h >> 16) / 65535.0;
            float3 emission = uEnv.nightState.z * propDecodeColor(
                lerp(float3(0.72, 0.36, 0.12), float3(1.0, 0.70, 0.34), warmth));
            // Compose radiance before the scene fog/tonemap passes. Keep coverage in output.oColor.a.
            rgb = propAddWindowEmission(rgb, emission);
        }
    }

    if ((vMaterialFlags & 128u) != 0u) rgb *= asfloat(vTeam);
    // Material inputs only: bypass prop lighting, windows and ORM coverage for inspection.
    // Missing maps use the same class scalars and geometric normal as normal rendering.
    int debugView = int(uFrame.cameraWorldPos.w) & 255;
    if (debugView != 0 && haveAlbedo) {
        float3 debugNormal = normalize(mc2ToRender(vNormalStuff));
        float3 rawNormal = float3(0.5, 0.5, 1.0);
        float roughness = 1.0, metallic = 0.0, ao = 1.0;
        bool validMaterial = uPacket.materialId >= 0 && uPacket.materialId < propMaterialCount();
        if (validMaterial) {
            SurfaceMaterial surface = propSurface(uPacket.materialId, materialAlbedo);
            debugNormal = surface.normal;
            roughness = surface.roughness; metallic = surface.metallic; ao = surface.ao;
            PropMaterialGpu row = uPropMaterials[uPacket.materialId];
            if (row.material.normalTex != 0xffffffffu) {
                float2 uv = vUv * row.uvScale;
                rawNormal = kPerTexMaps && (row.material.flags & kMatFlagPerTexture) != 0u
                    ? uPropTex[NonUniformResourceIndex(row.material.normalTex)].Sample(uv).rgb
                    : uPropNormal.Sample(float3(uv, float(row.material.normalTex))).rgb;
            }
        }
        if (debugView == 1) rgb = materialAlbedo;
        else if (debugView == 2) rgb = debugNormal * 0.5 + 0.5;
        else if (debugView == 3) rgb = rawNormal;
        else if (debugView == 4) rgb = float3(roughness);
        else if (debugView == 5) rgb = float3(metallic);
        else if (debugView == 6) rgb = float3(ao);
        else if (debugView == 7) {
            uint h = uint(uPacket.materialId) + 1u;
            h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
            rgb = validMaterial ? float3(h & 255u, (h >> 8) & 255u, (h >> 16) & 255u) / 255.0 : float3(0);
        }
    }
    float3 dvRgb;
    rgb *= 1.0 - uEnv.lightingParams.w * (0.10 + 0.12 * max(outputNormalStuff.z, 0.0));
    rgb = lerp(rgb, uEnv.hemiSky.rgb * float3(0.72, 0.79, 0.88),
              uEnv.nightState.w * smoothstep(0.5, 0.95, outputNormalStuff.z) * 0.55);
    if (haveAlbedo && dvUnlit(materialAlbedo, mc2ToRender(outputNormalStuff), dvRgb)) rgb = dvRgb;
    if (dvLightTerm(dvRgb)) rgb = dvRgb;
    if (treeDbgOn) rgb = treeDbg;
    { const int rampBits = int(uFrame.sway.z + 0.5); if (rampBits == 3 || rampBits == 5 || rampBits == 6 || rampBits == 7) rgb = propEncodeColor(float3(rampBits == 3 ? 0.05 : rampBits == 5 ? 0.18 : rampBits == 6 ? 0.5 : 1.0)); }   // lab: MC2_TREE_LIGHT = 3/5/6/7 writes the known linear value 0.05/0.18/0.5/1.0 at the end of the shader
    output.oColor = float4(rgb, cover);
    // location 1: GBuffer1 — bit-adjacent to static_prop.frag:657-661, which selects
    // between TWO shadow classes off the packet's alpha-test bit:
    //   solid prop      -> rc_gbuffer1_screenShadowEligible_noSelfShadow()          a=0.25
    //   alpha-test prop -> rc_gbuffer1_screenShadowEligible_noSelfShadow_alphaTest() a=0.1875
    // (values inlined; VK has no include of shaders/include/render_contract.hglsl --
    // same convention as vulkan/water_geom.frag:13. The inlined constants are pinned
    // by scripts/check-render-contract-gbuffer1.allowlist, which fails if either
    // number is edited here without re-adjudicating the class.)
    //
    // VK-GBUFFER1-CENSUS-1 CONFORMANCE FIX: this used to emit a FLAT 0.25 for every
    // prop, including the alpha-ON group -- which IS the GL ALPHA_TEST class (tree
    // cards, foliage, chain-link fences; see the alpha-ON branch above, which already
    // applies both the GL 0.5 alpha-test discard and the GL alpha-test light floor).
    // A flat 0.25 therefore misclassified every VK-drawn tree and fence as a solid
    // prop. GL is canonical; VK conforms.
    //
    // GRANULARITY CAVEAT (stated, not hidden). GL selects PER PACKET
    // (PerDrawEntry.materialFlags, gos_static_prop_batcher.cpp:5234-5242). The VK
    // island's material feed carries only a PER TYPE alpha class
    // (Mc2ColorPropMaterialFeed::typeAlphaClass; packetLayerOn[] is filled for every
    // packet of a class-1 type -- vulkan_color_prop_island.cpp:1426-1432), so an
    // ALPHA-MIXED type's opaque packets take this branch too. That makes the VK
    // alpha-test set a strict SUPERSET of GL's at packet granularity. It is inert for
    // every consumer that exists today: 0.1875 and 0.25 are both inside
    // rc_isStaticPropNoSelfShadow's (0.1, 0.5] and both inside the shoreline water
    // band (0.15, 0.35) that shoreline.frag:22 / vulkan/shoreline.frag:102 select on.
    // The ONLY reader that separates them is rc_isAlphaTestProp, used solely by
    // shadow_screen.frag under MC2_PROP_SHADOW_RECEIVE (default OFF) -- and the VK
    // screen-shadow ports (vulkan/screen_shadow_csm.frag, screen_shadow_static.frag)
    // inline only rc_pixelHandlesOwnShadow / rc_isStaticPropNoSelfShadow and have no
    // RECEIVE opt-in at all. Closing the granularity gap needs a per-packet alpha bit
    // on the feed; it is not required for class correctness and is NOT done here.
    // Trees handle their own shadow, but must occlude ground HUD separately from terrain (1.0).
    output.oGBuffer1 = float4(normalize(treeMaterial ? mc2ToRender(outputNormalStuff) : outputNormalStuff) * 0.5 + 0.5, treeMaterial ? 0.96875 : alphaTestClass ? 0.1875 : 0.25);
    // A self-lit card is a light source: it takes no screen shadow (the generator's Coil turns inside its own housing's shadow).
    if (haveAlbedo && vMaterialSeed.r > 1.5) output.oGBuffer1.a = 0.96875;
    output.oObjectId = uint(uPacket.objectId);
    return output;
}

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
static int vLayer;
static float3 vFrontArgb;
static int vLayerOn;
static float2 vUvScale;
static float3 vWorldPos;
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
#define vArgb ((kTwoSided == 0 || frontFacing) ? vFrontArgb : vBackArgb)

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

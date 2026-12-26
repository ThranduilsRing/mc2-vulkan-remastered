// VK-P11 STATIC-PROP COLOR — TIER-1 (parity) instanced static-prop VS.
// =============================================================================
// Uses the same world->clip transform as the GL static-prop path and forwards
// the Stuff-space normal to the FS so the GBuffer1 (MRT1) normal can be written
// bit-adjacent to the GL producer (shaders/static_prop.frag):
//   GBuffer1 = float4(normalize(v_normal)*0.5+0.5, 0.25)
//
// ★v_normal is STUFF-SPACE, NOT GL/MC2-space. The GL producer's Stuff->MC2 frame
// swap applies to POSITIONS only; the GBuffer normal is written un-swapped (only
// the GL PBR block swaps for lighting). We therefore forward a_normal WITHOUT the
// float3(-x, z, y) swizzle, exactly like static_prop.vert forwards v_normal.
struct StageInput {
    [[vk::location(0)]] float3 a_position;
    [[vk::location(1)]] float3 a_normal;
    [[vk::location(2)]] float2 a_uv;
    [[vk::location(3)]] uint a_localVertexID;
    [[vk::location(4)]] uint a_aRGBLight;
};
struct StageOutput {
    [[vk::location(0)]] float2 vUv;
    [[vk::location(1)]] float3 vNormalStuff;   // Stuff-space normal (un-swapped) for GBuffer1
    [[vk::location(2)]] nointerpolation int vLayer;    // alpha-OFF albedo array layer (-1 = none)
    [[vk::location(3)]] float3 vArgb;          // encoded vertex multiplier for the legacy art adapter
    [[vk::location(4)]] nointerpolation int vLayerOn;  // alpha-ON albedo array layer (-1 = none)
    [[vk::location(5)]] nointerpolation float2 vUvScale;  // FENCE-UVSCALE-1: this packet's uvScaleX/Y
    [[vk::location(6)]] float3 vWorldPos;
    [[vk::location(8)]] nointerpolation float3 vSunColor;
    [[vk::location(9)]] nointerpolation float4 vHighlight;
    [[vk::location(10)]] float3 vMaterialSeed;
    [[vk::location(12)]] nointerpolation float3 vMaterialSun;
    [[vk::location(13)]] nointerpolation uint vMaterialFlags;
    [[vk::location(14)]] float4 vTree; // ambient AO, tree material active, forest sky/sun visibility
    [[vk::location(15)]] nointerpolation uint2 vWindow; // glass cell ID, stable building seed
    [[vk::location(16)]] nointerpolation uint3 vTeam;   // team paint 0x00RRGGBB x3 (red, green, blue slot), carried in the instance's fogRGB bits
    [[vk::location(17)]] nointerpolation uint vPacketIdx; // this draw's PropPacket row (packetBase + gl_DrawID)
    [[vk::location(18)]] float3 vBackNormalStuff;
    [[vk::location(19)]] float3 vBackArgb;
    [[vk::location(20)]] nointerpolation float vLodBlend;
    [[vk::location(21)]] nointerpolation float3 vLodOrigin;
    [[vk::location(22)]] nointerpolation float3 vCoreGlow;   // WINDOWS-1221: the lit-window core's night light, for this leaf's glass
};


[[vk::constant_id(0)]] const int kBaseQuality = 2;

// Per-frame UBO: generated from RenderCore/gpu_abi/GpuColorFrameUBO.h.
#include "include/retain_bindings.slang"
#include "include/color_frame_ubo_vk.slang"

// Mission environment block (SH ambient): the terrain set's binding 26, visible to this vertex stage.
#include "include/environment_ubo_vk_set1.slang"
#include "terrain/lighting.slang"
#include "include/one_sun_vk.slang"

// Props use frame sun and SH; local lights come from the fragment pool feed.

// SH-L2 evaluator -- verbatim port of static_prop.vert::evalShL2 (Ramamoorthi-Hanrahan
// diffuse-irradiance reconstruction). Raw radiance coefficients are convolved
// here; the diffuse response below applies Lambert's 1/pi once.
#include "include/prop_sh_l2.slang"
#include "../include/surface_material.slang"

// VK-FLIP-FIELD-REPORT-2 BLACK-FENCE FIX: per-PACKET (not per-type) albedo layer,
// pushed fresh before each vkCmdDrawIndexed. GL's coalesce path samples texArrayLayer
// per-DRAW (PerDrawEntry), never per-type — a multi-packet type (e.g. a fence type's
// separate "post"/"arch" sub-mesh packets) can have DIFFERENT textures per packet.
// The prior per-type SSBO-by-typeID lookup forced every packet of a type to reuse
// one ("first-valid-wins") layer, so non-first packets sampled the WRONG BC7 layer —
// this produced solid-black fragments (wrong layer's black margin block, alpha>=0.5
// so no alpha-test discard caught it). -1 = no texture for this packet (teal fallback).
// FENCE-UVSCALE-1: uvScaleX/Y added alongside the layer fields (same push
// constant range, widened 8->16 bytes). GL's coalesce path crops each draw's
// sampled UV to this packet's sub-region within the group's max-dims array
// layer (static_prop.frag:206 `frac(v_uv) * float2(uvScaleX, uvScaleY)`);
// forwarded to the FS via vUvScale (flat) so the FS applies the identical crop
// right where GL does, instead of assuming 1.0 (full layer -> narrower/gapped
// panels wherever a packet's unique texture is smaller than the group max).
#include "include/prop_packet_vk.slang"

#include "../include/gpu_abi_static_prop_instance.gen.slang"
#include "../include/axis.slang"
[[vk::binding(1, 0)]] StructuredBuffer<GpuStaticPropInstance> uInstances;

// VK-P11 STATIC-PROP MATERIAL: per-type group-relative albedo layer (int; -1 = no
// alpha-OFF texture -> FS keeps teal for that type). Indexed by inst.typeID.
[[vk::binding(2, 0)]] StructuredBuffer<int> uTypeLayer;

// VK-P11 STATIC-PROP MATERIAL alpha-ON: per-type group-relative layer into the alpha-ON
// array (-1 for non-class-1 types). Indexed by inst.typeID.
[[vk::binding(5, 0)]] StructuredBuffer<int> uTypeLayerOn;

// 1 = double-sided pipeline: the lighting runs for the back face too. 0 = single-sided (CULL_BACK): front lighting only.
[[vk::constant_id(11)]] const int kTwoSided = 1;
// 1 = the opaque core pipeline (the FS's kOpaqueOnly: its discards compiled out). Both stages get the same specialization info.
[[vk::constant_id(2)]] const int kOpaqueOnly = 0;

// Per-type hot-colour magic: the emission colours of the three night tags (windows, outside building lights, building base lights), taken from the type's ini.
// Three float4 per type in the order pink, yellow, green; indexed by inst.typeID. Same table the GL prop shader reads.
[[vk::binding(7, 0)]] StructuredBuffer<float4> uTypeHot;

// Strength of the directional modulation of the baked base light + ambient: a face pointing at the sun keeps factor 1.0, a face pointing away is scaled by (1 - strength).
// Same value as static_prop.vert so the back faces of buildings read soft instead of flat bright.
static const float kPropBaseLightDirStrength = 0.45;

#include "include/prop_night_vk.slang"
#include "include/tree_sway.slang"

// Resolves the per-vertex hot-colour magic tags against the eye's night state, as lighting.hglsl get_base_light does for the GL prop path: the lit-window,
// outside-light and building-base-light tags are self-illuminated at night and read dark grey (windows) or zero by day, the blink tags stay dark and any other
// non-zero seed is added as authored. Without the night arms every window, base light and runway fixture stays off after dark.
float3 hotColorBaseLight(uint startV, float3 colouredSeed, bool lightsOut, float3 pink, float3 yellow, float3 green) {
    const float kSmall = 1e-4;   // Stuff_SMALL
    const bool  isNight = uEnv.nightState.x != 0.0;
    const float nightFactor = uEnv.nightState.y;
    float3 outLight = float3(0.0);
    if (startV == 0xffff00ffu) {                       // hot pink: lit windows, night only
        if (isNight)                   outLight = pink;
        else if (nightFactor > kSmall) outLight = pink * nightFactor;
        else                           outLight = float3(0x2f / 255.0);   // windows are painted dark grey by day
    } else if (startV == 0xffffff00u) {                // hot yellow: outside building lights, night only
        if (nightFactor >= 0.75) outLight = isNight ? yellow : yellow * nightFactor;
    } else if (startV == 0xff00ff00u) {                // hot green: building base lights, night only
        if (isNight)                   outLight = green;
        else if (nightFactor > kSmall) outLight = green * nightFactor;
    } else if (startV == 0xffff0000u || startV == 0xff0000ffu) {
        // blink tags: dark
    } else if (startV == 0xfeffffffu) {
        // Synthetic imported building body fill: preserve day brightness, but
        // match the former black seed exactly at full night (not the 20% bake).
        if (!lightsOut) outLight = colouredSeed * (1.0 - uEnv.nightState.z) * uEnv.sceneLight.yzw;   // prelit art: relit by the sun keys' flat-light ratio (1 without keys)
    } else if ((startV & 0x00ffffffu) != 0u) {
        // Any other light colour is authored vertex light (hangars, terminals carry a near-white bake): it is environment
        // light, not a lamp, so the night dims it like the sun and ambient -- by day it is added as authored.
        if (!lightsOut) outLight = colouredSeed * lerp(1.0, kNightAuthoredLight, uEnv.nightState.z) * uEnv.sceneLight.yzw;
    }
    return clamp(outLight, float3(0.0), float3(1.0));
}

// Compacted slot list written by color_prop_cull.comp: the draw's firstInstance is the run's first slot, so
// compact[instanceID] is the surviving instance's slot. HZB-culled instances are not in the list.
[[vk::binding(17, 0)]] StructuredBuffer<uint> uCompact;

// Depth EQUAL needs invariant Position for both passes. slang_compile restores the decoration.
[shader("vertex")]
StageOutput main(StageInput input, out float4 position : SV_Position) {
    StageOutput output = {};
    uint instanceID = spirv_asm { result : $$uint = OpLoad builtin(InstanceIndex:uint) };
    uint drawID = spirv_asm {
        OpCapability DrawParameters;
        result : $$uint = OpLoad builtin(DrawIndex:uint)
    };
    output.vPacketIdx = uPacketBase.packetBase + drawID;
    GpuStaticPropInstance inst = uInstances[uFrame.instBase + (uPacketBase.directIndex != 0u ? uint(instanceID) : uCompact[instanceID])];
    // Importer reserves alpha 0x7d/0x7e for UV1 glass IDs with white/black seeds.
    // Preserve the legacy per-type slots, local ID and quality specialization.
    if (retainUnusedBindings()) {
        output.vLayer = uTypeLayer[input.a_localVertexID] + kBaseQuality;
        output.vLayerOn = uTypeLayerOn[input.a_localVertexID];
        position = float4(0);
        return output;
    }
    uint lightTag = input.a_aRGBLight >> 24;
    bool windowCell = (inst.flags & 64u) != 0u && (lightTag == 0x7du || lightTag == 0x7eu);
    uint vertexLight = windowCell ? (lightTag == 0x7du ? 0xffffffffu : 0xff000000u) : input.a_aRGBLight;
    // Translation is the last row (row-vector transform).
    float3 origin = float3(inst.modelMatrix[0][3], inst.modelMatrix[1][3], inst.modelMatrix[2][3]);
    output.vWindow = uint2(windowCell ? input.a_aRGBLight & 0xffffffu : 0u,
                    asuint(origin.x) ^ (asuint(origin.y) * 1664525u)
                    ^ (asuint(origin.z) * 1013904223u));
    // Row-vector * M — identical to the GL VS (Stuff std430 column-major convention).
    float4 world_stuff = mul(float4(input.a_position, 1.0), transpose(inst.modelMatrix));
    // POSITION: Stuff -> MC2 frame swizzle — identical to the GL VS.
    float3 world_mc2 = mc2ToRender(world_stuff.xyz);
    float4 clip = mul(transpose(uFrame.worldToClipGL), float4(world_mc2, 1.0));
    clip.z += uFrame.objectDepthBias * clip.z;
    position = clip;
    output.vWorldPos = world_mc2;
    output.vSunColor = float3(0.0);
    output.vUv = input.a_uv;
    // NORMAL: forward in STUFF-SPACE (un-swapped). BIT-EXACT mirror of
    // static_prop.vert:352 `worldNormal = mul(input.a_normal, (float3x3)transpose(inst.modelMatrix))`
    // (ROW-VECTOR convention — Stuff std430 col-major; `mat3(M) * input.a_normal` would
    // apply the INVERSE rotation and break parity). The Stuff->MC2 axis swap is NOT
    // applied to the normal (positions only), so this is the un-swapped Stuff-space
    // normal the GL GBuffer1 is written from. The FS then does normalize()*0.5+0.5.
    uint hotCount, hotStride;
    uTypeHot.GetDimensions(hotCount, hotStride);
    uint canopyBase = inst.typeID * 3u;
    float3 canopy = uFrame.hotTableReady != 0 && canopyBase + 2u < hotCount
        ? float3(uTypeHot[canopyBase].w, uTypeHot[canopyBase+1u].w, uTypeHot[canopyBase+2u].w) : float3(0);
    bool tree = canopy.y > 0.0 && (inst.flags & 2u) == 0u;
    int4 packet = packetHalf(output.vPacketIdx, 0u);
    // Tree on a fringe row: the FS discards every such fragment (propCoverage cuts all tree fringe fragments;
    // the opaque-fragment cut drops the rest), except on an alpha-ON packet without the alpha-test bit, which
    // routeFringe never emits. vTree.y > 0.5 there iff `tree` here (0, or 0.6..1 on every vertex). Clip the
    // primitive instead of rasterizing it: no fragment of it ever wrote colour or depth.
    if (kOpaqueOnly == 0 && tree) {
        int4 fs = packetHalf(output.vPacketIdx, 1u);   // x: packetAlphaTest, y: coverageFringePass (the FS's half)
        bool alphaOn = uFrame.materialReadyOn != 0 && packet.y >= 0;   // the FS's alpha-ON branch (vLayerOn >= 0)
        if ((fs.y & 1) != 0 && (fs.x != 0 || !alphaOn)) {   // y bit 0: the fringe pass (the bits above are the night glass layer)
            position = float4(2.0, 2.0, 2.0, 1.0);   // outside x <= w and y <= w on all three vertices: clipped whole
            return output;
        }
    }
    output.vTree = float4(1.0, tree ? 1.0 : 0.0, 1.0, 1.0);
    // Forest light bake (flags[8..31]): sun shadow-line height, crown-base and crown-top sky occlusion.
    // hn = vertex height in tree-top units (crown centre 0.65, crown top 1.0); crowns are lit above the shadow line.
    float forestSky = 1.0, forestSun = 1.0;
    if (tree) {
        float hn = 0.65 + sign(canopy.z) * (input.a_position.y - canopy.x) / (2.0 * abs(canopy.z));
        float3 bake = float3((inst.flags >> 8u) & 255u, (inst.flags >> 16u) & 255u, inst.flags >> 24u) / 255.0;
        float line = bake.x * 1.25;   // lit once hn clears the shadow line; an unshadowed edge tree is lit from the ground up
        forestSun = lerp(0.02, 1.0, max(smoothstep(line - 0.05, line + 0.2, hn), 1.0 - smoothstep(0.0, 0.1, line)));
        forestSky = pow(1.0 - lerp(bake.y, bake.z, smoothstep(0.3, 1.0, hn)), 3.0); // contrast: deep interior falls off fast
    }
    // A trunk under its canopy still sees open sky between the crowns and bounce from the ground: never black in daylight.
    const int tlBits = int(uFrame.sway.z + 0.5) & 16777215;   // FOLIAGE-LIGHT lab (MC2_TREE_LIGHT low byte); 0 = unchanged
    if (tree && (inst.flags & 4u) == 0u) {
        forestSky = max(forestSky, 0.4); forestSun = max(forestSun, 0.2);
        if ((tlBits & 4) != 0) { forestSky = 1.0; forestSun = 0.6; }   // trunk fill: a trunk sees the open sky like the ground beside it
    }
    output.vTree.z = forestSky;
    output.vTree.w = forestSun;
    // Root plate and flare (any geometry in the lowest ~5% of the tree; the stock ground plate rides the leaf packet) take the terrain
    // colour so the base does not read as a black or pale slab on the ground. The weight rides in output.vTree.y (1 = plain tree .. 0.6 = full base blend); the tree test stays y > 0.5.
    if (tree) {
        float treeHeight = abs(canopy.x) + 0.7 * abs(canopy.z);
        output.vTree.y = 1.0 - 0.4 * (1.0 - smoothstep(0.015, 0.06, abs(input.a_position.y) / max(treeHeight, 1.0)));
    }
    float3 localNormal = input.a_normal;
    float3 backNormal = -input.a_normal;
    // bit 524288 (bark own light): the trunk and branches (alpha-OFF packet) skip the crown model made for leaves (crown-ball normals, tip-to-foot
    // ramp, own shade): they keep their mesh normals, the real sun path through the crown if they stand inside it, and a soft sky occlusion there only.
    const bool barkPart = (tlBits & 524288) != 0 && packetHalf(output.vPacketIdx, 1u).x == 0;
    if (tree && (inst.flags & 4u) != 0u && barkPart) {
        float3 crown = float3(input.a_position.x / canopy.y, (input.a_position.y - canopy.x) / abs(canopy.z), input.a_position.z / canopy.y);
        float3 Lw = normalize(mul(oneSunAuthFromLive(), uEnv.sunDirLive.xyz));
        float3 Ll = normalize(mul(renderToMc2(Lw), (float3x3)inst.modelMatrix));
        float3 dq = float3(Ll.x / canopy.y, Ll.y / abs(canopy.z), Ll.z / canopy.y);
        float cA = dot(dq, dq), cB = dot(crown, dq), cC = dot(crown, crown) - 1.0;
        float trans = 1.0;
        if (cC < 0.0) trans = exp(-1.5 * max((-cB + sqrt(max(cB * cB - cA * cC, 0.0))) / cA, 0.0) / canopy.y);
        output.vTree.x = 1.0;
        output.vTree.z = (cC < 0.0) ? lerp(0.6, 1.0, smoothstep(0.35, 1.0, length(crown))) : 1.0;
        output.vTree.w = lerp(0.1, 1.0, trans);
        if ((tlBits & 128) != 0) {   // bit 128 plain light: trunk and branches take the same sky openness as the leaves around them (open below the crown), and the shadow ray alone for the sun
            output.vTree.x = (cC < 0.0) ? lerp(0.02, 0.5, smoothstep(0.35, 1.0, length(crown))) : 1.0;
            output.vTree.z = 1.0; output.vTree.w = 1.0;
        }
    }
    if (tree && (inst.flags & 4u) != 0u && !barkPart) {
        float3 crown = float3(input.a_position.x / canopy.y, (input.a_position.y - canopy.x) / abs(canopy.z), input.a_position.z / canopy.y);
        if (dot(crown,crown) > 1e-6) {
            const float sphereW = (tlBits & 128) != 0 ? 0.0 : ((tlBits & 1) != 0 ? 0.25 : 0.7);   // bit 128 (plain leaf light): the leaf's own mesh normal   // bit 1: the leaf's own normal leads, the crown ball only tilts it
            localNormal = normalize(lerp(normalize(input.a_normal), normalize(crown), sphereW));
            backNormal = normalize(lerp(-normalize(input.a_normal), normalize(crown), sphereW));
        }
        output.vTree.x = lerp(0.65, 1.0, clamp(0.5 + sign(canopy.z) * (input.a_position.y - canopy.x) / (2.0 * abs(canopy.z)), 0.0, 1.0));
        if ((tlBits & 32768) != 0) output.vTree.x *= lerp(0.55, 1.15, clamp((output.vTree.x - 0.65) / 0.35, 0.0, 1.0));   // bit 32768: bright tip, dark foot, per tree
        if ((tlBits & 2) != 0) {
            // Crown volume light: the crown is a leaf-filled ellipsoid. Sun reaching a leaf falls off with the path through leaves toward the sun;
            // sky reaching it falls off from the rim to the core. Replaces the one-line-per-tree sun bake inside the crown.
            float3 Lw = normalize(mul(oneSunAuthFromLive(), uEnv.sunDirLive.xyz));
            float3 Ll = normalize(mul(renderToMc2(Lw), (float3x3)inst.modelMatrix));
            float3 dq = float3(Ll.x / canopy.y, Ll.y / abs(canopy.z), Ll.z / canopy.y);
            float cA = dot(dq, dq), cB = dot(crown, dq), cC = dot(crown, crown) - 1.0;
            float trans = 1.0;
            if (cC < 0.0) trans = exp(-1.5 * max((-cB + sqrt(max(cB * cB - cA * cC, 0.0))) / cA, 0.0) / canopy.y);
            output.vTree.w = lerp(0.03, 1.0, trans);
            output.vTree.x *= lerp(0.3, 1.0, smoothstep(0.35, 1.0, length(crown)));
        }
        if ((tlBits & 128) != 0) {   // bit 128 plain leaf light: no crown sun dimming (the shadow ray counts once); sky open to a leaf falls from 0.5 at the rim to 0.02 deep inside the crown
            output.vTree.w = 1.0;
            output.vTree.x = lerp(0.02, 0.5, smoothstep(0.4, 1.0, length(crown)));   // a flat leaf at the crown rim sees at most half the sky (the other half is its own crown)
        }
        if ((tlBits & 128) != 0 && (tlBits & 8388608) != 0) {   // bit 128 + 8388608: leaf light baked per vertex (offline, Embree) into the vertex colour: sky openness in R, own-crown sun share in G
            output.vTree.x = float((vertexLight >> 20) & 15u) / 15.0;   // R high nibble: openness of the front side
            output.vTree.z = float((vertexLight >> 16) & 15u) / 15.0;   // R low nibble: openness of the back side
            output.vTree.w = float((vertexLight >> 8) & 255u) / 255.0;
            output.vTree.y = 1.0 + float(vertexLight & 255u) / 255.0 * 0.3;   // B: bounced light (0..0.3), rides in y (leaves: 1 = no bounce; the tree test stays y > 0.5)
        }
        if ((tlBits & 8388608) != 0 && (tlBits & 128) == 0) output.vTree.x = pow(max(output.vTree.x, 0.0), 2.2) * 1.25;
        if ((tlBits & 4194304) != 0 && (tlBits & 128) == 0) output.vTree.x *= lerp(0.08, 1.0, smoothstep(0.4, 1.0, length(crown)));   // bit 4194304 (candidate B with the glow and sun gain below): inside a dense crown almost no sky is open (path traced NVIDIA maple: shaded leaves 0.09 of lit)   // bit 8388608: deep crown, dark inside and foot, bright rim and tip (the valley reference)
    }
    // Single-level stock-leaf sway; trunk and baked shadows remain fixed.
    if (tree && (inst.flags & 4u) != 0u) {
        world_mc2 = swayTreeVertex(world_mc2, input.a_position.y, canopy, uFrame.sway.x);
        clip = mul(transpose(uFrame.worldToClipGL), float4(world_mc2,1.0));
        clip.z += uFrame.objectDepthBias * clip.z;
        position = clip; output.vWorldPos = world_mc2;
    }
    output.vNormalStuff = mul(localNormal, (float3x3)transpose(inst.modelMatrix));
    output.vBackNormalStuff = mul(backNormal, (float3x3)transpose(inst.modelMatrix));
    output.vLayer = uFrame.materialReady != 0 ? packet.x : -1;
    output.vLayerOn = uFrame.materialReadyOn != 0 ? packet.y : -1;
    output.vUvScale = asfloat(packet.zw);

    for (int side = 0; side < (kTwoSided != 0 ? 2 : 1); ++side) {
    float3 worldNormalStuff = side == 0 ? output.vNormalStuff : output.vBackNormalStuff;

    // Legacy vertex emission plus environment SH and the actor's directional light.
    // Ambient fill is evaluated once; preserve HDR lighting for fragment shading.
    // BASE-LIGHT SEED. The raw per-vertex bytes are NOT light: the hot-colour magic tags must be resolved first (the green-glow field report was the raw
    // 0xff00ff00 tag dumped into the colour). hotColorBaseLight resolves them against the eye's night state and the type's own emission colours, so the
    // windows, building base lights and runway / beacon fixtures light up at night exactly as authored and stay dark by day.
    const uint kFlagIsLightsOut = 1u << 0;
    const uint kFlagIsWindow    = 1u << 1;
    uint b8 = (vertexLight >>  0) & 0xFFu;
    uint g8 = (vertexLight >>  8) & 0xFFu;
    uint r8 = (vertexLight >> 16) & 0xFFu;
    uint a8 = (vertexLight >> 24) & 0xFFu;
    const uint startV = b8 | (g8 << 8) | (r8 << 16) | (a8 << 24);   // start_v_light packing (lighting.hglsl)
    // Until the real table is bound (placeholder: one entry) or for a type past its end, the emission colours are black.
    const uint hotBase = inst.typeID * 3u;
    const bool hotOk = uFrame.hotTableReady != 0 && hotBase + 2u < hotCount;
    float3 seed = hotColorBaseLight(startV, float3(float(r8), float(g8), float(b8)) / 255.0,
                                  (inst.flags & kFlagIsLightsOut) != 0u,
                                  hotOk ? uTypeHot[hotBase + 0u].rgb : float3(0.0),
                                  hotOk ? uTypeHot[hotBase + 1u].rgb : float3(0.0),
                                  hotOk ? uTypeHot[hotBase + 2u].rgb : float3(0.0));
    // A body leaf of a building with a lit-window core (instance bit 8, prop_lit_core.h kInstanceFlag): the core's hot-pink light as hotColorBaseLight
    // resolves it at night, zero by day and with the lights out. Every leaf of a building carries the building's window colour.
    const uint kFlagLitCore = 1u << 8;   // bit 8 is the forest bake for a tree leaf: the glow is gated on !tree
    const float3 corePink = hotOk ? uTypeHot[hotBase + 0u].rgb : float3(0.0);
    output.vCoreGlow = !tree && (inst.flags & (kFlagLitCore | kFlagIsLightsOut)) == kFlagLitCore
        ? clamp(uEnv.nightState.x != 0.0 ? corePink : corePink * uEnv.nightState.y, float3(0.0), float3(1.0)) : float3(0.0);
    // A window node carries only its hot-colour light: no ambient, sun or IBL (they would wash out the night glow and the by-day grey).
    output.vHighlight = inst.aRGBHighlight;
    output.vLodBlend = inst.fogRGB.w;
    output.vLodOrigin = mc2ToRender(origin);
    output.vMaterialSeed = seed;
    // Set before the self-lit early return: the fragment shader reads both for every prop (team paint, fog-of-war tint), and left
    // unwritten they tinted the Coil a different colour (dark, white, red) at each angle of its spin.
    output.vMaterialFlags = inst.flags;
    output.vTeam = asuint(inst.fogRGB.xyz);
    // Self-lit card (the power generator's Coil): an emitter, full bright day and night, unlit by sun, ambient or night dimming.
    if (startV == 0xfcffffffu) {
        output.vMaterialSeed = float3(2.0);   // marker read by the fragment shader
        output.vMaterialSun = float3(0);
        output.vArgb = float3(1.5);
        output.vBackArgb = float3(1.5);
        return output;
    }
    output.vMaterialSun = float3(0);
    if ((inst.flags & kFlagIsWindow) != 0u) {
        output.vArgb = surfaceEncodeSrgb(surfaceDecodeSrgb(seed) + surfaceDecodeSrgb(inst.aRGBHighlight.rgb));
        output.vBackArgb = output.vArgb;
        return output;
    }

    // NdotL vs terrain sun (both in MC2 world). static_prop.vert:363 maps the
    // Stuff-space normal to MC2 world as normalize(mc2ToRender(n)).
    float3  nMC2   = normalize(mc2ToRender(worldNormalStuff));
    float3  L      = normalize(mul(oneSunAuthFromLive(), uEnv.sunDirLive.xyz));   // authored sun direction (one-sun rule)
    // GL static_prop.vert:~730: ALPHA_TEST (tree cards/foliage) instances are two-sided,
    // so ndl uses abs(); solid props use max(.,0). The alpha-ON packet group IS the
    // ALPHA_TEST class (same test the FS uses). Without this, back-facing cards read dark.
    bool alphaTestPacket = (inst.flags & 4u) != 0u;   // per-instance flag bit-2, same as GL
    float ndlRaw = dot(nMC2, L);
    float ndl    = alphaTestPacket ? abs(ndlRaw) : max(ndlRaw, 0.0);

    // One environment SH source plus the authored vertex emission.
    const float3 kSunColor = float3(0.95, 0.93, 0.86);
    // Light contract (mclib/prop_light_contract.h): the sun colour is Camera::getLight*(I) from the
    // frame S/A/F and the actor's terrain light I carried in inst.actorTint; no light-row read.
    uint lightWord = inst.actorTint;
    bool sunOff = (lightWord & 0x10000u) != 0u;
    float propI = ((lightWord & 0x20000u) != 0u) ? 1.0 : float(lightWord & 0xffffu) / 65535.0;
    float3 contractC = (propI > 0.0)
        ? min(max(floor(round(uEnv.sunLive.rgb * 255.0) * propI + round(uEnv.ambLive.rgb * 255.0)), float3(uFrame.lightFloor)), float3(255.0))
        : max(round(uEnv.ambLive.rgb * 255.0), float3(uFrame.lightFloor));
    bool sunFound = (uFrame.lightingReady != 0) && !sunOff;
    // The live pitch is in propI (terrain light at the live sun) and in ndl above; pitchUndo (encoded, like the seed's x R) puts it back at the authored elevation.
    float3 sunColorFed = sunFound ? contractC / 255.0 * uEnv.pitchUndo.rgb : float3(0.0);
    float3 sunTerm = (uFrame.lightingReady != 0) ? sunColorFed : kSunColor;
    output.vMaterialSun = sunTerm;
    output.vSunColor = sunFound ? sunColorFed : float3(0.0);

    // Every tree uses the same fragment lighting, independent of imported
    // white vertex seeds or quality. Low tiers only omit detail-map sampling.
    if (tree) {
        output.vArgb = float3(0);
        output.vBackArgb = float3(0);
        return output;
    }

    float3 iblTerm = float3(0.0);
    float sunGain = 1.0;
    if (uFrame.iblShStrength > 0.0) {
        float3 shCoeffs[9];
        for (int i = 0; i < 9; ++i) shCoeffs[i] = uEnv.shDiffuse[i].xyz;
        if ((int(uFrame.sway.z + 0.5) & 64) != 0) { sunGain = shProbeSunGain(shCoeffs, surfaceDecodeSrgb(sunTerm), L.z); shRemoveProbeSun(shCoeffs); }   // lab bit 64: the sun only once
        // worldNormal is Stuff-space Y-up (un-swapped), matching static_prop.vert's
        // evalShL2(normalize(worldNormal)) call (SH projector's axis convention).
        iblTerm = evalShL2(normalize(worldNormalStuff), shCoeffs) * uFrame.iblShStrength;
    }

    // ADJUDICATION-1: one ambient source replaces the stacked fills. Preserve
    // HDR material colour and highlights until the output transform.
    // Directional wrap on the orientation-free part (baked seed + ambient): factor 1.0 facing the sun, (1 - strength) facing away; the sun term itself is never
    // scaled. Alpha-test cards (foliage, fences) are two-sided and carry no solid-surface normal, so they stay at 1.0. The IBL fill is added unscaled, as in GL.
    float propDirFactor = 1.0;
    if (!alphaTestPacket) {
        float wrap = 0.5 + 0.5 * dot(nMC2, L);
        propDirFactor = lerp(1.0 - kPropBaseLightDirStrength * propNightDirectShare(), 1.0, wrap);
    }
    // SH evaluates irradiance, not reflected radiance. Apply the Lambert BRDF
    // once, and decode authored light bytes before summing with linear SH.
    float3 linearLight = surfaceDecodeSrgb(seed) * propDirFactor
        + incidentLight(max(iblTerm, float3(0.0)) * forestSky, surfaceDecodeSrgb(sunTerm) * (output.vTree.w * sunGain) * propNightSunWeight(ndl, nMC2), float3(1), 1.0) / 3.14159265
        + surfaceDecodeSrgb(inst.aRGBHighlight.rgb);
    if ((int(uFrame.sway.z + 0.5) & 16) != 0) {
        // Ground bounce (lab, bit 16): light reflected by the ground reaches down- and side-facing surfaces. Constant olive ground, lit by sky and (day) the sun.
        float3 shUp[9];
        for (int i = 0; i < 9; ++i) shUp[i] = uEnv.shDiffuse[i].xyz;
        float3 groundIrr = max(evalShL2(float3(0.0, 1.0, 0.0), shUp), float3(0.0)) * uFrame.iblShStrength
                         + surfaceDecodeSrgb(sunTerm) * max(L.z, 0.0) * 0.5 * (1.0 - uEnv.nightState.z);
        linearLight += float3(0.22, 0.21, 0.11) * groundIrr * (0.5 - 0.5 * nMC2.z) * 0.5 / 3.14159265;
    }
    if (side == 0) output.vArgb = surfaceEncodeSrgb(linearLight);
    else output.vBackArgb = surfaceEncodeSrgb(linearLight);
    }
    return output;
}

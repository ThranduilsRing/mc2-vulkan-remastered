// slang-profile: spirv_1_3
// Ground grass, once per surviving tuft and frame (after the vegetation cull and compact): drops tufts whose painted ground is
// not grassy, sorts the rest into the three distance classes (one indirect draw each) and works out what is constant over a tuft
// (colour of the ground at its foot, ground normal). No history: everything is rebuilt each frame.
#include "terrain/glsl_compat.slang"
#include "include/terrain_frame_ubo_vk_set3.slang"
#include "include/environment_ubo_vk_set3.slang"
[[vk::binding(2, 3)]] Sampler2D<float4> u_colormap;
[[vk::binding(15, 3)]] Sampler2D<float4> u_materialWeights;
[[vk::binding(16, 3)]] Sampler2D<float4> u_macroGradient;
#include "include/snow_cover.slang"
#include "terrain/world_patch_noise.slang"
#include "include/vegetation_structs.slang"
#include "include/grass_common.slang"
struct VegParams { VegParamsData D; };
[[vk::binding(0, 0)]] ConstantBuffer<VegParams> prepParams;
#define D prepParams.D
[[vk::binding(1, 0)]] StructuredBuffer<PackedVegInstance> inst;
[[vk::binding(2, 0)]] StructuredBuffer<uint> dense;
[[vk::binding(3, 0)]] StructuredBuffer<uint> args;          // [8] = tufts drawn
[[vk::binding(4, 0)]] RWStructuredBuffer<uint> tuftList;    // three lists of D.flags.w entries: survivor slots of each class
[[vk::binding(5, 0)]] RWStructuredBuffer<uint4> tuftData;   // per survivor slot: foot colour, packed ground normal
[[vk::binding(6, 0)]] RWStructuredBuffer<uint> draws;       // three VkDrawIndirectCommand

// How grassy the painted map is under a root: green over red and blue. Sand, rock, dirt and snow read 0.
float grassGround(float2 uv) {
    if (uT.colormapReady == 0) return 1.0;
    float3 c = u_colormap.SampleLevel(uv, 0.0).rgb;
    return smoothstep(0.84, 0.95, c.g / max(c.r, 0.004)) * smoothstep(0.10, 0.22, (c.g - c.b) / max(c.g, 0.004));
}
// Dry brush stands on warm brown ground: redder than grass, not grey rock, darker than beach sand, off the shore and off
// steep faces, in fields with gaps.
float dryGround(float2 uv, float3 root, float3 rootN, bool desert) {
    if (uT.colormapReady == 0) return 0.0;
    float3 c = u_colormap.SampleLevel(uv, 0.0).rgb;
    float r = max(c.r, 0.004), lum = dot(c, float3(0.299, 0.587, 0.114));
    float brown = smoothstep(0.70, 0.80, c.g / r) * (1.0 - smoothstep(0.93, 1.0, c.g / r)) * smoothstep(0.18, 0.30, (c.r - c.b) / r);
    float field = smoothstep(0.34, 0.50, wpn_value(root.xy / 610.0) * 0.65 + wpn_value(root.xy / 170.0) * 0.35);
    // Desert sets are bright sand all over: any warm ground will do, but the brush stays thinner.
    if (desert) brown = 0.65 * smoothstep(0.08, 0.20, (c.r - c.b) / r);
    return brown * field * smoothstep(0.10, 0.18, lum) * (1.0 - smoothstep(desert ? 0.70 : 0.40, desert ? 0.80 : 0.47, lum)) *
           smoothstep(12.0, 40.0, root.z - uT.shorelineWaterElev) * smoothstep(0.86, 0.93, rootN.z);
}
// The visible ground under a tuft, as terrain_tier1_baked.frag shades it on average: material tint, mottle, night roll-off.
float3 grassFootColor(float3 root, float2 uv, float footprintWU) {
    float3 base = uT.colormapReady != 0 ? u_colormap.SampleLevel(uv, 0.0).rgb : float3(0.4, 0.45, 0.25);
    float lum = dot(base, float3(0.299, 0.587, 0.114));
    base = lerp(base, float3(uT.tintGrassR, uT.tintGrassG, uT.tintGrassB), lerp(0.18, 0.50, smoothstep(0.1, 0.6, lum)) * uT.tintStrengthScale);
    if ((uT.groundRockLook & 33) != 0 && uEnv.sceneLight.x < 1.0) {
        float night = saturate((1.0 - uEnv.sceneLight.x) / 0.45);
        float gl = dot(base, float3(0.299, 0.587, 0.114));
        bool gentle = (uT.groundRockLook & 32) != 0;
        float knee = gentle ? 0.32 : 0.18;
        float gc = gl > knee ? knee * pow(gl / knee, gentle ? 0.55 : 0.25) : gl;
        float3 moonTint = float3(0.97, 1.0, 1.04);
        float3 moon = lerp(base, float3(gl), 0.5) * (gc / max(gl, 1e-4)) * (moonTint / dot(moonTint, float3(0.299, 0.587, 0.114)));
        base = lerp(base, moon, night);
    }
    if ((uT.groundRockLook & 192) != 0 && uEnv.sceneLight.x < 1.0)
        base *= lerp(1.0, (uT.groundRockLook & 128) != 0 ? 0.35 : 0.55, saturate((1.0 - uEnv.sceneLight.x) / 0.45));
    if (uT.groundMottleOn != 0) {
        float3 mottle = worldPatchColor(worldPatchField(root.xy, footprintWU), 0.0);
        float lb = dot(base, float3(0.299, 0.587, 0.114));
        float keep = lerp(1.0, 0.25, smoothstep(0.12, 0.26, lb));
        mottle *= lerp(1.0, clamp(lb / max(dot(mottle, float3(0.299, 0.587, 0.114)), 1e-3), 0.3, 1.5), keep);
        base = lerp(base, mottle, 0.9);
    }
    return base;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 gid : SV_DispatchThreadID) {
    uint slot = gid.x;
    if (slot >= args[8]) return;
    uint denseId = dense[slot];
    if (denseId == 0x7fffffffu) return;
    VegInstance i = unpackVegetation(inst[denseId & 0x7fffffffu]);
    if (!vegIsTuft(i, D) || (i.atlasFrame & 56u) == 40u) return;   // rocks are drawn by the card pass; fringe slots draw nothing
    // Snow buries the plants: full below a quarter cover, none above .55.
    if (groundSnowCover(i.pos.xy) > 0.25 + 0.30 * frac(i.seed * 53.17)) return;
    float2 uv = float2((i.pos.x - uT.atlasTopLeftX) * uT.atlasOneOverWorldUnits, (uT.atlasTopLeftY - i.pos.y) * uT.atlasOneOverWorldUnits);
    bool desert = (D.flags.z & 1u) != 0u, nearTree = (i.atlasFrame & 4u) != 0u;
    bool weed = (i.atlasFrame & 64u) != 0u;   // in a joint or crack of the airfield: the painted map under it is concrete
    float grass = weed ? 1.0 : desert ? 0.0 : grassGround(uv);
    float2 cell = float2(i.pos.x + uT.halfMap, uT.halfMap - i.pos.y) / 128.0;
    float3 rootN = normalize(float3(u_macroGradient.SampleLevel((cell + 1.5) / float(uT.mapSide + 2), 0.0).rg, 1.0));
    float pick = frac(i.seed * 29.73 + 0.31);
    bool dry = false;
    BrushSpot spot = BrushSpot(0u, 0.0, float2(0.0, 0.0));
    float crown = weed || (i.atlasFrame & 8u) == 0u ? 0.0 : float(i.atlasFrame & 3u) / 3.0;   // 1 = under closed tree crowns
    if (nearTree && !desert && !weed) {
        // Leafy plants in patches under and around the trees; not on snow, bare grey rock or steep faces.
        float3 c = uT.colormapReady != 0 ? u_colormap.SampleLevel(uv, 0.0).rgb : float3(0.3, 0.4, 0.2);
        float most = max(max(c.r, c.g), max(c.b, 0.004)), least = min(min(c.r, c.g), c.b);
        if ((most - least) / most > 0.14 && most < 0.55 && rootN.z > 0.88) {
            // Ferns in groups, low leaves between and around them, grass and single twigs in the rest.
            float group = grassPatch(i.pos.xy, 58.0, 21.0) * 0.7 + grassPatch(i.pos.xy, 19.0, 22.0) * 0.3, own = frac(i.seed * 37.1 + 0.23);
            uint kind = group > 0.45 && own < 0.38 ? 4u : group > lerp(0.36, 0.54, crown) && own < lerp(0.90, 0.55, crown) ? 6u : 7u;
            if (kind != 7u) { dry = true; spot = BrushSpot(kind, saturate((0.62 - group) * 4.0), float2(1.0, 0.0)); }
        }
    }
    if (dry) grass = 1.0;
    else if (pick >= grass) {
        float stalks = dryGround(uv, i.pos, rootN, desert);
        if (desert && nearTree) stalks = max(stalks, 0.8 * smoothstep(0.86, 0.93, rootN.z));
        if (stalks < 0.05 || !brushSpot(i.pos.xy, i.seed, stalks, spot)) return;
        if (spot.kind == 3u && crown > 0.2) return;   // lone stalks stand in the light
        dry = true; grass = 1.0;
    }
    // Under closed crowns the grass keeps about an eighth of its tufts, in groups; litter and undergrowth have the rest.
    if (!dry && grassPatch(i.pos.xy, 24.0, 31.0) * 0.75 + frac(i.seed * 71.9 + 0.13) * 0.25 > lerp(1.0, 0.284, crown)) return;
    float dj = grassClassDistance(i.pos, i.seed, D.cam.xyz);
    if (dry) dj *= plantNearScale(spot.kind);
    uint cls = dj < kGrassMidWU ? 0u : dj < kGrassFarWU ? 1u : 2u;
    float footprintWU = max(dot(D.clipRow, float4(i.pos, 1.0)), 1.0) / max(D.misc.y, 1.0);
    float3 foot = grassFootColor(i.pos, uv, footprintWU);
    if ((uT.groundRockLook & 32768) != 0)   // the forest floor is brown humus and litter (terrain_forest_floor.slang), not the painted ground
        foot = lerp(foot, float3(1.18, 0.97, 0.74) * (0.85 * dot(foot, float3(0.299, 0.587, 0.114))), 0.55 * crown);
    if (weed) { dry = true; spot = BrushSpot(5u, 0.0, float2(1.0, 0.0)); }   // drawn as its own kind; the foot keeps the paving's colour
    uint normal = packRootNormal(rootN, grass, dry);
    tuftData[slot] = dry ? packBrush(foot, spot, normal) : uint4(asuint(foot), normal);
    uint n;
    InterlockedAdd(draws[cls * 4u + 1u], 1u, n);
    tuftList[cls * D.flags.w + n] = slot;
}

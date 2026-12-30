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
    float grass = grassGround(uv);
    if (frac(i.seed * 29.73 + 0.31) >= grass) return;
    float dj = grassClassDistance(i.pos, i.seed, D.cam.xyz);
    uint cls = dj < kGrassMidWU ? 0u : dj < kGrassFarWU ? 1u : 2u;
    float2 cell = float2(i.pos.x + uT.halfMap, uT.halfMap - i.pos.y) / 128.0;
    float3 rootN = normalize(float3(u_macroGradient.SampleLevel((cell + 1.5) / float(uT.mapSide + 2), 0.0).rg, 1.0));
    float footprintWU = max(dot(D.clipRow, float4(i.pos, 1.0)), 1.0) / max(D.misc.y, 1.0);
    float3 foot = grassFootColor(i.pos, uv, footprintWU);
    tuftData[slot] = uint4(asuint(foot), packRootNormal(rootN, grass));
    uint n;
    InterlockedAdd(draws[cls * 4u + 1u], 1u, n);
    tuftList[cls * D.flags.w + n] = slot;
}

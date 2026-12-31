// Ground grass blades: one indirect draw per distance class, instances from grass_prep.comp. The strip repeats each blade's first and
// last vertex, so neighbouring blades join with empty triangles. No textures and no earlier frames.
struct VfxVsParams {
    row_major float4x4 worldToClipGL;
    float4 camRight;
    float4 camUp;
};
[[vk::binding(0, 0)]] ConstantBuffer<VfxVsParams> U;
#include "include/vegetation_structs.slang"
#include "include/grass_common.slang"
[[vk::binding(0, 2)]] StructuredBuffer<PackedVegInstance> inst;
[[vk::binding(1, 2)]] StructuredBuffer<uint> dense;
struct VegDrawParams { VegParamsData D; };
[[vk::binding(2, 2)]] ConstantBuffer<VegDrawParams> vegDrawParams;
#define D vegDrawParams.D
[[vk::binding(3, 2)]] StructuredBuffer<uint> footprintWords;
// data: [0] = mean blade colour, then 8 tufts x 16 blades x 4 spine points (xyz, half width), tuft height = 1.
[[vk::binding(4, 2)]] StructuredBuffer<float4> grassBlades;
[[vk::binding(5, 2)]] StructuredBuffer<uint> tuftList;
[[vk::binding(6, 2)]] StructuredBuffer<uint4> tuftData;

struct GrassOut {
    float4 position : SV_Position;
    [[vk::location(0)]] nointerpolation float3 footColor;
    [[vk::location(1)]] nointerpolation float3 topColor;
    [[vk::location(2)]] float tip;
    [[vk::location(3)]] float3 cardNormal;
    [[vk::location(4)]] float3 worldPos;
    [[vk::location(5)]] nointerpolation float3 rootNormal;
    [[vk::location(6)]] nointerpolation float3 footPos;
};

[shader("vertex")]
GrassOut main(uint vertexID : SV_VulkanVertexID, uint instanceID : SV_VulkanInstanceID) {
    GrassOut o;
    uint cls = vertexID / kGrassClassVerts, v = vertexID % kGrassClassVerts;
    uint points = 4u - cls, perBlade = points * 2u + 2u;
    uint blade = v / perBlade, c = v % perBlade;
    uint k = uint(clamp(int(c) - 1, 0, int(points * 2u) - 1)), level = k / 2u;
    float side = (k & 1u) != 0u ? 1.0 : -1.0;
    uint slot = tuftList[cls * D.flags.w + instanceID];
    uint denseId = dense[slot];
    VegInstance i = unpackVegetation(inst[denseId & 0x7fffffffu]);
    uint4 data = tuftData[slot];
    float3 foot = asfloat(data.xyz);
    float grass = float(data.w >> 24u) / 255.0;
    float d = max(distance(i.pos, D.cam.xyz), 1.0);
    float dj = grassClassDistance(i.pos, i.seed, D.cam.xyz);
    // 0 at the near side of a class, 1 where the next class takes over.
    float morph = cls == 2u ? 0.0 : saturate((dj / (cls == 0u ? kGrassMidWU : kGrassFarWU) - 0.7) / 0.3);
    float wide = cls == 0u ? lerp(1.0, kGrassWideMid, morph) : cls == 1u ? lerp(kGrassWideMid, kGrassWideFar, morph) : kGrassWideFar;
    if (cls != 2u && blade >= (cls == 0u ? 8u : 4u)) wide = (cls == 0u ? 1.0 : kGrassWideMid) * (1.0 - morph);
    float far = clamp(d / kGrassNearWU, 1.0, 2.6);                       // fewer survivors: each one is wider
    float height = i.scale * vegLodScale(i, D) * lerp(0.65, 1.0, grass);
    if (blade >= 10u) height *= saturate(2.0 - d / kGrassNearWU);        // the short outer blades leave first
    if ((denseId & 0x80000000u) != 0u) {
        for (uint f = 0u; f < uint(D.grid.w); ++f) {
            uint base = uint(D.grid.z) + f * 4u;
            float3 mech = asfloat(uint3(footprintWords[base], footprintWords[base + 1u], footprintWords[base + 2u]));
            height *= lerp(0.35, 1.0, smoothstep(mech.z, mech.z * 1.3 + 1.0, length(i.pos.xy - mech.xy)));
        }
    }
    uint shape = uint(frac(i.seed * 13.37) * 8.0) & 7u;
    uint first = 1u + (shape * 16u + blade) * 4u;
    float4 s[4] = { grassBlades[first], grassBlades[first + 1u], grassBlades[first + 2u], grassBlades[first + 3u] };
    // Spine points that the next class does not have move onto its chord before the hand-over.
    float4 p, q;
    float t, sign_ = level + 1u == points ? -1.0 : 1.0;
    if (cls == 0u) {
        float4 s1 = lerp(s[1], (s[0] + s[2]) * 0.5, morph);
        p = level == 0u ? s[0] : level == 1u ? s1 : level == 2u ? s[2] : s[3];
        q = level == 0u ? s1 : level == 1u ? s[2] : level == 2u ? s[3] : s[2];
        t = float(level) / 3.0;
    } else if (cls == 1u) {
        float4 s2 = lerp(s[2], lerp(s[0], s[3], 2.0 / 3.0), morph);
        p = level == 0u ? s[0] : level == 1u ? s2 : s[3];
        q = level == 0u ? s2 : level == 1u ? s[3] : s2;
        t = level == 0u ? 0.0 : level == 1u ? 2.0 / 3.0 : 1.0;
    } else {
        p = level == 0u ? s[0] : s[3];
        q = level == 0u ? s[3] : s[0];
        t = float(level);
    }
    float cy = cos(i.yaw), sy = sin(i.yaw);
    float3 local = float3(p.x * cy - p.y * sy, p.x * sy + p.y * cy, p.z) * height;
    float3 along = float3((q.x - p.x) * cy - (q.y - p.y) * sy, (q.x - p.x) * sy + (q.y - p.y) * cy, q.z - p.z) * sign_;
    float2 out_ = float2((s[3].x - s[0].x) * cy - (s[3].y - s[0].y) * sy, (s[3].x - s[0].x) * sy + (s[3].y - s[0].y) * cy);
    out_ = normalize(out_ + float2(0.0001, 0.0));
    float3 world = i.pos + local;
    float sway = sin(D.misc.w * 1.4 + i.pos.x * 0.031 + i.pos.y * 0.022 + i.seed * 6.28) * float(D.flags.y & 255u) * (1.0 / 128.0);
    world.xy += float2(0.8192, 0.5736) * (sway * 0.08 * t * t * height);
    // The ribbon turns to the camera (never edge-on); its half width never falls under half a pixel, so blades do not sparkle.
    float3 across = cross(normalize(along), normalize(D.cam.xyz - world));
    across = dot(across, across) > 1e-6 ? normalize(across) : float3(-out_.y, out_.x, 0.0);
    float pixelWU = max(dot(D.clipRow, float4(world, 1.0)), 1.0) / max(D.misc.y, 1.0);
    float half_ = max(p.w * height * far, pixelWU * (t >= 1.0 ? 0.1 : 0.55) * saturate(height)) * wide;
    world += across * (side * half_);
    float3 n = cross(float3(-out_.y, out_.x, 0.0), normalize(along));
    o.cardNormal = n.z < 0.0 ? -n : n;
    // Feet take the ground's colour; the blade grows lighter and toward its own green up to the tip.
    float hue = frac(float(blade) * 0.618 + i.seed * 7.7);
    float exposure = clamp(dot(foot, float3(0.299, 0.587, 0.114)) / 0.34, 0.2, 1.3);
    float3 top = lerp(foot * 1.32, grassBlades[0].rgb * exposure * 1.7, 0.42) * lerp(0.84, 1.18, hue);
    if (hue > 0.86) top = lerp(top, float3(0.62, 0.54, 0.30) * exposure, 0.45);   // a few dry blades
    o.footColor = foot * 0.92;
    o.topColor = top;
    o.tip = t;
    o.rootNormal = unpackRootNormal(data.w);
    o.worldPos = world;
    o.footPos = i.pos + float3(0.0, 0.0, 1.0);
    o.position = mul(transpose(U.worldToClipGL), float4(world, 1.0));
    return o;
}

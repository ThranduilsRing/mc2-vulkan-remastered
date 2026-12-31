// Ground grass blades: one indirect draw per distance class, instances from grass_prep.comp. The strip repeats each blade's first and
// last vertex, so neighbouring blades join with empty triangles. No textures and no earlier frames.
struct VfxVsParams {
    row_major float4x4 worldToClipGL;
    float4 camRight;
    float4 camUp;
};
[[vk::binding(0, 0)]] ConstantBuffer<VfxVsParams> U;
#ifdef GRASS_SHADOW
#include "include/environment_ubo_vk_set3.slang"
#endif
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

float brushHash(float seed, uint n) { return frac(sin(seed * 91.7 + float(n) * 12.9898) * 43758.547); }

// Dry brush, bare twigs: blades 0-3 are crooked stems that splay from the foot, each later blade forks off one of them.
void brushTwig(float seed, uint blade, out float4 s[4]) {
    uint stem = blade & 3u, ring = blade >> 2u;
    float a = float(stem) * 1.571 + brushHash(seed, stem) * 1.3, splay = lerp(0.16, 0.52, brushHash(seed, stem + 4u));
    float tall = lerp(0.55, 1.0, brushHash(seed, stem + 8u)), kink = (brushHash(seed, stem + 12u) - 0.5) * 0.16;
    float3 dir = float3(cos(a), sin(a), 0.0), perp = float3(-dir.y, dir.x, 0.0), up = float3(0.0, 0.0, tall);
    float3 p1 = dir * (splay * 0.30) + perp * kink + up * 0.36, p2 = dir * (splay * 0.72) - perp * (kink * 0.7) + up * 0.70;
    s[0] = float4(dir * 0.02, 0.011);
    s[1] = float4(p1, 0.009);
    s[2] = float4(p2, 0.007);
    s[3] = float4(dir * splay + perp * (kink * 0.4) + up, 0.004);
    if (ring == 0u) return;
    float3 from = ring == 1u ? p1 : p2;
    float turn = a + (ring == 2u ? -1.0 : 1.0) * lerp(0.6, 1.4, brushHash(seed, blade + 16u));
    float len = tall * lerp(0.20, 0.42, brushHash(seed, blade + 32u));
    float3 side = float3(cos(turn), sin(turn), 0.0) * len, rise = float3(0.0, 0.0, len * lerp(0.5, 1.1, brushHash(seed, blade + 48u)));
    s[0] = float4(from, 0.006);
    s[1] = float4(from + side * 0.42 + rise * 0.24, 0.005);
    s[2] = float4(from + side * 0.68 + rise * 0.66, 0.0045);
    s[3] = float4(from + side + rise, 0.003);
}

// Fern: four arching fronds. Blades 0-3 are the midribs, the others cross a frond as a pair of leaflets, shorter toward its tip.
// With distance the leaflets fold away and the midrib widens to the whole frond (broad = 1).
void fernBlade(float seed, uint blade, float broad, out float4 s[4]) {
    uint frond = blade & 3u, ring = blade >> 2u;
    float a = float(frond) * 1.571 + (brushHash(seed, frond) - 0.5) * 1.2, reach = lerp(0.65, 1.05, brushHash(seed, frond + 4u)), up = lerp(0.42, 0.80, brushHash(seed, frond + 8u));
    float3 dir = float3(cos(a), sin(a), 0.0), perp = float3(-dir.y, dir.x, 0.0);
    float3 q[4] = { dir * 0.02, dir * (reach * 0.33) + float3(0.0, 0.0, up * 0.72), dir * (reach * 0.70) + float3(0.0, 0.0, up), dir * reach + float3(0.0, 0.0, up * 0.72) };
    if (ring == 0u) {
        s[0] = float4(q[0], 0.006); s[1] = float4(q[1], lerp(0.008, 0.055, broad));
        s[2] = float4(q[2], lerp(0.006, 0.040, broad)); s[3] = float4(q[3], 0.003);
        return;
    }
    float u = lerp(0.20, 0.94, (float(ring) - 0.5) * 0.2) * 3.0;
    uint k = min(uint(u), 2u);
    float3 mid = lerp(q[k], q[k + 1u], u - float(k)), fwd = normalize(q[k + 1u] - q[k]);
    float span = lerp(0.27, 0.07, u / 3.0), w = 0.026 * (1.0 - 0.4 * u / 3.0);
    float3 sweep = fwd * (span * 0.35);
    s[0] = float4(mid - perp * span + sweep - float3(0.0, 0.0, span * 0.18), 0.002);
    s[1] = float4(mid - perp * (span * 0.45) + sweep * 0.4, w);
    s[2] = float4(mid + perp * (span * 0.45) + sweep * 0.4, w);
    s[3] = float4(mid + perp * span + sweep - float3(0.0, 0.0, span * 0.18), 0.002);
}
// The same fern beside the eye: three fronds (blades 0-2) with seven pairs of pointed, forward-swept leaflets each, set closer and far
// smaller than the pairs seen from above. plane: the way across a leaflet that keeps it lying in its frond.
void fernNear(float seed, uint blade, out float4 s[4], out float3 plane) {
    uint frond = blade % 3u;
    float a = float(frond) * 2.094 + (brushHash(seed, frond) - 0.5) * 1.2, reach = lerp(0.65, 1.05, brushHash(seed, frond + 4u)), up = lerp(0.42, 0.80, brushHash(seed, frond + 8u));
    float3 dir = float3(cos(a), sin(a), 0.0), perp = float3(-dir.y, dir.x, 0.0);
    float3 q[4] = { dir * 0.02, dir * (reach * 0.33) + float3(0.0, 0.0, up * 0.72), dir * (reach * 0.70) + float3(0.0, 0.0, up), dir * reach + float3(0.0, 0.0, up * 0.72) };
    plane = perp;
    if (blade < 3u) { s[0] = float4(q[0], 0.006); s[1] = float4(q[1], 0.005); s[2] = float4(q[2], 0.004); s[3] = float4(q[3], 0.002); return; }
    float part = (float(blade / 3u) - 0.5) / 7.0, u = lerp(0.50, 2.94, part);
    uint k = min(uint(u), 2u);
    float3 mid = lerp(q[k], q[k + 1u], u - float(k)), fwd = normalize(q[k + 1u] - q[k]);
    float span = lerp(0.24, 0.05, part * part) * lerp(0.85, 1.15, brushHash(seed, blade + 110u)), w = lerp(0.034, 0.014, part);
    float3 tip = fwd * (span * 0.38) - float3(0.0, 0.0, span * 0.16);
    plane = fwd;
    s[0] = float4(mid - perp * span + tip, 0.001); s[1] = float4(mid - perp * (span * 0.22) + tip * 0.10, w);
    s[2] = float4(mid + perp * (span * 0.22) + tip * 0.10, w); s[3] = float4(mid + perp * span + tip, 0.001);
}
// Low leaf cover: small broad leaves scattered over the tuft's place, each with its own tilt.
void coverLeaf(float seed, uint blade, out float4 s[4]) {
    float a = float(blade) * 2.39996 + brushHash(seed, 72u) * 6.283, r = 0.85 * sqrt((float(blade) + 0.5) / 24.0), turn = a + brushHash(seed, blade) * 4.0;
    float3 at = float3(cos(a) * r, sin(a) * r, lerp(0.05, 0.26, brushHash(seed, blade + 30u)));
    float len = lerp(0.16, 0.30, brushHash(seed, blade + 60u));
    float3 way = float3(cos(turn), sin(turn), lerp(-0.25, 0.45, brushHash(seed, blade + 90u))) * len;
    s[0] = float4(at, 0.004); s[1] = float4(at + way * 0.32, len * 0.34); s[2] = float4(at + way * 0.68, len * 0.30); s[3] = float4(at + way, 0.003);
}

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
    float grass = float((data.w >> 24u) & 127u) / 127.0;
    bool dry = (data.w >> 31u) != 0u;   // dry brush: spinifex clumps, grey bushes, burnt twigs, lone stalks
    float3 foot = dry ? brushFoot(data) : asfloat(data.xyz);
    uint kind = data.y & 7u;
    float reach = float((data.y >> 3u) & 255u) / 255.0;
    bool twig = dry && (kind == 1u || kind == 2u), fern = dry && kind == 4u, cover = dry && kind == 6u;
    bool weed = dry && kind == 5u, dead = weed && frac(i.seed * 7.13) > 0.50;
    bool tallStalk = dry && !twig && !weed && !fern && !cover && (kind == 3u ? blade < 1u + uint(brushHash(i.seed, 75u) * 2.6) : blade == 0u && frac(i.seed * 23.7) < 0.45);
    float d = max(distance(i.pos, D.cam.xyz), 1.0);
    float dj = grassClassDistance(i.pos, i.seed, D.cam.xyz) * (dry ? plantNearScale(kind) : 1.0);
    // 0 at the near side of a class, 1 where the next class takes over.
    float morph = cls == 2u ? 0.0 : saturate((dj / (cls == 0u ? kGrassMidWU : kGrassFarWU) - 0.7) / 0.3);
    float wide = cls == 0u ? lerp(1.0, kGrassWideMid, morph) : cls == 1u ? lerp(kGrassWideMid, kGrassWideFar, morph) : kGrassWideFar;
    if (cls != 2u && blade >= (cls == 0u ? 12u : 6u)) wide = (cls == 0u ? 1.0 : kGrassWideMid) * (1.0 - morph);
    if (fern || cover) wide = plantWiden(kind, wide);   // widening strands keeps a meadow closed; a leaf becomes a plate
    float far = clamp(d / kGrassNearWU, 1.0, 2.6);                       // fewer survivors: each one is wider
    float height = i.scale * vegLodScale(i, D) * lerp(0.65, 1.0, grass);
    if (!dry && (i.atlasFrame & 8u) != 0u) height *= 1.0 - 0.12 * float(i.atlasFrame & 3u);   // lower under closed crowns
    // A clump is a dome: full height in the middle, half at the rim. Single flowering stalks stand well above it.
    if (weed) {   // four to fourteen blades of unequal length
        float own = brushHash(i.seed, blade + 80u);
        height *= float(blade) < lerp(4.0, 14.0, brushHash(i.seed, 70u)) ? lerp(0.35, 1.0, own) * (dead ? 0.8 : 1.0) : 0.0;
    } else if (dry) {
        float dome = sqrt(max(1.0 - reach * reach, 0.0)), own = brushHash(i.seed, blade + 80u);
        height *= tallStalk ? lerp(0.9, 1.7, own) : kind == 0u ? lerp(0.55, 1.35, dome) * lerp(0.60, 1.10, own)
                : fern ? lerp(0.95, 1.55, dome) * lerp(0.7, 1.1, brushHash(i.seed, 71u)) : cover ? 0.95
                : kind == 1u ? lerp(0.55, 1.05, dome) : kind == 2u ? lerp(1.3, 2.0, brushHash(i.seed, 71u)) : 0.45 * own;
    }
    float patchA = grassPatch(i.pos.xy, 95.0, 11.0), patchB = grassPatch(i.pos.xy, 31.0, 12.0);
    // Green grass is uneven: low worn places, taller islands, and every blade its own length.
    float tall = saturate(patchA * 0.75 + patchB * 0.55 - 0.10);
    if (!dry) height *= lerp(0.42, 1.30, tall) * lerp(0.45, 1.12, brushHash(i.seed, blade + 80u));
    if (blade >= 15u && !twig && !fern && !cover) height *= saturate(2.0 - d / kGrassNearWU);        // the short outer blades leave first
    if ((denseId & 0x80000000u) != 0u) {
        for (uint f = 0u; f < uint(D.grid.w); ++f) {
            uint base = uint(D.grid.z) + f * 4u;
            float3 mech = asfloat(uint3(footprintWords[base], footprintWords[base + 1u], footprintWords[base + 2u]));
            height *= lerp(0.35, 1.0, smoothstep(mech.z, mech.z * 1.3 + 1.0, length(i.pos.xy - mech.xy)));
        }
    }
    uint shape = uint(frac(i.seed * 13.37) * 8.0) & 7u;
    uint first = 1u + (((shape + (blade >> 4u) * 3u) & 7u) * 16u + (blade & 15u)) * 4u;
    float4 s[4] = { grassBlades[first], grassBlades[first + 1u], grassBlades[first + 2u], grassBlades[first + 3u] };
    if (!dry) {   // thin blades, leaning a little together
        float lean = grassPatch(i.pos.xy, 60.0, 13.0) * 9.42 - i.yaw, bend = lerp(0.05, 0.38, brushHash(i.seed, blade + 100u));
        float2 off = float2(cos(lean), sin(lean)) * bend;
        float slim = lerp(0.34, 0.58, brushHash(i.seed, blade + 120u));
        s[0] = float4(s[0].xyz, s[0].w * slim);
        s[1] = float4(s[1].xy + off * 0.15, s[1].z, s[1].w * slim);
        s[2] = float4(s[2].xy + off * 0.50, s[2].z * (1.0 - bend * 0.12), s[2].w * slim);
        s[3] = float4(s[3].xy + off, s[3].z * (1.0 - bend * 0.30), s[3].w * slim * 0.5);
    }
    // Beside the eye (a pilot, not the commander's camera) a leaf that turns its flat side to the camera is a plate: it lies as it grows.
    float close = cls == 0u && (fern || cover) ? 1.0 - (fern ? smoothstep(300.0, 560.0, d) : smoothstep(110.0, 260.0, d)) : 0.0;
    float3 plane = float3(0.0);
    if (fern || cover) height *= fern ? smoothstep(22.0, 120.0, d) : smoothstep(8.0, 45.0, d);   // 24 blades are too few for a plant that fills the view: none right at the eye
    if (twig) {
        brushTwig(i.seed, blade, s);
    } else if (fern) {
        fernBlade(i.seed, blade, saturate(dj / (kGrassMidWU * 1.1) - 0.45), s);
        if (close > 0.0) {
            float4 own[4];
            fernNear(i.seed, blade, own, plane);
            for (uint n = 0u; n < 4u; ++n) s[n] = lerp(s[n], own[n], close);
        }
    } else if (cover) {
        coverLeaf(i.seed, blade, s);
        plane = float3(s[0].y - s[3].y, s[3].x - s[0].x, 0.0);
        for (uint n = 0u; n < 4u; ++n) s[n] = float4(lerp(s[n].xyz, s[0].xyz, close * 0.45), s[n].w * (1.0 - 0.45 * close));   // and smaller
    } else if (dry) {
        // Fine blades that spray outward: more so at the rim of the clump. Turned back by the tuft's yaw, which is applied below.
        float a = float(blade) * 2.39996 + brushHash(i.seed, 72u) * 6.283, clump = asfloat(data.z) - i.yaw;
        float2 own = float2(cos(a), sin(a)) * lerp(0.15, 0.50, brushHash(i.seed, blade + 100u));
        float2 lean = tallStalk ? own * 0.35 : own + float2(cos(clump), sin(clump)) * (reach * 0.65);
        float2 base = s[0].xy * 0.8;
        if (tallStalk) lean = normalize(base + own * 0.05) * lerp(0.08, 0.30, brushHash(i.seed, blade + 100u));   // away from each other, never tip to tip
        s[0] = float4(base, 0.0, 0.009);
        s[1] = float4(base + lean * 0.26, 0.44, 0.008);
        s[2] = float4(base + lean * 0.62, 0.80, 0.006);
        s[3] = float4(base + lean * 1.05, 1.0, 0.003);
        if (tallStalk) { s[0].w = 0.0035; s[1].w = 0.003; s[2].w = 0.0025; s[3].w = 0.0015; wide = min(wide, 1.3); }
        if (weed) {   // a narrow foot, every blade its own way; the whole tuft leans, a few blades lie on the ground
            bool lies = brushHash(i.seed, blade + 140u) < (dead ? 0.45 : 0.16);
            float turn = brushHash(i.seed, 73u) * 6.283;
            float2 way = own * (lies ? 2.2 : 1.1) + float2(cos(turn), sin(turn)) * 0.30 * brushHash(i.seed, 74u);
            float2 at = own * 0.22;
            float top = lies ? 0.22 : 1.0, slim = lerp(0.7, 1.3, brushHash(i.seed, blade + 120u));
            s[0] = float4(at, 0.0, 0.026 * slim);
            s[1] = float4(at + way * 0.24, 0.46 * (lies ? 0.5 : 1.0), 0.030 * slim);
            s[2] = float4(at + way * 0.62, lies ? 0.26 : 0.80, 0.022 * slim);
            s[3] = float4(at + way * 1.10, top * 0.92, 0.003);
        }
    }
    // A spine point that the next class does not have slides into the root before the hand-over, with its width, wind and direction:
    // then both classes draw the same ribbon (on the chord it kept its own width and wind, and the blade jumped).
    float4 p, q;
    float t, sign_ = level + 1u == points ? -1.0 : 1.0;
    if (cls == 0u) {
        float4 s1 = lerp(s[1], s[0], morph);
        p = level == 0u ? s[0] : level == 1u ? s1 : level == 2u ? s[2] : s[3];
        q = level == 0u ? lerp(s[1], s[2], morph) : level == 1u ? s[2] : level == 2u ? s[3] : s[2];
        t = level == 1u ? (1.0 - morph) / 3.0 : float(level) / 3.0;
    } else if (cls == 1u) {
        float4 s2 = lerp(s[2], s[0], morph);
        p = level == 0u ? s[0] : level == 1u ? s2 : s[3];
        q = level == 0u ? lerp(s[2], s[3], morph) : level == 1u ? s[3] : s2;
        t = level == 0u ? 0.0 : level == 1u ? (1.0 - morph) * (2.0 / 3.0) : 1.0;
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
    world.xy += float2(0.8192, 0.5736) * (sway * 0.08 * (twig ? 0.3 * p.z * p.z : t * t) * height);
    // The ribbon turns to the camera (never edge-on); its half width never falls under half a pixel, so blades do not sparkle.
    float3 across = cross(normalize(along), normalize(D.cam.xyz - world));
    across = dot(across, across) > 1e-6 ? normalize(across) : float3(-out_.y, out_.x, 0.0);
    if (close > 0.0) {   // one side for the whole leaf, else it would twist
        float3 lying = normalize(float3(plane.x * cy - plane.y * sy, plane.x * sy + plane.y * cy, plane.z) + float3(0.0, 0.0, 1e-4));
        float3 chord = float3((s[3].x - s[0].x) * cy - (s[3].y - s[0].y) * sy, (s[3].x - s[0].x) * sy + (s[3].y - s[0].y) * cy, s[3].z - s[0].z);
        across = normalize(lerp(across, dot(cross(chord, D.cam.xyz - i.pos), lying) < 0.0 ? -lying : lying, close));
    }
    float pixelWU = max(dot(D.clipRow, float4(world, 1.0)), 1.0) / max(D.misc.y, 1.0);
    float half_ = max(p.w * height * far, pixelWU * (t >= 1.0 ? 0.1 : 0.55) * saturate(height)) * wide;
#ifdef GRASS_SHADOW
    // The blade laid on the ground away from the sun, half of the near blades; gone where the tufts are a few pixels high.
    float3 groundN = unpackRootNormal(data.w), sun = normalize(uEnv.sunDirLive.xyz);
    float climb = max(dot(sun, groundN), 0.35);
    // Thin blades let light through: their shadow stays short, about half of the height above the ground at every point.
    float3 slide = (groundN * dot(sun, groundN) - sun) / climb;
    slide *= min(1.0, 0.6 / max(length(slide), 1e-4));
    float3 root = i.pos + float3(0.0, 0.0, weed ? 0.05 : 0.5);   // the ground itself: the placer sinks the feet by this much (VegetationAdapter.cpp)
    float lift = max(dot(world - root, groundN), 0.0);
    float3 stem = twig ? float3(0.0) : float3(s[0].x * cy - s[0].y * sy, s[0].x * sy + s[0].y * cy, 0.0) * height;
    stem -= groundN * dot(stem, groundN);   // on a slope the shadow stays on the ground
    float3 lie = world - root - groundN * lift - stem + slide * lift;
    lie *= min(1.0, 0.6 * lift / max(length(lie), 1e-4));
    float3 flat = along - groundN * dot(along, groundN) + slide * dot(along, groundN);
    across = dot(flat, flat) > 1e-6 ? normalize(cross(groundN, flat)) : float3(1.0, 0.0, 0.0);
    world = root + stem + lie;
    // The sun is a disc: the way the light runs from the blade to the ground, long under a low sun, widens the shadow and pales it.
    float blur = lift / climb * 0.02, soft = half_ / max(half_ + blur, 1e-4);
    half_ += blur;
    if ((cls == 0u && blade >= 12u) || sun.z < 0.05 || dot(sun, groundN) < 0.05) half_ = 0.0;   // no sun, no shadow
    world += groundN * 0.06;
#endif
    world += across * (side * half_);
    float3 n = cross(float3(-out_.y, out_.x, 0.0), normalize(along));
    if (close > 0.0) n = lerp(normalize(n), normalize(cross(across, normalize(along))) * (cross(across, along).z < 0.0 ? -1.0 : 1.0), close);
    o.cardNormal = n.z < 0.0 ? -n : n;
    // Feet take the ground's colour; the blade grows lighter and toward its own green up to the tip.
    float hue = frac(float(blade) * 0.618 + i.seed * 7.7);
    float exposure = clamp(dot(foot, float3(0.299, 0.587, 0.114)) / 0.34, 0.2, 1.3);
    if (!dry || fern || cover) exposure = pow(exposure, 0.75);   // dark forest soil does not make its plants black
    // Mixed blades: fresh, faded and dead ones; how many of each changes from place to place.
    float dryness = saturate(patchA * 0.55 + (1.0 - patchB) * 0.35 - 0.05), mixed = frac(hue * 7.31 + i.seed * 3.7);
    float3 fresh = lerp(float3(0.15, 0.20, 0.065), float3(0.29, 0.33, 0.13), hue), faded = lerp(float3(0.40, 0.37, 0.19), float3(0.56, 0.50, 0.30), hue);
    float3 top = (mixed < dryness * 0.75 ? faded : mixed > 0.93 ? float3(0.24, 0.17, 0.095) : lerp(fresh, faded, 0.45 * dryness)) * exposure;
    top = lerp(foot * lerp(0.95, 1.40, hue), top, lerp(0.40, 0.75, tall));   // short worn grass stays close to its ground
    if (twig) top = kind == 2u ? lerp(foot * 0.35, float3(0.16, 0.115, 0.075) * exposure, 0.8)
                               : lerp(foot * 0.8, lerp(float3(0.35, 0.28, 0.18), float3(0.58, 0.52, 0.38), hue) * exposure, 0.75);
    else if (fern) top = lerp(foot, lerp(float3(0.15, 0.19, 0.08), float3(0.33, 0.36, 0.16), brushHash(i.seed, 76u) * 0.5 + hue * 0.5) * exposure, 0.80);
    else if (cover) top = (hue > 0.93 ? float3(0.29, 0.20, 0.10) : lerp(float3(0.11, 0.15, 0.065), float3(0.27, 0.29, 0.14), frac(hue * 5.3 + i.seed * 9.1))) * exposure;
    else if (weed) top = lerp(foot * 0.7, (dead ? lerp(float3(0.52, 0.43, 0.25), float3(0.72, 0.63, 0.41), hue)
                                                : lerp(float3(0.25, 0.28, 0.12), float3(0.52, 0.49, 0.27), hue)) * exposure, 0.88);
    else if (dry) top = lerp(foot * 1.2, lerp(float3(0.52, 0.43, 0.25), float3(0.78, 0.70, 0.48), hue) * exposure, lerp(0.75, 0.38, smoothstep(350.0, 1500.0, d)));   // far off only the wide tips show: calmer, or a clump is a yellow lump
    o.footColor = weed ? foot * float3(0.42, 0.38, 0.31) : foot * (fern || cover ? 0.60 : dry ? lerp(0.45, 0.75, reach) : lerp(0.88, 0.48, tall));   // little light reaches the foot
    o.topColor = top * (1.0 - 0.35 * close);
    o.tip = twig ? saturate(p.z * 1.6) : fern ? saturate(p.z * 1.3 + 0.25) : cover ? saturate(0.45 + p.z * 2.0) : t;
    o.rootNormal = unpackRootNormal(data.w);
    o.worldPos = world;
    o.footPos = i.pos + float3(0.0, 0.0, 1.0);
#ifdef GRASS_SHADOW
    o.tip = (twig ? 0.4 : dry && !cover ? 0.9 : 0.55) * soft * (1.0 - t) * (1.0 - smoothstep(1800.0, 3400.0, d));   // strength: gone at the tip, and where a tuft is a few pixels high
    world += (D.cam.xyz - world) * 0.002;   // toward the eye along its own ray: above the drawn ground, same place on screen
#endif
    o.position = mul(transpose(U.worldToClipGL), float4(world, 1.0));
    return o;
}

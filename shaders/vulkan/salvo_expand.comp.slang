// SHADERIZE-00 (draft, not yet dispatched by the engine): GPU-procedural missile salvo smoke.
// Port of code/missile_model_core.h (hash32/hash01 bit-exact: integer ops only, and hash01 is a 24-bit integer over 2^24) and of
// the CPU mirror code/missile_salvo_gpu.h, whose per-thread decomposition tests/unit/test_missile_salvo_gpu.cpp proves bit-exact
// against salvoRockets/trailPuffs/muzzlePuffs and drawPacket's draw order. Float drift vs the CPU comes only from exp/pow/sin/
// cos/atan2/sqrt and FMA contraction: the implementing lane bounds it by readback (target <= 1e-3 world units).
// Pass 0 (rockets): one thread per (salvo, rocket slot) -> RocketSlot. Pass 1 (puffs): one thread per (salvo, rocket, puff slot) ->
// 9 RenderVertex + 24 indices in drawPacket's order (trail oldest first, then the muzzle bloom); an empty slot writes a
// degenerate disc, so one indirect draw per salvo keeps the CPU blend order exactly.
// slang-profile: spirv_1_5

static const int kMaxRockets = 24;
static const int kMaxPuffs = 189;
static const int kSlotsPerRocket = 192;   // kMaxPuffs trail + 3 muzzle
static const float kRippleSeconds = 0.030;
static const float kRippleWindow = 0.40;
static const float kMuzzleSeconds = 0.3;
static const float kPuffAlpha = 0.38;

static const float kPuffAge[kMaxPuffs + 1] = {
    0.0000, 0.0035, 0.0071, 0.0108, 0.0145, 0.0184, 0.0223, 0.0264, 0.0305, 0.0347, 0.0391, 0.0435,
    0.0480, 0.0527, 0.0574, 0.0623, 0.0672, 0.0723, 0.0774, 0.0827, 0.0881, 0.0936, 0.0992, 0.1049,
    0.1107, 0.1166, 0.1227, 0.1289, 0.1352, 0.1416, 0.1481, 0.1547, 0.1615, 0.1684, 0.1754, 0.1825,
    0.1897, 0.1971, 0.2045, 0.2121, 0.2198, 0.2277, 0.2356, 0.2437, 0.2519, 0.2602, 0.2686, 0.2771,
    0.2858, 0.2945, 0.3034, 0.3124, 0.3215, 0.3307, 0.3401, 0.3495, 0.3590, 0.3687, 0.3785, 0.3883,
    0.3983, 0.4084, 0.4186, 0.4288, 0.4392, 0.4497, 0.4603, 0.4710, 0.4817, 0.4926, 0.5035, 0.5146,
    0.5257, 0.5369, 0.5482, 0.5596, 0.5711, 0.5826, 0.5943, 0.6060, 0.6178, 0.6296, 0.6416, 0.6536,
    0.6657, 0.6778, 0.6900, 0.7023, 0.7147, 0.7271, 0.7395, 0.7521, 0.7647, 0.7773, 0.7900, 0.8028,
    0.8156, 0.8285, 0.8414, 0.8544, 0.8674, 0.8805, 0.8936, 0.9068, 0.9200, 0.9332, 0.9465, 0.9598,
    0.9732, 0.9866, 1.0001, 1.0136, 1.0271, 1.0406, 1.0542, 1.0679, 1.0815, 1.0952, 1.1089, 1.1227,
    1.1364, 1.1502, 1.1641, 1.1779, 1.1918, 1.2057, 1.2196, 1.2336, 1.2476, 1.2616, 1.2756, 1.2896,
    1.3037, 1.3178, 1.3319, 1.3460, 1.3601, 1.3743, 1.3885, 1.4027, 1.4169, 1.4311, 1.4453, 1.4596,
    1.4738, 1.4881, 1.5024, 1.5167, 1.5310, 1.5453, 1.5597, 1.5740, 1.5884, 1.6028, 1.6171, 1.6315,
    1.6459, 1.6603, 1.6748, 1.6892, 1.7036, 1.7181, 1.7325, 1.7470, 1.7615, 1.7759, 1.7904, 1.8049,
    1.8194, 1.8339, 1.8484, 1.8629, 1.8775, 1.8920, 1.9065, 1.9211, 1.9356, 1.9502, 1.9647, 1.9793,
    1.9938, 2.0084, 2.0230, 2.0375, 2.0521, 2.0667, 2.0813, 2.0959, 2.1105, 1e9
};

// 64 B: code/missile_salvo_gpu.h SalvoGpuInput.
struct SalvoInput {
    float3 launch; uint seed;
    float3 aim; uint countFirst;      // count | firstRocket << 16
    float3 target; float progress;    // salvoProgress, computed on the CPU by the core
    float flight; float fan; float apex; float boost;
};
// 32 B: SalvoGpuStyle.
struct SalvoStyle {
    float diameter; float trailD; float smoke; float growth;
    float landed; uint perRocket; uint slotBase; uint flags;
};
// 64 B: RocketSlot.
struct RocketSlot {
    float3 pos; float launched;
    float3 dir; float flight;
    float age; int index; int newest; int stride;
    int trail; int muzzle; uint valid; uint pad;
};
// 40 B: mclib/fx/fx_render.h RenderVertex (scalar-packed: positions/colours/uvs as float arrays).
struct RenderVertex {
    float px; float py; float pz;
    float cr; float cg; float cb; float ca;
    float u; float v;
    uint flags;
};
struct Params {
    float4 camKey0;     // xyz camera origin (MC2 world), w unused
    float4 key;         // xyz key light (MC2 world, normalized), w unused
    uint4 counts;       // x salvos, y vertex base, z index base, w RenderVertex.flags for the smoke (island convention)
    float4 ground;      // x: 0 = flat ground at ground.y (parity: land == nullptr -> 0), 1 = terrain height texture
    float4 heightMap;   // xy world origin, zw world units per texel (terrain height texture, R32F)
    uint4 pass;         // x: 0 = rockets pass, 1 = puffs pass. Bind Params as UNIFORM_BUFFER_DYNAMIC with one slice per dispatch (mc2vk::ComputePipeline has
                        // no push constants): one host write before submit would make both dispatches run pass 1.
};

[[vk::binding(0,0)]] StructuredBuffer<SalvoInput> salvos;
[[vk::binding(1,0)]] StructuredBuffer<SalvoStyle> styles;
[[vk::binding(2,0)]] RWStructuredBuffer<RocketSlot> rockets;
[[vk::binding(3,0)]] RWStructuredBuffer<RenderVertex> outVerts;
[[vk::binding(4,0)]] RWStructuredBuffer<uint> outIndices;
[[vk::binding(5,0)]] ConstantBuffer<Params> P;
[[vk::binding(6,0)]] Texture2D<float> terrainHeight;
[[vk::binding(7,0)]] SamplerState heightSampler;

uint hash32(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
float hash01(uint x) { return float(hash32(x) & 0xFFFFFFu) / 16777216.0; }

float puffAgeAt(int j) { return j < kMaxPuffs ? kPuffAge[j] : kPuffAge[kMaxPuffs - 1] + 0.0146 * float(j - (kMaxPuffs - 1)); }
float puffRadius(float since, float diameter, float growth) { return diameter * (1.0 + growth * (1.0 - exp(-since / 0.45))); }

int salvoCount(SalvoInput s) { return clamp(int(s.countFirst & 0xFFFFu), 1, kMaxRockets); }
int salvoFirst(SalvoInput s) { return clamp(int(s.countFirst >> 16), 0, salvoCount(s) - 1); }

float rippleStep(SalvoInput s, int n) {
    if (s.flight <= 0.0 || n < 2) return 0.0;
    return min(kRippleSeconds / s.flight, kRippleWindow / float(n - 1));
}
float boostWarp(float tau, float boost) {
    float tb = clamp(boost, 0.0, 0.5);
    if (tb <= 1e-4) return tau;
    float vc = 1.0 / (1.0 - 0.35 * tb);
    return tau < tb ? vc * (0.3 * tau + 0.35 * tau * tau / tb) : vc * (tau - 0.35 * tb);
}
float3 rocketAt(SalvoInput s, int i, float q) {
    float3 chord = s.aim - s.launch;
    float clen = max(length(chord), 1.0);
    float3 d = chord / clen;
    float3 r = cross(d, float3(0.0, 0.0, 1.0));
    r = length(r) < 1e-4 ? float3(1.0, 0.0, 0.0) : normalize(r);
    float3 u = cross(r, d);
    float tau = clamp(q, 0.0, 1.0);
    float sw = boostWarp(tau, s.boost);
    uint ui = uint(i);
    float radius = clamp(0.03 * clen, 5.0, 18.0) * (0.45 + 0.55 * hash01(s.seed * 131u + ui * 7u + 1u)) * s.fan;
    float bulge = 6.75 * sw * (1.0 - sw) * (1.0 - sw);
    float ang = 6.2831853 * (float(i) / float(max(salvoCount(s), 1)) + hash01(s.seed * 17u));
    float weave = 0.3 * sin(7.0 * tau + 6.2831853 * hash01(s.seed * 29u + ui * 13u)) * bulge * s.fan;
    float3 arc = float3(0.0, 0.0, 4.0 * s.apex * sw * (1.0 - sw));
    float3 steer = (s.target - s.aim) * (sw * sw * sw);
    return s.launch + chord * sw + arc + steer + (r * cos(ang) + u * sin(ang)) * (radius * bulge) + (u * 0.6 + r * 0.8) * weave;
}
int trailCount(float age, float flight, int newest, int stride, float smoke) {
    if (flight <= 0.0 || age < 0.0) return 0;
    int n = 0;
    for (int j = newest; j >= 0 && n < kMaxPuffs; j -= stride) {
        if (age - puffAgeAt(j) >= smoke) break;
        ++n;
    }
    return n;
}

// Pass 1: thread = salvo * kMaxRockets + k. Mirrors gpu::rocketSlot.
void rocketsPass(uint3 tid) {
    uint salvo = tid.x / uint(kMaxRockets);
    int k = int(tid.x % uint(kMaxRockets));
    if (salvo >= P.counts.x) return;
    SalvoInput s = salvos[salvo];
    SalvoStyle st = styles[salvo];
    RocketSlot o = (RocketSlot)0;
    int total = salvoCount(s), first = salvoFirst(s);
    int n = clamp(total - first, 1, kMaxRockets);
    float step = rippleStep(s, total);
    int i = first + k;
    float start = step * float(i);
    float q = (s.progress - start) / max(1.0 - start, 1e-4);
    if (k < n && q > 0.0) {
        float3 pos = rocketAt(s, i, q);
        float3 ahead = rocketAt(s, i, min(q + 0.004, 1.0)) - pos;
        float3 d = length(ahead) > 1e-3 ? ahead : (s.aim - s.launch);
        o.pos = pos;
        o.dir = length(d) > 1e-6 ? normalize(d) : float3(1.0, 0.0, 0.0);
        o.launched = q;
        o.flight = s.flight * (1.0 - start);
        o.age = q * o.flight;
        o.index = i;
        o.valid = 1u;
        o.muzzle = (st.landed != 0.0 || o.age < 0.0 || o.age >= kMuzzleSeconds) ? 0 : 3;
        float age = o.age + st.landed;
        float flown = min(age, o.flight);
        // Bounded form of the CPU's while loop (gpu::newestPuff): table part, then closed form past kPuffAge with <= 4 corrections.
        int j = 0;
        while (j < kMaxPuffs - 1 && puffAgeAt(j + 1) <= flown) ++j;
        if (j == kMaxPuffs - 1) {
            j += max(int(floor((flown - kPuffAge[kMaxPuffs - 1]) / 0.0146)) - 1, 0);
            for (int c = 0; c < 4 && puffAgeAt(j + 1) <= flown; ++c) ++j;
        }
        o.newest = j;
        int t0 = trailCount(age, o.flight, j, 1, st.smoke);
        int per = max(int(st.perRocket), 1);
        o.stride = max((t0 + per - 1) / per, 1);
        o.trail = trailCount(age, o.flight, j, o.stride, st.smoke);
    }
    rockets[tid.x] = o;   // same index pass 1 reads (rocketGlobal = salvo * kMaxRockets + k); SalvoStyle.slotBase is reserved, not an offset
}

struct Puff { float3 pos; float3 drift; float radius; float alpha; float warm; uint id; };

bool puffSlot(SalvoInput s, SalvoStyle st, RocketSlot r, int slot, out Puff p) {
    p = (Puff)0;
    if (r.valid == 0u) return false;
    if (slot < r.trail) {
        int j = r.newest - (r.trail - 1 - slot) * r.stride;
        float age = r.age + st.landed;
        float since = age - puffAgeAt(j);
        uint k = s.seed * 7919u + uint(r.index) * 613u + uint(j) * 31u;
        uint g = s.seed * 7919u + uint(r.index) * 613u + uint(j / 5) * 131u;
        float3 h = float3(hash01(k), hash01(g + 104729u), hash01(g + 1299709u));
        p.pos = rocketAt(s, r.index, puffAgeAt(j) / r.flight);
        p.radius = puffRadius(since, st.trailD, st.growth) * (0.8 + 0.4 * hash01(g)) * (0.92 + 0.16 * h.x);
        p.alpha = pow(1.0 - since / st.smoke, 1.5);
        p.warm = max(0.0, 1.0 - since / 0.03);
        p.id = k;
        p.drift = float3(1.0 - 2.0 * h.y, 1.0 - 2.0 * h.z, 0.55) * since;
        return true;
    }
    if (slot < r.trail + r.muzzle) {
        int j = slot - r.trail;
        float age = r.age;
        float diameter = st.trailD;
        uint k = s.seed * 31u + uint(r.index) * 613u + uint(j) * 7919u;
        float3 h = float3(hash01(k), hash01(k + 7u), hash01(k + 13u));
        p.pos = s.launch + float3(h.x - 0.5, h.y - 0.5, (h.z - 0.5) * 0.5) * diameter;
        p.radius = diameter * (0.9 + 4.0 * age / kMuzzleSeconds) * (0.8 + 0.4 * h.x);
        p.alpha = 1.0 - age / kMuzzleSeconds;
        p.warm = max(0.0, 1.0 - age / 0.08);
        p.id = k;
        p.drift = float3(h.y - 0.5, h.z - 0.5, 0.6) * (3.0 * age) + r.dir * (6.0 * age);
        return true;
    }
    return false;
}

float groundAt(float3 c) {
    if (P.ground.x < 0.5) return P.ground.y;
    // Terrain height texture (MC2 world x/y -> texel). The lane must prove this equals land->getTerrainElevation within the
    // puff fade band (0.55 radius), or keep the CPU path's grid triangles as a buffer.
    float2 uv = (c.xy - P.heightMap.xy) / P.heightMap.zw;
    uint w, h;
    terrainHeight.GetDimensions(w, h);
    return terrainHeight.SampleLevel(heightSampler, (uv + 0.5) / float2(w, h), 0.0);
}

// MC2 world (x, y ground, z up) -> render space, RenderCore/axis_convert.h mc2ToRender.
float3 toRender(float3 p) { return float3(-p.x, p.z, p.y); }

void putVertex(uint at, float3 world, float3 colour, float a, float u, float v) {
    RenderVertex o;
    float3 r = toRender(world);
    o.px = r.x; o.py = r.y; o.pz = r.z;
    o.cr = colour.x; o.cg = colour.y; o.cb = colour.z; o.ca = a;
    o.u = u; o.v = v;
    o.flags = P.counts.w;
    outVerts[at] = o;
}

static const float2 kXY[8] = {float2(1.0, 0.0), float2(0.70710678, 0.70710678), float2(0.0, 1.0), float2(-0.70710678, 0.70710678),
    float2(-1.0, 0.0), float2(-0.70710678, -0.70710678), float2(0.0, -1.0), float2(0.70710678, -0.70710678)};

// Pass 2: thread = (salvo * kMaxRockets + rocket) * kSlotsPerRocket + slot. Mirrors gpu::puffSlot + gpu::puffDisc.
void puffsPass(uint3 tid) {
    uint slot = tid.x % uint(kSlotsPerRocket);
    uint rocketGlobal = tid.x / uint(kSlotsPerRocket);
    uint salvo = rocketGlobal / uint(kMaxRockets);
    if (salvo >= P.counts.x) return;
    SalvoInput s = salvos[salvo];
    SalvoStyle st = styles[salvo];
    RocketSlot r = rockets[rocketGlobal];
    uint vbase = P.counts.y + tid.x * 9u;
    uint ibase = P.counts.z + tid.x * 24u;
    Puff p;
    bool live = puffSlot(s, st, r, int(slot), p);
    float widen = int(slot) < r.trail ? 1.0 + 0.5 * float(r.stride - 1) : 1.0;
    float radius = p.radius * widen;
    float3 c = p.pos + p.drift;
    float alpha = 0.0;
    float3 toCam = float3(0.0);
    float dist = 0.0;
    if (live) {
        float g = groundAt(c);
        float fade = clamp((c.z - g) / radius + 1.0, 0.0, 1.0);
        c.z = max(c.z, g + 0.55 * radius);
        alpha = kPuffAlpha * p.alpha * fade;
        toCam = P.camKey0.xyz - c;
        dist = length(toCam);
        live = !(dist < 1e-3 || alpha <= 0.004);
    }
    if (!live) {   // degenerate disc: every index on this slot's centre, which is transparent
        putVertex(vbase, float3(0.0), float3(0.0), 0.0, 0.0, 0.0);
        for (uint e = 0u; e < 24u; ++e) outIndices[ibase + e] = vbase;
        return;
    }
    float3 up = float3(0.0, 0.0, 1.0);
    float3 key = P.key.xyz;
    float3 v = toCam / dist;
    float3 right = cross(up, v);
    right = length(right) < 1e-3 ? float3(1.0, 0.0, 0.0) : normalize(right);
    float3 upv = cross(v, right);
    float age01 = 1.0 - pow(max(p.alpha, 0.0), 1.0 / 1.5);
    float2 wind = float2(dot(p.drift, right), dot(p.drift, upv));
    float theta = (length(wind) > 1e-3 ? atan2(wind.y, wind.x) : 6.2831853 * hash01(p.id * 5u + 1u)) + 0.6 * (hash01(p.id * 13u + 5u) - 0.5);
    float stretch = sqrt(1.0 + 0.45 * age01 * (0.5 + hash01(p.id * 17u + 9u)));
    float ct = cos(theta), stn = sin(theta);
    float3 major = (right * ct + upv * stn) * stretch;
    float3 minor = (right * -stn + upv * ct) / stretch;
    float2 l = float2(dot(key, right), dot(key, upv));
    float3 tint = lerp(float3(1.25, 1.25, 1.27), float3(1.3, 0.98, 0.75), p.warm * 0.8) * (0.9 + 0.2 * hash01(p.id * 7u + 3u));
    float seedU = 4.0 * float(p.id & 63u), seedV = 4.0 * float((p.id >> 6) & 63u);
    putVertex(vbase, c, tint * (0.60 + 0.32 * max(0.0, dot(key, v))), alpha, seedU, seedV);
    for (int sgm = 0; sgm < 8; ++sgm) {
        float X = kXY[sgm].x, Y = kXY[sgm].y;
        float lump = 1.0 + 0.3 * (2.0 * hash01(p.id * 31u + uint(sgm)) - 1.0);
        float nl = (X * ct - Y * stn) * l.x + (X * stn + Y * ct) * l.y;
        putVertex(vbase + 1u + uint(sgm), c + (major * X + minor * Y) * (radius * lump), tint * (0.60 + 0.32 * max(0.0, nl)), 0.0,
                  seedU + X * lump, seedV + Y * lump);
        outIndices[ibase + uint(sgm) * 3u] = vbase;
        outIndices[ibase + uint(sgm) * 3u + 1u] = vbase + 1u + uint(sgm);
        outIndices[ibase + uint(sgm) * 3u + 2u] = vbase + 1u + uint((sgm + 1) % 8);
    }
}

// The build bakes one entry, main, per stage file (tools/shader_offline_build/slang_compile.py): the pass is a uniform switch.
[numthreads(64,1,1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (P.pass.x == 0u) rocketsPass(tid);
    else puffsPass(tid);
}

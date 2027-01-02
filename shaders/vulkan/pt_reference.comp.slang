// pt_reference.comp.slang -- the path-tracer reference picture (GameOS/gameos/vulkan_pt_reference.cpp): one invocation per pixel, inline ray queries against
// the whole ray scene (docs/rt-scene-contract.md), the cut-out test of rt_scene_probe.comp.slang at every candidate. Host-side bindings: kPtBindings.
// mode 0 gathers one sample of the tile's pixels into `sum`; mode 1 divides the sum by `count` and packs the result as RGBA16F for the scene colour image.
// The formulas of the sampling (hash, cosine and sun-disc draws, constants) are RenderCore/pt_sampling.h, which the unit test pins.
// params (float4 each): 0 eye.xyz; 1 sun direction (towards the sun).xyz, w = 1 when the sun is above the horizon; 2 (width, height, 1 when the movers TLAS holds movers, 0); 3..6 the columns of
// the inverse view-projection (clip -> world).

struct MaterialRow {         // vk_rt_scene.h MaterialRow, 48 bytes
    int albedoLayer;
    uint flags;
    float alphaCut;
    int materialId;
    float uvScaleX;
    float uvScaleY;
    uint firstIndex;         // into uvIndex: this geometry's triangles, 3 rebased VBO vertex indices each
    uint packet;
    float4 canopy;
};
static const uint kMatAlphaOn = 1u;
static const uint kMatCutout = 2u;
static const uint kMatProp = 16u;

[[vk::binding(0, 0)]] RaytracingAccelerationStructure uTlas;
[[vk::binding(1, 0)]] StructuredBuffer<MaterialRow> rows;
[[vk::binding(2, 0)]] StructuredBuffer<uint> uvIndex;
[[vk::binding(3, 0)]] Sampler2DArray uOff0;
[[vk::binding(4, 0)]] Sampler2DArray uOff1;
[[vk::binding(5, 0)]] Sampler2DArray uOff2;
[[vk::binding(6, 0)]] Sampler2DArray uOff3;
[[vk::binding(7, 0)]] Sampler2DArray uOn0;
[[vk::binding(8, 0)]] Sampler2DArray uOn1;
[[vk::binding(9, 0)]] Sampler2DArray uOn2;
[[vk::binding(10, 0)]] Sampler2DArray uOn3;
[[vk::binding(11, 0)]] StructuredBuffer<float4> params;
[[vk::binding(12, 0)]] RWStructuredBuffer<float4> sum;
[[vk::binding(13, 0)]] RWStructuredBuffer<uint2> display;
[[vk::binding(14, 0)]] RWStructuredBuffer<uint> counters;   // camera, bounce, sun, normal rays
[[vk::binding(15, 0)]] RaytracingAccelerationStructure uMovers;

struct Push {
    uint2 vbo;               // the static-prop VBO device address (40-byte vertices: position at +0, uv at +24)
    uint stride;
    uint mode;
    uint2 tile;              // the tile's first pixel
    uint sampleIndex;
    uint count;              // samples in `sum` (mode 1)
};
[[vk::push_constant]] Push pc;

static const float kPi = 3.14159265358979;
static const float kSunHalfAngle = 0.53 * 0.5 * kPi / 180.0;
static const float kGroundAndMoverAlbedo = 0.5;
static const float kSunIrradiance = kPi;
static const float3 kSky = float3(0.25, 0.33, 0.50);
static const uint kBounces = 3u;
static const float kRayBias = 0.05;      // world units; the bounce origin leaves the surface along its normal

// RenderCore/pt_sampling.h
uint hash32(uint v)
{
    v = v * 747796405u + 2891336453u;
    uint w = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u;
    return (w >> 22u) ^ w;
}
uint hashCounter(uint px, uint py, uint s, uint bounce, uint dim)
{
    uint h = hash32(px ^ hash32(py ^ 0x9e3779b9u));
    h = hash32(h ^ hash32(s + 0x85ebca6bu));
    return hash32(h ^ (bounce * 0x27d4eb2fu + dim * 0x165667b1u));
}
float toUnit(uint h) { return float(h >> 8u) * (1.0 / 16777216.0); }
float3 cosineHemisphere(float u1, float u2)
{
    float r = sqrt(u1), phi = 2.0 * kPi * u2;
    return float3(r * cos(phi), r * sin(phi), sqrt(max(0.0, 1.0 - u1)));
}
float3 sunDisc(float u1, float u2)
{
    float z = 1.0 - u1 * (1.0 - cos(kSunHalfAngle));
    float r = sqrt(max(0.0, 1.0 - z * z)), phi = 2.0 * kPi * u2;
    return float3(r * cos(phi), r * sin(phi), z);
}
void basis(float3 n, out float3 t1, out float3 t2)
{
    t1 = normalize(cross(abs(n.z) < 0.99 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0), n));
    t2 = cross(n, t1);
}

// PROP-ARRAY-BUCKETS (GameOS/gameos/prop_array_buckets.h): a packet's layer is (bucket << 16) | layer-in-bucket.
int bucketOf(int layer) { return layer >> 16; }
float3 layerCoord(int layer, float2 uv) { return float3(uv, float(layer & 0xFFFF)); }
float4 texOn(int layer, float2 uv)
{
    float3 tc = layerCoord(layer, uv);
    switch (bucketOf(layer)) {
        case 1: return uOn1.SampleLevel(tc, 0.0);
        case 2: return uOn2.SampleLevel(tc, 0.0);
        case 3: return uOn3.SampleLevel(tc, 0.0);
        default: return uOn0.SampleLevel(tc, 0.0);
    }
}
float4 texOff(int layer, float2 uv)
{
    float3 tc = layerCoord(layer, uv);
    switch (bucketOf(layer)) {
        case 1: return uOff1.SampleLevel(tc, 0.0);
        case 2: return uOff2.SampleLevel(tc, 0.0);
        case 3: return uOff3.SampleLevel(tc, 0.0);
        default: return uOff0.SampleLevel(tc, 0.0);
    }
}

float3 vertexPos(uint v)
{
    uint2 addr = pc.vbo;
    float* f = spirv_asm { result : $$float* = OpBitcast $addr };   // see rt_scene_probe.comp.slang: no shaderInt64
    uint base = (v * pc.stride) / 4u;
    return float3(f[base], f[base + 1u], f[base + 2u]);
}
float2 vertexUv(uint v)
{
    uint2 addr = pc.vbo;
    float* f = spirv_asm { result : $$float* = OpBitcast $addr };
    uint base = (v * pc.stride + 24u) / 4u;
    return float2(f[base], f[base + 1u]);
}
float2 propUv(MaterialRow m, uint prim, float2 bary)
{
    uint i = m.firstIndex + 3u * prim;
    float2 uv = vertexUv(uvIndex[i]) * (1.0 - bary.x - bary.y) + vertexUv(uvIndex[i + 1u]) * bary.x + vertexUv(uvIndex[i + 2u]) * bary.y;
    return frac(uv) * float2(m.uvScaleX, m.uvScaleY);
}
// The raster's cut: kept when alpha >= the threshold at mip 0.
bool alphaKeeps(MaterialRow m, uint prim, float2 bary)
{
    if (m.albedoLayer < 0) return true;
    float2 st = propUv(m, prim, bary);
    float a = (m.flags & kMatAlphaOn) != 0u ? texOn(m.albedoLayer, st).a : texOff(m.albedoLayer, st).a;
    return a >= m.alphaCut;
}

struct Hit {
    bool hit;
    float t;
    uint row;
    uint prim;
    float2 bary;
    float3x4 o2w;
};

// A mech's BLAS has one geometry per draw run and no material rows: its instance must not index the rows (vk_rt_scene.h kMechIdFirst..kMechIdLast).
static const uint kNoRow = 0xFFFFFFFFu;
uint hitRow(uint customIndex, uint contribution, uint geometry)
{
    uint id = customIndex & 0xFFFFFFu;
    return (id >= 0x10000u && id <= 0x3FFFFu) ? kNoRow : contribution + geometry;
}

// The static snapshot (binding 0) and the movers' frame TLAS (binding 15, params[2].z = 1 when it holds movers) are two ray queries: the nearer hit wins.
Hit traceIn(RaytracingAccelerationStructure as, float3 o, float3 d, float tMin, float tMax)
{
    uint nRows, rowStride;
    rows.GetDimensions(nRows, rowStride);
    RayDesc ray;
    ray.Origin = o;
    ray.TMin = tMin;
    ray.Direction = d;
    ray.TMax = tMax;
    RayQuery<RAY_FLAG_NONE> rq;
    rq.TraceRayInline(as, RAY_FLAG_NONE, 0xFF, ray);
    while (rq.Proceed()) {
        if (rq.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        uint row = hitRow(rq.CandidateInstanceID(), rq.CandidateInstanceContributionToHitGroupIndex(), rq.CandidateGeometryIndex());
        bool keep = row >= nRows || (rows[row].flags & kMatCutout) == 0u ||
                    alphaKeeps(rows[row], rq.CandidatePrimitiveIndex(), rq.CandidateTriangleBarycentrics());
        if (keep) rq.CommitNonOpaqueTriangleHit();
    }
    Hit h = {};
    if (rq.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        h.hit = true;
        h.t = rq.CommittedRayT();
        h.row = hitRow(rq.CommittedInstanceID(), rq.CommittedInstanceContributionToHitGroupIndex(), rq.CommittedGeometryIndex());
        h.prim = rq.CommittedPrimitiveIndex();
        h.bary = rq.CommittedTriangleBarycentrics();
        h.o2w = rq.CommittedObjectToWorld3x4();
    }
    return h;
}

Hit traceScene(float3 o, float3 d, float tMin)
{
    Hit h = traceIn(uTlas, o, d, tMin, 1e30);
    if (params[2].z > 0.5) {
        Hit m = traceIn(uMovers, o, d, tMin, h.hit ? h.t : 1e30);
        if (m.hit) h = m;
    }
    return h;
}

bool occludedIn(RaytracingAccelerationStructure as, float3 o, float3 d)
{
    uint nRows, rowStride;
    rows.GetDimensions(nRows, rowStride);
    RayDesc ray;
    ray.Origin = o;
    ray.TMin = 0.0;
    ray.Direction = d;
    ray.TMax = 1e30;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> rq;
    rq.TraceRayInline(as, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF, ray);
    while (rq.Proceed()) {
        if (rq.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        uint row = hitRow(rq.CandidateInstanceID(), rq.CandidateInstanceContributionToHitGroupIndex(), rq.CandidateGeometryIndex());
        bool keep = row >= nRows || (rows[row].flags & kMatCutout) == 0u ||
                    alphaKeeps(rows[row], rq.CandidatePrimitiveIndex(), rq.CandidateTriangleBarycentrics());
        if (keep) rq.CommitNonOpaqueTriangleHit();
    }
    return rq.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

bool occluded(float3 o, float3 d)
{
    return occludedIn(uTlas, o, d) || (params[2].z > 0.5 && occludedIn(uMovers, o, d));
}

// Terrain and movers carry no vertex data in the shader: the plane of three parallel rays through the same triangle gives its geometric normal.
float opaqueIn(RaytracingAccelerationStructure as, float3 o, float3 d, float tMax)
{
    RayDesc ray;
    ray.Origin = o;
    ray.TMin = 0.0;
    ray.Direction = d;
    ray.TMax = tMax;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> rq;
    rq.TraceRayInline(as, RAY_FLAG_FORCE_OPAQUE, 0xFF, ray);
    while (rq.Proceed()) {}
    return rq.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? rq.CommittedRayT() : -1.0;
}
float opaqueT(float3 o, float3 d)
{
    float t = opaqueIn(uTlas, o, d, 1e30);
    if (params[2].z > 0.5) {
        float tm = opaqueIn(uMovers, o, d, t >= 0.0 ? t : 1e30);
        if (tm >= 0.0) t = tm;
    }
    return t;
}
float3 planeNormal(float3 o, float3 d, float t, float3 fallback)
{
    float3 r, u;
    basis(d, r, u);
    float e = 0.002 * t + 0.02;
    float tb = opaqueT(o + r * e, d), tc = opaqueT(o + u * e, d);
    if (tb < 0.0 || tc < 0.0 || abs(tb - t) > 20.0 * e || abs(tc - t) > 20.0 * e) return fallback;
    float3 a = o + d * t, b = o + r * e + d * tb, c = o + u * e + d * tc;
    float3 n = cross(b - a, c - a);
    float l = length(n);
    return l > 1e-12 ? n / l : fallback;
}

float3 albedoOf(MaterialRow m, float2 uv)
{
    if (m.albedoLayer < 0) return float3(kGroundAndMoverAlbedo);
    return (m.flags & kMatAlphaOn) != 0u ? texOn(m.albedoLayer, uv).rgb : texOff(m.albedoLayer, uv).rgb;
}

uint packHalf2(float a, float b) { return f32tof16(a) | (f32tof16(b) << 16); }

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    uint2 px = pc.tile + tid.xy;
    uint W = uint(params[2].x), H = uint(params[2].y);
    if (px.x >= W || px.y >= H) return;
    uint idx = px.y * W + px.x;

    if (pc.mode == 1u) {
        float3 c = sum[idx].rgb / float(max(pc.count, 1u));
        display[idx] = uint2(packHalf2(c.r, c.g), packHalf2(c.b, 1.0));
        return;
    }

    uint s = pc.sampleIndex;
    float3 eye = params[0].xyz;
    float3 sunDir = params[1].xyz;
    bool sunUp = params[1].w > 0.5;
    float2 jit = float2(toUnit(hashCounter(px.x, px.y, s, 0u, 4u)), toUnit(hashCounter(px.x, px.y, s, 0u, 5u)));
    float2 ndc = (float2(px) + jit) / float2(W, H) * 2.0 - 1.0;
    float4 pw = params[3] * ndc.x + params[4] * ndc.y + params[5] * 0.0 + params[6];
    float3 target = pw.xyz / pw.w;
    // The point lies in front of the camera exactly when its homogeneous w is positive (its clip w is 1 / w); otherwise the ray runs the other way.
    float3 o = eye, d = normalize(target - eye) * (pw.w < 0.0 ? -1.0 : 1.0);

    float3 sunT1, sunT2;
    basis(sunDir, sunT1, sunT2);

    uint nCam = 1u, nBounce = 0u, nSun = 0u, nNormal = 0u;
    float3 L = 0.0, thr = 1.0;
    float tMin = 0.0;
    // Vertex 0 is the camera hit; the ray leaving vertex kBounces only collects sky (finite-depth truncation, no roulette).
    for (uint b = 0u; b <= kBounces + 1u; ++b) {
        Hit h = traceScene(o, d, tMin);
        if (!h.hit) {
            L += thr * kSky;
            break;
        }
        if (b == kBounces + 1u) break;

        uint nRows, rowStride;
        rows.GetDimensions(nRows, rowStride);
        MaterialRow m = rows[min(h.row, nRows - 1u)];
        bool isProp = h.row < nRows && (m.flags & kMatProp) != 0u;
        float3 P = o + d * h.t;
        float3 N;
        float3 albedo = float3(kGroundAndMoverAlbedo);
        if (isProp) {
            uint i = m.firstIndex + 3u * h.prim;
            float3 a = mul(h.o2w, float4(vertexPos(uvIndex[i]), 1.0));
            float3 bb = mul(h.o2w, float4(vertexPos(uvIndex[i + 1u]), 1.0));
            float3 c = mul(h.o2w, float4(vertexPos(uvIndex[i + 2u]), 1.0));
            float3 n = cross(bb - a, c - a);
            N = length(n) > 1e-12 ? normalize(n) : -d;
            albedo = albedoOf(m, propUv(m, h.prim, h.bary));
        } else {
            N = planeNormal(o, d, h.t, -d);
            nNormal += 2u;
        }
        if (dot(N, d) > 0.0) N = -N;
        float3 origin = P + N * kRayBias;

        if (sunUp) {   // the sun is counted here and only here: the sky constant has no disc
            float3 sl = sunDisc(toUnit(hashCounter(px.x, px.y, s, b, 2u)), toUnit(hashCounter(px.x, px.y, s, b, 3u)));
            float3 sd = sunT1 * sl.x + sunT2 * sl.y + sunDir * sl.z;
            float cosS = dot(N, sd);
            ++nSun;
            if (cosS > 0.0 && !occluded(origin, sd)) L += thr * albedo * (kSunIrradiance / kPi) * cosS;
        }

        float3 bl = cosineHemisphere(toUnit(hashCounter(px.x, px.y, s, b, 0u)), toUnit(hashCounter(px.x, px.y, s, b, 1u)));
        float3 t1, t2;
        basis(N, t1, t2);
        d = normalize(t1 * bl.x + t2 * bl.y + N * bl.z);
        o = origin;
        tMin = 0.0;
        thr *= albedo;   // cosine-weighted draw: cos / pdf * albedo / pi = albedo
        ++nBounce;
    }
    // Sample 0 writes, so a reset needs no clear of the sum.
    float3 prev = s == 0u ? float3(0.0) : sum[idx].rgb;
    sum[idx] = float4(prev + L, 1.0);

    InterlockedAdd(counters[0], nCam);
    InterlockedAdd(counters[1], nBounce);
    InterlockedAdd(counters[2], nSun);
    InterlockedAdd(counters[3], nNormal);
}

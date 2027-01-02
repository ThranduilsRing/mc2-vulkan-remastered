// rt_hit_surface.slang -- what a ray finds where it hits: one surface record for props and ground (docs/rt-scene-contract.md "Material lookup").
// A consumer declares its ray query and push constants, fills SurfaceParams and calls surfaceAt() on a committed triangle hit.
// Bindings (set 0) follow vk_rt_descriptors.h kSceneProbeBindings from 3 up; 0..2 stay the consumer's (TLAS, rays, results).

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
static const uint kMatTerrain = 4u;
static const uint kMatMover = 8u;
static const uint kMatProp = 16u;

static const uint kSurfNone = 0u;
static const uint kSurfGround = 1u;
static const uint kSurfProp = 2u;
static const uint kSurfCutout = 3u;
static const uint kSurfMover = 4u;

struct PropMaterial {        // RenderCore/PropMaterialGpu.h: MaterialGpu (32 bytes) + uvScale, normalStrength, aoStrength, class, 3 reserved
    uint albedoTex, normalTex, metallicRoughnessTex, emissiveTex, flags;
    float baseColorFactor, metallicFactor, roughnessFactor;
    float uvScaleX, uvScaleY, normalStrength, aoStrength;
    uint materialClass, r0, r1, r2;
};

[[vk::binding(3, 0)]] StructuredBuffer<MaterialRow> rows;
[[vk::binding(4, 0)]] StructuredBuffer<uint> uvIndex;
[[vk::binding(5, 0)]] Sampler2DArray uAlphaOff;
// PROP-ARRAY-BUCKETS: the alpha-ON size buckets on bindings 6..9 (MaterialRow.albedoLayer carries the bucket).
[[vk::binding(6, 0)]] Sampler2DArray uAlphaOn;
[[vk::binding(7, 0)]] Sampler2DArray uAlphaOn1;
[[vk::binding(8, 0)]] Sampler2DArray uAlphaOn2;
[[vk::binding(9, 0)]] Sampler2DArray uAlphaOn3;
// The alpha-OFF size buckets: bucket 0 on binding 5, buckets 1..3 on bindings 10..12.
[[vk::binding(10, 0)]] Sampler2DArray uAlphaOff1;
[[vk::binding(11, 0)]] Sampler2DArray uAlphaOff2;
[[vk::binding(12, 0)]] Sampler2DArray uAlphaOff3;
[[vk::binding(13, 0)]] StructuredBuffer<PropMaterial> uPropMaterials;   // the colour-prop island's table, indexed by MaterialRow.materialId
[[vk::binding(14, 0)]] Sampler2D uGroundColor;                           // the terrain island's colour map (world-aligned)

struct SurfaceParams {
    uint2 vbo;               // the static-prop VBO device address (40-byte vertices: position +0, normal +12, uv +24)
    uint stride;
    uint hasGround;          // 0: no colour map is resident, ground returns grey
    float3 groundMap;        // colour map: top-left x, top-left y, one over the world span (the terrain atlas parameters)
};

struct HitSurface {
    float3 position;
    float3 faceNormal;       // ground: up (no per-triangle data reaches the shader); movers: the reversed ray
    float3 shadingNormal;    // props: the vertex normals interpolated; else the face normal
    float3 color;            // as the raster samples it (mip 0, its crop), without the vertex multiplier
    float alpha;
    float roughness;
    float metallic;
    uint kind;
    uint row;
};

// PROP-ARRAY-BUCKETS (GameOS/gameos/prop_array_buckets.h): a packet's alpha-ON layer is (bucket << 16) | layer-in-bucket.
static const int kPropBucketLayerBits = 16;
int propBucketOf(int layer) { return layer >> kPropBucketLayerBits; }
int propBucketLayer(int layer) { return layer & ((1 << kPropBucketLayerBits) - 1); }

float4 albedoOnAt(int layer, float2 uv)
{
    float3 tc = float3(uv, float(propBucketLayer(layer)));
    switch (propBucketOf(layer)) {
        case 1: return uAlphaOn1.SampleLevel(tc, 0.0);
        case 2: return uAlphaOn2.SampleLevel(tc, 0.0);
        case 3: return uAlphaOn3.SampleLevel(tc, 0.0);
        default: return uAlphaOn.SampleLevel(tc, 0.0);
    }
}

float4 albedoOffAt(int layer, float2 uv)
{
    float3 tc = float3(uv, float(propBucketLayer(layer)));
    switch (propBucketOf(layer)) {
        case 1: return uAlphaOff1.SampleLevel(tc, 0.0);
        case 2: return uAlphaOff2.SampleLevel(tc, 0.0);
        case 3: return uAlphaOff3.SampleLevel(tc, 0.0);
        default: return uAlphaOff.SampleLevel(tc, 0.0);
    }
}

float vboFloat(SurfaceParams sp, uint v, uint byteOffset, uint k)
{
    uint2 addr = sp.vbo;
    // uint2 -> device address by OpBitcast (SPV_KHR_physical_storage_buffer); a uint64_t cast would need the shaderInt64 feature, which the device does not enable.
    float* f = spirv_asm { result : $$float* = OpBitcast $addr };
    return f[(v * sp.stride + byteOffset) / 4u + k];
}
float2 vertexUv(SurfaceParams sp, uint v) { return float2(vboFloat(sp, v, 24u, 0u), vboFloat(sp, v, 24u, 1u)); }
float3 vertexPos(SurfaceParams sp, uint v) { return float3(vboFloat(sp, v, 0u, 0u), vboFloat(sp, v, 0u, 1u), vboFloat(sp, v, 0u, 2u)); }
float3 vertexNormal(SurfaceParams sp, uint v) { return float3(vboFloat(sp, v, 12u, 0u), vboFloat(sp, v, 12u, 1u), vboFloat(sp, v, 12u, 2u)); }

float4 propAlbedoAt(MaterialRow m, float2 uv)
{
    float2 st = frac(uv) * float2(m.uvScaleX, m.uvScaleY);
    return (m.flags & kMatAlphaOn) != 0u ? albedoOnAt(m.albedoLayer, st) : albedoOffAt(m.albedoLayer, st);
}

// The raster's cut (color_prop_tier1.frag): fract(uv) * uvScale on the packet's layer at mip 0, kept when alpha >= the threshold.
bool alphaKeeps(MaterialRow m, SurfaceParams sp, uint prim, float2 bary)
{
    if (m.albedoLayer < 0) return true;
    uint i = m.firstIndex + 3u * prim;
    float2 uv = vertexUv(sp, uvIndex[i]) * (1.0 - bary.x - bary.y) + vertexUv(sp, uvIndex[i + 1u]) * bary.x + vertexUv(sp, uvIndex[i + 2u]) * bary.y;
    return propAlbedoAt(m, uv).a >= m.alphaCut;
}

// The ground colour at a world position: the terrain shader's own mapping of the colour map (uv = (x - left, top - y) * oneOverWorldUnits), mip 0.
float4 groundColorAt(SurfaceParams sp, float2 xy)
{
    return uGroundColor.SampleLevel(float2(xy.x - sp.groundMap.x, sp.groundMap.y - xy.y) * sp.groundMap.z, 0.0);
}

HitSurface surfaceAt(inout RayQuery<RAY_FLAG_NONE> rq, SurfaceParams sp, uint nRows)
{
    HitSurface h;
    h.position = rq.WorldRayOrigin() + rq.WorldRayDirection() * rq.CommittedRayT();
    h.faceNormal = -rq.WorldRayDirection();
    h.shadingNormal = h.faceNormal;
    h.color = float3(0.5);
    h.alpha = 1.0;
    h.roughness = 1.0;
    h.metallic = 0.0;
    h.kind = kSurfNone;
    h.row = rq.CommittedInstanceContributionToHitGroupIndex() + rq.CommittedGeometryIndex();
    if (h.row >= nRows) return h;
    MaterialRow m = rows[h.row];
    if ((m.flags & kMatTerrain) != 0u) {
        h.kind = kSurfGround;
        h.faceNormal = float3(0.0, 0.0, 1.0);
        h.shadingNormal = h.faceNormal;
        if (sp.hasGround != 0u) {
            float4 c = groundColorAt(sp, h.position.xy);
            h.color = c.rgb;
            h.alpha = c.a;
        }
        return h;
    }
    if ((m.flags & kMatProp) == 0u) {
        h.kind = kSurfMover;
        return h;
    }
    h.kind = (m.flags & kMatCutout) != 0u ? kSurfCutout : kSurfProp;
    uint i = m.firstIndex + 3u * rq.CommittedPrimitiveIndex();
    uint v0 = uvIndex[i], v1 = uvIndex[i + 1u], v2 = uvIndex[i + 2u];
    float2 b = rq.CommittedTriangleBarycentrics();
    float3 w = float3(1.0 - b.x - b.y, b.x, b.y);
    float3x4 o2w = rq.CommittedObjectToWorld3x4();
    float3x3 lin = float3x3(o2w[0].xyz, o2w[1].xyz, o2w[2].xyz);
    float3 p0 = mul(lin, vertexPos(sp, v0)), p1 = mul(lin, vertexPos(sp, v1)), p2 = mul(lin, vertexPos(sp, v2));
    float3 ng = normalize(cross(p1 - p0, p2 - p0));
    // The cofactor matrix (signed by the determinant) is the inverse transpose: normals stay right under non-uniform scale and mirroring.
    float3x3 cof = float3x3(cross(lin[1], lin[2]), cross(lin[2], lin[0]), cross(lin[0], lin[1]));
    float3 nobj = vertexNormal(sp, v0) * w.x + vertexNormal(sp, v1) * w.y + vertexNormal(sp, v2) * w.z;
    float3 ns = mul(cof, nobj) * (determinant(lin) < 0.0 ? -1.0 : 1.0);
    ns = dot(ns, ns) > 1e-12 ? normalize(ns) : ng;
    // Both flip with the ray side, so a wrong vertex normal still shows as a disagreement with the face.
    if (dot(ng, rq.WorldRayDirection()) > 0.0) { ng = -ng; ns = -ns; }
    h.faceNormal = ng;
    h.shadingNormal = ns;
    if (m.albedoLayer >= 0) {
        float4 c = propAlbedoAt(m, vertexUv(sp, v0) * w.x + vertexUv(sp, v1) * w.y + vertexUv(sp, v2) * w.z);
        h.color = c.rgb;
        h.alpha = c.a;
    } else {
        h.color = float3(1.0);
    }
    uint nMat, matStride;
    uPropMaterials.GetDimensions(nMat, matStride);
    if (m.materialId >= 0 && uint(m.materialId) < nMat) {
        h.roughness = uPropMaterials[m.materialId].roughnessFactor;
        h.metallic = uPropMaterials[m.materialId].metallicFactor;
    }
    return h;
}

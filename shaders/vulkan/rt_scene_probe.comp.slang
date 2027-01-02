// rt_scene_probe.comp.slang -- RT scene material probe (MC2_VK_RT_SELFTEST, vk_rt_scene.cpp probeMaterials): one invocation per ray, an inline
// ray query against the scene TLAS with the alpha-cutout test every ray-visible consumer must run (docs/rt-scene-contract.md). No SBT, no RT
// pipeline. Host-side bindings: vk_rt_descriptors.h kSceneProbeBindings; the surface record comes from include/rt_hit_surface.slang.
// rays[2*i] = (origin.xyz, tMin), rays[2*i+1] = (direction.xyz, tMax).
// results[6*i] = (hit, t, primitiveId, instanceCustomIndex); [6*i+1] = (material row, albedo layer, packet / tile, flags), all -1 on a miss;
// [6*i+2] = (position, kind); [6*i+3] = (shading normal, alpha); [6*i+4] = (colour, roughness); [6*i+5] = (face normal, metallic).
// Material row of a hit = instance SBT record offset + geometry index (one geometry per prop packet, one per terrain tile).
#include "include/rt_hit_surface.slang"

[[vk::binding(0, 0)]] RaytracingAccelerationStructure uTlas;
[[vk::binding(1, 0)]] StructuredBuffer<float4> rays;
[[vk::binding(2, 0)]] RWStructuredBuffer<float4> results;

struct Push {
    uint2 vbo;               // the static-prop VBO device address (40-byte vertices, uv at +24)
    uint stride;
    uint mode;               // 0: alpha-tested cutouts; 1: every candidate committed (the opaque reference)
    float3 groundMap;        // SurfaceParams.groundMap
    uint hasGround;
};
[[vk::push_constant]] Push pc;

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    uint i = tid.x;
    uint nRes, resStride, nRows, rowStride;
    results.GetDimensions(nRes, resStride);
    rows.GetDimensions(nRows, rowStride);
    if (6u * i + 5u >= nRes) return;

    SurfaceParams sp;
    sp.vbo = pc.vbo;
    sp.stride = pc.stride;
    sp.hasGround = pc.hasGround;
    sp.groundMap = pc.groundMap;

    float4 o = rays[2u * i];
    float4 d = rays[2u * i + 1u];

    RayDesc ray;
    ray.Origin = o.xyz;
    ray.TMin = o.w;
    ray.Direction = d.xyz;
    ray.TMax = d.w;

    RayQuery<RAY_FLAG_NONE> rq;
    rq.TraceRayInline(uTlas, RAY_FLAG_NONE, 0xFF, ray);
    while (rq.Proceed()) {
        if (rq.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        uint row = rq.CandidateInstanceContributionToHitGroupIndex() + rq.CandidateGeometryIndex();
        bool keep = pc.mode == 1u || row >= nRows;
        if (!keep) keep = (rows[row].flags & kMatCutout) == 0u ||
                          alphaKeeps(rows[row], sp, rq.CandidatePrimitiveIndex(), rq.CandidateTriangleBarycentrics());
        if (keep) rq.CommitNonOpaqueTriangleHit();
    }

    if (rq.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        uint row = rq.CommittedInstanceContributionToHitGroupIndex() + rq.CommittedGeometryIndex();
        results[6u * i] = float4(1.0, rq.CommittedRayT(), float(rq.CommittedPrimitiveIndex()), float(rq.CommittedInstanceID()));
        if (row < nRows)
            results[6u * i + 1u] = float4(float(row), float(rows[row].albedoLayer), float(rows[row].packet), float(rows[row].flags));
        else
            results[6u * i + 1u] = float4(float(row), -1.0, -1.0, -1.0);
        HitSurface h = surfaceAt(rq, sp, nRows);
        results[6u * i + 2u] = float4(h.position, float(h.kind));
        results[6u * i + 3u] = float4(h.shadingNormal, h.alpha);
        results[6u * i + 4u] = float4(h.color, h.roughness);
        results[6u * i + 5u] = float4(h.faceNormal, h.metallic);
    } else {
        results[6u * i] = float4(0.0, 0.0, -1.0, -1.0);
        for (uint k = 1u; k < 6u; ++k) results[6u * i + k] = float4(-1.0);
    }
}

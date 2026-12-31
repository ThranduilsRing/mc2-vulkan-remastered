#include "include/terrain_patch.slang"
#include "terrain/headland_vertex.slang"

struct ScanVertex {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 v_worldPos;
    [[vk::location(1)]] float v_cliffShare;
    [[vk::location(2)]] float3 scanNormal;
    [[vk::location(3)]] float4 scanMaterial;
};

[shader("vertex")]
ScanVertex main(uint vertex : SV_VertexID, uint instance : SV_InstanceID) {
    ScanVertex result;
    TerrainPatchRec uP = currentPatch();
    float4* stream = (float4*)((uint64_t)(uPatchBase.recs));   // through the address: a buffer pointer cast crashes Mesa (1799)
    float4* v = stream + uP.blockOriginX + 2 * vertex;
    float4* pose = stream + uP.blockOriginY + 3 * instance;
    float4 p = float4(v[0].xyz, 1.0);
    float4 a = pose[0], b = pose[1], c = pose[2];
    float3 wp = float3(dot(a,p), dot(b,p), dot(c,p));
    float3 n = v[1].xyz;
    // Cofactors give inverse transpose up to a positive scale. The
    // linked ledges carry nonuniform scale, unlike the wall itself.
    result.scanNormal = normalize(float3(dot(cross(b.xyz,c.xyz),n),
        dot(cross(c.xyz,a.xyz),n), dot(cross(a.xyz,b.xyz),n)));
    uint uv = asuint(v[0].w), rgb = asuint(v[1].w);
    float3 pigment = float3(rgb & 255, (rgb >> 8) & 255, (rgb >> 16) & 255) / 255.0;
    result.scanMaterial = uv != 0 ? headlandVertexMaterial(uv, rgb, wp) : float4(pigment*pigment, 0);
    // Further assets (record word 2): chart UV and, in the pigment word, the turf weight; no photo code.
    // Turf weight: 14 bits, 0..4096 = 0..1 (the export packs it like a photo u).
    if (uv != 0 && uP.quadCountX != 0) result.scanMaterial = float4(float2(uv & 65535, uv >> 16) / 65535.0, saturate(float(rgb & 16383) * (4.0 / 16383.0)), 0);
    result.v_cliffShare = uv != 0 ? -1.0 : -2.0;
    result.v_worldPos = wp;
    result.position = mul(transpose(uT.worldToClipGL), float4(wp,1.0));
    return result;
}

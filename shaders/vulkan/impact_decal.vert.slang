// Impact box decal: one instance per decal (RenderCore/ImpactDecals.h GpuDecal), 36 vertices of the decal's box.
// Only the faces turned away from the camera are kept, so every covered pixel shades exactly once, including when the
// camera is inside the box. The box lives in MC2 world space, the space the terrain world-to-clip matrix takes.
// Slang port of impact_decal.vert -- interface preserved exactly (location 0
// flat uint out, set 0 bindings 4/5) -- see SLANG-CONVERT batch 04.
#include "include/impact_decal_common.slang"

struct VSOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] nointerpolation uint vInstance;
};

// Faces as corner loops; corner i = (bit0 ? +x : -x, bit1 ? +y : -y, bit2 ? +z : -z). Face order +X -X +Y -Y +Z -Z.
static const int kFace[24] = { 1, 3, 7, 5,   0, 4, 6, 2,   2, 6, 7, 3,   0, 1, 5, 4,   4, 5, 7, 6,   0, 2, 3, 1 };
static const int kTri[6] = { 0, 1, 2, 0, 2, 3 };

[shader("vertex")]
VSOut main(uint vertexID : SV_VulkanVertexID, uint instanceID : SV_VulkanInstanceID)
{
    VSOut output;
    ImpactDecal D = decals[instanceID];
    output.vInstance = instanceID;
    int face = int(vertexID / 6u);
    int corner = kFace[face * 4 + kTri[int(vertexID % 6u)]];
    float3 s = float3((corner & 1) != 0 ? 1.0 : -1.0, (corner & 2) != 0 ? 1.0 : -1.0, (corner & 4) != 0 ? 1.0 : -1.0);
    float3 c = D.v[0].xyz;
    float3 ax = D.v[1].xyz;
    float3 ay = D.v[2].xyz;
    float3 az = D.v[3].xyz;
    float3 world = c + ax * s.x + ay * s.y + az * s.z;

    // Outward face normal (scaled) and the face centre.
    float sgn = (face & 1) == 0 ? 1.0 : -1.0;
    float3 n = sgn * (face < 2 ? ax : (face < 4 ? ay : az));
    float3 fc = c + n;
    float3 toEye = F.eye.xyz - fc * F.eye.w;
    if (dot(n, toEye) > 0.0) {   // camera-facing: drop the face
        output.position = float4(0.0, 0.0, 2.0, 1.0);
        return output;
    }
    output.position = mul(transpose(F.viewProj), float4(world, 1.0));
    return output;
}

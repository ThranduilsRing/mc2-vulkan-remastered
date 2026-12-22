// Native Slang port of mech_depth.vert -- interface preserved exactly
// (locations 0/2/3/4 in, location 0 out, set 0 bindings 0/1/2, invariant
// position as in the GLSL source text) -- see SLANG-CONVERT batch 09.
// The GLSL bone-matrix column fill becomes transpose(float4x4(row0..row3));
// the MechFrameUBO matrices are row_major (ColMajor = GLSL upload), so
// worldToClipGL * v is mul(transpose(worldToClipGL), v).
#include "include/mech_frame_ubo_vk.slang"
#include "../include/gpu_abi_mech_instance.gen.slang"
#include "../include/axis.slang"
#include "../include/mech_render_flags.slang"
#if defined(MECH_VERTEX_PULL)
#include "include/mech_vertex_pull_vk.slang"   // mech_depth_pull.vert.slang: one instanced draw per run (MC2_MECH_VERTEX_PULL)
#define MECH_PULL_PARAM , uint vertexID : SV_VulkanVertexID
#else
#define MECH_PULL_PARAM
#endif

[[vk::binding(1, 0)]] StructuredBuffer<GpuMechInstance> uInst;
struct GpuMechBone { float4 row0, row1, row2, row3; };
[[vk::binding(2, 0)]] StructuredBuffer<GpuMechBone> uBones;

float4x4 boneMatrix(GpuMechBone bn) { return transpose(float4x4(bn.row0, bn.row1, bn.row2, bn.row3)); }

struct VSOut
{
    float4 position : SV_Position; // Invariant added by slang_compile.py for both mech passes.
    [[vk::location(0)]] float2 vUv;
};

[shader("vertex")]
VSOut main([[vk::location(0)]] float3 a_position,
           [[vk::location(2)]] float2 a_uv,
           [[vk::location(3)]] uint4 a_boneIndices,
           [[vk::location(4)]] float4 a_boneWeights,
           uint instanceID : SV_VulkanInstanceID MECH_PULL_PARAM)
{
    VSOut output;
    GpuMechInstance inst = uInst[instanceID];
    const bool preskinned = (inst.renderFlags & MECH_RENDER_FLAG_PRESKINNED) != 0u;   // posed by mech_skin.comp.slang: identity, no bone fetch
#if defined(MECH_VERTEX_PULL)
    if (preskinned) a_position = mechPullPosition(mechPullVertex(vertexID, instanceID));   // the bind-pose fetch holds uv already
#endif
    // A scalar Slang constructor splats every lane. GLSL mat4(s) fills only the diagonal.
    float d = preskinned ? 1.0 : 0.0;
    float4x4 boneT = float4x4(d,0,0,0, 0,d,0,0, 0,0,d,0, 0,0,0,d);
    for (int bi = 0; bi < 4 && !preskinned; ++bi) {
        float w = a_boneWeights[bi];
        if (w > 0.0) {
            GpuMechBone bn = uBones[a_boneIndices[bi] + inst.baseBoneOffset];
            boneT += w * boneMatrix(bn);
        }
    }
    float4 worldStuff = mul(boneT, float4(a_position, 1.0));
    float3 worldMC2 = mc2ToRender(worldStuff.xyz);
    float4 clip = mul(transpose(uFrame.worldToClipGL), float4(worldMC2, 1.0));
    clip.z += uFrame.objectDepthBias * clip.z;
    output.position = clip;
    output.vUv = a_uv;
    return output;
}

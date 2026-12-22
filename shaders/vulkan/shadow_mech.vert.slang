// VK mech shadow-caster VS: depth-only, instanced and skinned. The twin of shaders/shadow_mech.vert (GL): the same weighted bone blend and the Stuff -> MC2
// swizzle, written into the same forward-Z light-space clip position the static-prop caster VS writes, so one render pass holds both kinds of caster.
// mat4(row0..row3) is intentionally the transpose of the Stuff bone matrix so boneT * v is the row-vector product (see mech_tier1.vert.slang): do NOT "fix" it.
// The run's first instance is the draw's firstInstance, so gl_InstanceIndex addresses the instance record directly and no per-run uniform exists.
// Native Slang port of shadow_mech.vert -- interface preserved exactly
// (locations 0/3/4 in, SV_VulkanInstanceID for gl_InstanceIndex, set 0
// bindings 0/1/2) -- see SLANG-CONVERT batch 09. Buffer matrices carry
// `row_major` (SPIR-V ColMajor = GLSL upload bytes); the GLSL bone-matrix
// column fill becomes transpose(float4x4(row0..row3)).

#include "../include/gpu_abi_mech_instance.gen.slang"
#include "../include/axis.slang"
#include "../include/mech_render_flags.slang"

// The same per-frame UBO the static-prop caster VS reads (one buffer for both pipelines); only the matrix is used here.
struct ShadowFrameUBO {
    row_major float4x4 lightSpaceMatrix;
    int  instBase;
    int  _pad0;
    int  _pad1;
    int  _pad2;
};

[[vk::binding(0, 0)]]
ConstantBuffer<ShadowFrameUBO> uFrame;

// Per-instance record (64B): generated from RenderCore/gpu_abi/GpuMechInstance.h; a stride that differs from the C++ record shifts every run past the first.
struct GpuMechBone { float4 row0, row1, row2, row3; };
[[vk::binding(1, 0)]] StructuredBuffer<GpuMechInstance> uInst;
[[vk::binding(2, 0)]] StructuredBuffer<GpuMechBone> uBones;

float4x4 boneMatrix(GpuMechBone b) { return transpose(float4x4(b.row0, b.row1, b.row2, b.row3)); }

struct VSOut
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOut main([[vk::location(0)]] float3 a_position,
           [[vk::location(3)]] uint4 a_boneIndices,   // R8G8B8A8_UINT
           [[vk::location(4)]] float4 a_boneWeights,   // R8G8B8A8_UNORM
           uint instanceID : SV_VulkanInstanceID)
{
    VSOut output;
    GpuMechInstance inst = uInst[instanceID];
    const bool preskinned = (inst.renderFlags & MECH_RENDER_FLAG_PRESKINNED) != 0u;   // posed by mech_skin.comp.slang: identity, no bone fetch
    // A scalar Slang constructor splats every lane. GLSL mat4(s) fills only the diagonal.
    float d = preskinned ? 1.0 : 0.0;
    float4x4 boneT = float4x4(d,0,0,0, 0,d,0,0, 0,0,d,0, 0,0,0,d);
    for (int i = 0; i < 4 && !preskinned; ++i) {
        float w = a_boneWeights[i];
        if (w > 0.0) {
            GpuMechBone b = uBones[a_boneIndices[i] + inst.baseBoneOffset];
            boneT += w * boneMatrix(b);
        }
    }
    float4 worldStuff = mul(boneT, float4(a_position, 1.0));
    float3 worldMC2 = mc2ToRender(worldStuff.xyz);
    output.position = mul(transpose(uFrame.lightSpaceMatrix), float4(worldMC2, 1.0));
    // Ground vehicles (renderFlags bit 6) cast through the mover prop feed (captureMoverShadowShape), as before:
    // collapse their mech-feed copy outside the clip volume.
    if ((inst.renderFlags & MECH_RENDER_FLAG_LEGACY_VEHICLE) != 0u) output.position = float4(2.0, 2.0, 2.0, 1.0);
    return output;
}

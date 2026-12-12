// Shared interface of the impact box-decal pass (GameOS/gameos/vulkan_impact_decals.cpp): the per-decal record
// (RenderCore/ImpactDecals.h GpuDecal, 8 x vec4) and the frame block. MC2 world space throughout.
// Slang port of impact_decal_common.glsl -- see SLANG-CONVERT batch 04. The
// frame matrices carry `row_major` so their SPIR-V storage is ColMajor, byte-
// identical to the GLSL mat4 CPU upload; Slang then reads the HLSL matrix
// value as the transpose of the GLSL matrix, so use sites write the GLSL
// `F.viewProj * v` as mul(transpose(F.viewProj), v) (docs/shaders-slang.md).

struct ImpactDecal { float4 v[8]; };

struct ImpactFrame {
    row_major float4x4 viewProj;
    row_major float4x4 invViewProj;
    float4 eye;        // homogeneous camera point
    float4 lightDir;   // toward the sun; w = ambient share of the relight
    float4 screen;     // w, h, 1/w, 1/h
};

[[vk::binding(4, 0)]]
ConstantBuffer<ImpactFrame> F;

[[vk::binding(5, 0)]]
StructuredBuffer<ImpactDecal> decals;

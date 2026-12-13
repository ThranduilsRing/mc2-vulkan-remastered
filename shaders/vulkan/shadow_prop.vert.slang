// VK-P8a SHADOW-INTEROP — depth-only INSTANCED static-prop shadow-caster VS.
// =============================================================================
// This is the LIVE geometry-region VS. It reproduces the GL producer shaders/shadow_static_prop.vert
// math BIT-FOR-BIT so a VK-produced D32 shadow map matches the GL-produced one:
//
//   GL (shadow_static_prop.vert):
//     vec4 worldStuff = vec4(a_position, 1.0) * inst.modelMatrix;   // row-vector * M
//     vec3 worldMC2   = mc2ToRender(worldStuff.xyz); // Stuff->MC2
//     gl_Position     = lightSpaceMatrix * vec4(worldMC2, 1.0);
//
// LOCKSTEP with C++ GpuStaticPropInstance (gos_static_prop_batcher.h, 112B,
// static_assert'd) — the VK instance SSBO is a byte-identical memcpy of the SAME
// std430 POD the GL path binds, so `inst.modelMatrix` is loaded from the identical
// 16 floats. GL uploaded modelMatrix with GL_FALSE (no transpose); GLSL fills a
// mat4 from linear memory column-major, so `vec4(pos,1) * modelMatrix` here is the
// exact same operation as the GL VS. lightSpaceMatrix is the engine's
// getDynamicLightSpaceMatrix() (also GL_FALSE upload), carried in the per-frame UBO
// as 16 linear floats; GLSL loads it column-major, and the GL VS applies it as
// `lightSpaceMatrix * v` (matrix * column vector) — reproduced identically here.
//
// The whole file compiles to SPIR-V at build time (slangc). Vulkan reverse-Z
// is NOT used for shadows — the GL dynamic shadow map is forward-Z [0,1] GL_LESS, so
// the pipeline uses depthCompareOp=LESS and z stays [0,1]. Vulkan's clip space is
// already y-down/z[0,1]; gl_Position here is the light-space clip position and the
// depth written is gl_Position.z/w, matching GL calcShadow's stored convention.
// Native Slang port of shadow_prop.vert -- interface preserved exactly (locations
// 0/2 in, 0..2 out, set 0 bindings 0/1, 16-byte push constant, DrawIndex built-in)
// -- see SLANG-CONVERT batch 05. Buffer matrices carry `row_major` so their SPIR-V
// storage is ColMajor, byte-identical to the GLSL mat4 CPU upload; the GLSL
// `M * v` / `v * M` uses become mul(transpose(M), v) / mul(v, transpose(M))
// (docs/shaders-slang.md; per-component constituents verified in disassembly).

#include "../include/gpu_abi_static_prop_instance.gen.slang"
#include "../include/axis.slang"

struct DrawPush {
    uint2 rowsAddr;
    uint  packetBase;
    uint  _pad;
};

[[vk::push_constant]]
DrawPush pc;

// Per-frame UBO: the dynamic light-space matrix (16 linear floats, GL_FALSE upload)
// + the per-type instance-base offset (mirrors the GL u_instBase uniform, since the
// caller sorts instances by typeID and draws each type-run with a base offset).
struct ShadowFrameUBO {
    row_major float4x4 lightSpaceMatrix;   // getDynamicLightSpaceMatrix() — GL_FALSE (column-major load)
    int  instBase;           // per-type-run base index into the instance SSBO
    int  _pad0;
    int  _pad1;
    int  _pad2;
};

[[vk::binding(0, 0)]]
ConstantBuffer<ShadowFrameUBO> uFrame;

// Instance SSBO (set 0 binding 1 — same single descriptor set as the UBO, matching
// the C++ one-set / two-binding layout). Byte-identical to C++ GpuStaticPropInstance
// (112B, alignas(16)).
// Only modelMatrix is read (the shadow VS ignores the rest), but the FULL 112-byte
// layout is kept so instance strides match the memcpy'd POD exactly.
[[vk::binding(1, 0)]]
StructuredBuffer<GpuStaticPropInstance> uInstances;

struct VSOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 v_uv;
    [[vk::location(1)]] nointerpolation uint v_row;
    [[vk::location(2)]] nointerpolation uint v_foliage;
};

[shader("vertex")]
VSOut main([[vk::location(0)]] float3 a_position,
           [[vk::location(2)]] float2 a_uv,
           uint instanceID : SV_VulkanInstanceID)
{
    VSOut output;
    // gl_DrawIDARB: slangc has no SV_DrawID semantic; the SPIR-V DrawIndex built-in
    // (DrawParameters capability, already in the GLSL module) is loaded directly.
    uint drawID = spirv_asm {
        OpCapability DrawParameters;
        result : $$uint = OpLoad builtin(DrawIndex:uint)
    };
    GpuStaticPropInstance inst = uInstances[uFrame.instBase + int(instanceID)];
    // Row-vector * M — identical to the GL VS (Stuff std430 column-major convention).
    float4 worldStuff = mul(float4(a_position, 1.0), transpose(inst.modelMatrix));
    // Stuff -> MC2 frame swizzle — identical to the GL VS.
    float3 worldMC2 = mc2ToRender(worldStuff.xyz);
    output.position = mul(transpose(uFrame.lightSpaceMatrix), float4(worldMC2, 1.0));
    output.v_uv = a_uv;
    output.v_row = pc.packetBase + drawID;
    output.v_foliage = (inst.flags & 4u) == 0u ? 0u : (inst.flags >> 8u) != 0u ? 2u : 1u;
    return output;
}

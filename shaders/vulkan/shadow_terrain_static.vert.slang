// The terrain casters of the VK static sun shadow map (vulkan_shadow_static_map.cpp).
// GL twin: shaders/shadow_terrain.{vert,tesc,tese} in the static pre-pass, which projects the world position with the static light matrix (the dirt
// displacement there samples the colormap at uv 0, so this flat port leaves it out). The vertex is already an MC2 world position, so no axis swap: the
// prop casters swap because their model matrices produce Stuff-space positions.
// Native Slang port of shadow_terrain_static.vert -- interface preserved exactly (location 0
// vec3 in, set 0 binding 0) -- see SLANG-CONVERT batch 05. The frame matrix carries
// `row_major` so its SPIR-V storage is ColMajor, byte-identical to the GLSL mat4 CPU
// upload; the GLSL `M * v` use becomes mul(transpose(M), v) (docs/shaders-slang.md).

// LOCKSTEP with C++ StaticFrameUBO and shadow_prop.vert ShadowFrameUBO (std140; instBase unused here).
struct ShadowFrameUBO {
    row_major float4x4 lightSpaceMatrix;
    int  instBase;
    int  _pad0;
    int  _pad1;
    int  _pad2;
};

[[vk::binding(0, 0)]]
ConstantBuffer<ShadowFrameUBO> uFrame;

struct VSOut
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOut main([[vk::location(0)]] float3 a_position)
{
    VSOut output;
    output.position = mul(transpose(uFrame.lightSpaceMatrix), float4(a_position, 1.0));
    return output;
}

// Mech-lab panel backdrop: one fullscreen triangle over the panel viewport. uv (0..1) is framebuffer-oriented
// (row 0 = panel bottom, the target stores rows bottom-up); the fragment stage flips it to panel y-down.
// Slang port of mech_backdrop.vert -- interface preserved exactly (location 0
// vec2 out, SV_VulkanVertexID built-in) -- see SLANG-CONVERT batch 03.

struct VSOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 vUv;
};

[shader("vertex")]
VSOut main(uint vertexID : SV_VulkanVertexID)
{
    VSOut output;
    float2 p = float2(float((vertexID << 1) & 2u), float(vertexID & 2u));
    output.vUv = p;
    output.position = float4(p * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

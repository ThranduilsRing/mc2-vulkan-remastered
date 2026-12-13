// Shared fullscreen-triangle vertex shader (no vertex buffer): vertex index
// 0..2 -> one oversized triangle, TexCoord = [0,1] screen UV. One module serves
// every fullscreen pass (composite, motion vectors, SMAA/AA, edge fog, OOB fog,
// valley fog, shadow resolve and debug overlay, cloud shadow, shoreline.)
// Slang port of fullscreen_tri.vert -- interface preserved exactly
// (location 0 vec2 out, SV_VulkanVertexID built-in).

struct VSOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 TexCoord;
};

[shader("vertex")]
VSOut main(uint vertexID : SV_VulkanVertexID)
{
    VSOut output;
    output.TexCoord = float2(float((vertexID << 1) & 2u), float(vertexID & 2u));
    output.position = float4(output.TexCoord * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

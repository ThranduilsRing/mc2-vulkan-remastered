// VK-PARITY-F3: Vulkan port of shaders/hdri_skybox.vert. Fullscreen triangle,
// NDC passed through (the VK shared GBuffer uses the same NDC->memory mapping as
// the GL scene FBO, so no flip is needed -- see fog_oob.vert).
// Slang port of hdri_sky.vert -- interface preserved exactly (location 0 vec2
// out, SV_VulkanVertexID built-in) -- see SLANG-CONVERT batch 03.

struct VSOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 vNdc;
};

[shader("vertex")]
VSOut main(uint vertexID : SV_VulkanVertexID)
{
    VSOut output;
    float2 ndc = float2(vertexID == 1u ? 3.0 : -1.0,
                        vertexID == 2u ? 3.0 : -1.0);
    output.vNdc = ndc;
    // z = 0.0 = reverse-Z far plane: the pipeline's GEQUAL depth test passes only
    // where nothing nearer was written (the sky), exactly the pixels GL's
    // draw-sky-first-then-terrain order leaves visible.
    output.position = float4(ndc, 0.0, 1.0);
    return output;
}

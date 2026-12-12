// HUD text/scene-blit vertex shader (Slang port of hud_tex.vert): pixel-space
// position + packed ARGB + atlas UV, shifted to NDC by the extent push constant
// and divided by RHW; scene UV/depth travel flat (noperspective). Interface
// preserved exactly (locations 0..2 in, 0..3 out with NoPerspective on 2/3,
// 24-byte push constant) -- see SLANG-CONVERT batch 01.

struct HudPush
{
    float2 extent;
    uint texW;
    uint texH;
    uint textMode;
    uint foreground;
};

[[vk::push_constant]]
HudPush pc;

struct VSOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] float4 vColor;
    [[vk::location(1)]] float2 vUv;
    [[vk::location(2)]] noperspective float2 vSceneUv;
    [[vk::location(3)]] noperspective float vSceneDepth;
};

float4 unpackArgb(uint c)
{
    float a = float((c >> 24) & 0xffu) / 255.0;
    float r = float((c >> 16) & 0xffu) / 255.0;
    float g = float((c >>  8) & 0xffu) / 255.0;
    float b = float( c        & 0xffu) / 255.0;
    return float4(r, g, b, a);
}

[shader("vertex")]
VSOut main([[vk::location(0)]] float4 inPos, [[vk::location(1)]] uint inArgb,
           [[vk::location(2)]] float2 inUv)
{
    VSOut output;
    float2 ndc = float2((inPos.x / pc.extent.x) * 2.0 - 1.0,
                        1.0 - (inPos.y / pc.extent.y) * 2.0);
    output.position = float4(ndc, 0.0, 1.0) / max(inPos.z, 0.000001);
    output.vSceneUv = ndc * 0.5 + 0.5;
    output.vSceneDepth = inPos.w;
    output.vColor = unpackArgb(inArgb);
    output.vUv = inUv;
    return output;
}

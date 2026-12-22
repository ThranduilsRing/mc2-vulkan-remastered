// HUD flat-color vertex shader (Slang port of hud_color.vert): pixel-space
// position + packed ARGB diamond/line batch, shifted to NDC by the extent push
// constant. Interface preserved exactly (locations 0 vec2 / 1 uint in,
// location 0 vec4 out, 8-byte push constant) -- see SLANG-CONVERT batch 01.

struct HudPush
{
    float2 extent;
};

[[vk::push_constant]]
HudPush pc;

struct VSOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] float4 vColor;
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
VSOut main([[vk::location(0)]] float2 inPos, [[vk::location(1)]] uint inArgb)
{
    VSOut output;
    float2 ndc = float2((inPos.x / pc.extent.x) * 2.0 - 1.0,
                        1.0 - (inPos.y / pc.extent.y) * 2.0);
    output.position = float4(ndc, 0.0, 1.0);
    output.vColor = unpackArgb(inArgb);
    return output;
}

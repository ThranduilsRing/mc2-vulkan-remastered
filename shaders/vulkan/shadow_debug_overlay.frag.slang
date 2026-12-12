// VK shadow debug overlay: CSM dynamic-array diagnostic path.
// Slang port of shadow_debug_overlay.frag -- interface preserved exactly
// (set 0 binding 0 sampler2DArray, location 0 in/out, 16-byte push constant) --
// see SLANG-CONVERT batch 03.

[[vk::binding(0, 0)]] Sampler2DArray<float4> shadowDebugArray;

struct Params
{
    int layer;
    int _pad0;
    int _pad1;
    int _pad2;
};

[[vk::push_constant]]
Params u;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0
{
    float d = shadowDebugArray.Sample(float3(TexCoord, float(u.layer))).r;

    if (d >= 0.999)
    {
        return float4(1.0, 0.0, 1.0, 1.0);
    }
    if (d <= 0.001)
    {
        return float4(1.0, 0.0, 0.0, 1.0);
    }

    float v = pow(d, 0.5);
    return float4(v, v, v, 1.0);
}

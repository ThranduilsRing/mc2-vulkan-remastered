// Darkens the picture once by the darkest plant shadow on each pixel (GameOS/gameos/grass_shadow_mask.h); the pipeline multiplies.
[[vk::binding(0, 0)]] Texture2D<float4> shadowMask;

[shader("fragment")]
float4 main(float4 pixel : SV_Position) : SV_Target0
{
    float3 light = shadowMask.Load(int3(int2(pixel.xy), 0)).rgb;
    if (all(light >= 1.0)) discard;
    return float4(light, 1.0);
}

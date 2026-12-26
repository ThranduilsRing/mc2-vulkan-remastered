// Linear lighting on sRGB texture samples, then encode for the same UNORM target as the HUD.
struct CockpitPush {
    float4 lens;
    float4 toSun;
    float4 sun;
    float4 sky;
    float4 base;
    float4 emission; // w = glass
};
[[vk::push_constant]] CockpitPush pc;
[[vk::binding(0, 0)]] Sampler2D<float4> paint;
[[vk::binding(1, 0)]] Sampler2D<float4> lamps;

[shader("fragment")]
float4 main([[vk::location(0)]] float3 normal, [[vk::location(1)]] float2 uv) : SV_Target {
    float3 n = normalize(normal);
    float4 albedo = paint.Sample(uv) * pc.base;
    float3 ambient = 0.08 + pc.sky.rgb * (0.9 + 0.45 * n.y);
    float3 direct = pc.sun.rgb * saturate(dot(n, pc.toSun.xyz));
    float3 lit = albedo.rgb * (ambient + direct) + lamps.Sample(uv).rgb * pc.emission.rgb;
    float3 encoded = max(0.0, 1.055 * pow(saturate(lit), 1.0 / 2.4) - 0.055);
    return float4(encoded, pc.emission.w > 0 ? albedo.a : 1.0);
}

// FXAA spatial AA fragment shader (Slang port of aa_fxaa.frag): luma range
// test, edge-direction estimate and two-tap blend along the edge. Interface
// preserved exactly (set 0 binding 0 sampler2D, location 0 in/out, 16-byte
// push constant with metrics.xy) -- see SLANG-CONVERT batch 02.

[[vk::binding(0, 0)]] Sampler2D<float4> sceneTex;

struct AAParams
{
    float4 metrics;
};

[[vk::push_constant]]
AAParams aa;

float fxaaLuma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }

float3 fxaaFilter(float2 uv, float2 rcp)
{
    float3 rgbM = sceneTex.Sample(uv).rgb;
    float lumaM = fxaaLuma(rgbM);
    float lumaN = fxaaLuma(sceneTex.Sample(uv + float2(0.0, -rcp.y)).rgb);
    float lumaS = fxaaLuma(sceneTex.Sample(uv + float2(0.0,  rcp.y)).rgb);
    float lumaE = fxaaLuma(sceneTex.Sample(uv + float2( rcp.x, 0.0)).rgb);
    float lumaW = fxaaLuma(sceneTex.Sample(uv + float2(-rcp.x, 0.0)).rgb);

    float rangeMin = min(lumaM, min(min(lumaN, lumaS), min(lumaE, lumaW)));
    float rangeMax = max(lumaM, max(max(lumaN, lumaS), max(lumaE, lumaW)));
    float range = rangeMax - rangeMin;

    if (range < max(0.0312, rangeMax * 0.125))
        return rgbM;

    float lumaNW = fxaaLuma(sceneTex.Sample(uv + float2(-rcp.x, -rcp.y)).rgb);
    float lumaNE = fxaaLuma(sceneTex.Sample(uv + float2( rcp.x, -rcp.y)).rgb);
    float lumaSW = fxaaLuma(sceneTex.Sample(uv + float2(-rcp.x,  rcp.y)).rgb);
    float lumaSE = fxaaLuma(sceneTex.Sample(uv + float2( rcp.x,  rcp.y)).rgb);

    float2 dir;
    dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
    dir.y =  ((lumaNW + lumaSW) - (lumaNE + lumaSE));

    float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * 0.25 * (1.0 - 0.25), 1.0 / 128.0);
    float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    const float SPAN_MAX = 8.0;
    dir = clamp(dir * rcpDirMin, float2(-SPAN_MAX), float2(SPAN_MAX)) * rcp;

    float3 rgbA = 0.5 * (
        sceneTex.Sample(uv + dir * (1.0 / 3.0 - 0.5)).rgb +
        sceneTex.Sample(uv + dir * (2.0 / 3.0 - 0.5)).rgb);
    float3 rgbB = rgbA * 0.5 + 0.25 * (
        sceneTex.Sample(uv + dir * -0.5).rgb +
        sceneTex.Sample(uv + dir *  0.5).rgb);

    float lumaB = fxaaLuma(rgbB);
    return (lumaB < rangeMin || lumaB > rangeMax) ? rgbA : rgbB;
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0
{
    return float4(fxaaFilter(TexCoord, aa.metrics.xy), 1.0);
}

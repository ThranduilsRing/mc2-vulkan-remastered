// VK-POST-COMPOSITE-NATIVE-1: conservative Visual-mode composite shader.
// This is the first runtime slice: scene color + exposure + existing visual grade.
// Slang port of postprocess_visual.frag -- interface preserved exactly (set 0
// bindings 0 sampler2D / 1 usampler2D, location 0 in/out, FragCoord built-in,
// 128-byte push constant, spec constants 0 int / 1 bool / 2 bool / 3 bool).
// See SLANG-CONVERT batch 02.

[[vk::binding(0, 0)]] Sampler2D<float4> sceneTex;
[[vk::binding(1, 0)]] Sampler2D<uint> objectIdTex;   // one component, as the R32ui id image; <uint4> compiled to Rgba32ui

struct Params
{
    float4 p0; // exposure, inverse source extent, cubic upscale
    float4 p1; // encoded reconstruction, reserved.yz, casEnabled
    float4 p2; // viewMode, lowLightGain, lowLightTint.r, lowLightTint.g
    float4 p3; // lowLightTint.b, engineIdxBase, casSharpness, tonemapMode
    float4 p4; // grade.rgb, vignette strength
    float4 p5; // shadows.rgb, top warmth strength
    float4 p6; // highlights.rgb, 1/screenGamma
    float4 p7; // top warmth.rgb, daylight shadow lift
};

[[vk::push_constant]]
Params u;

// Profile output is neutral by default. CAS grades each tap consistently.
float3 gradeSample(float3 sampleColor, float2 uv)
{
    if (u.p1.x != 0.0) return sampleColor;
    float3 color = sampleColor * u.p0.x;
    if (u.p7.w != 0.0)
        color *= 1.0 + u.p7.w * (1.0 - smoothstep(0.05, 0.85, dot(color, float3(0.299, 0.587, 0.114))));

    color *= u.p4.rgb;
    // Neutral defaults (grade colours 1, vignette 0, warmth 0) multiply by exactly 1: skip the maths.
    float3 warm = u.p6.rgb;
    float3 cool = u.p5.rgb;
    if (any(warm != float3(1.0)) || any(cool != float3(1.0)))
    {
        float lum = dot(color, float3(0.299, 0.587, 0.114));
        color *= lerp(cool, warm, smoothstep(0.10, 0.75, lum));
    }

    if (u.p4.w != 0.0)
    {
        float2 vdir = uv - float2(0.5);
        float vdist = length(vdir * float2(1.0, 0.6));
        float vignette = 1.0 - smoothstep(0.25, 0.85, vdist);
        color *= lerp(1.0 - u.p4.w, 1.0, vignette);
    }

    if (u.p5.w == 0.0) return color;
    float sunBias = pow(smoothstep(0.0, 1.0, 1.0 - uv.y), 1.5);
    return lerp(color, color * u.p7.rgb, sunBias * u.p5.w);
}

float3 gradeColor(float2 uv) { return gradeSample(sceneTex.Sample(uv).rgb, uv); }

// Separable Catmull-Rom reconstruction: merge the two positive middle weights
// with bilinear filtering, reducing sixteen source texels to nine fetches.
float3 upscaleColor(float2 uv)
{
    uint texW;
    uint texH;
    sceneTex.GetDimensions(texW, texH); // base-level size (GLSL textureSize(..., 0))
    float2 size = float2(float(texW), float(texH));
    float2 p = uv * size - 0.5;
    float2 base = floor(p);
    float2 f = p - base;
    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    float2 w3 = f * f * (-0.5 + 0.5 * f);
    float2 w12 = w1 + w2;
    float2 a = (base - 0.5) / size;
    float2 b = (base + 0.5 + w2 / w12) / size;
    float2 c = (base + 2.5) / size;
    float3 color = sceneTex.Sample(float2(a.x, a.y)).rgb * w0.x * w0.y
                 + sceneTex.Sample(float2(b.x, a.y)).rgb * w12.x * w0.y
                 + sceneTex.Sample(float2(c.x, a.y)).rgb * w3.x * w0.y
                 + sceneTex.Sample(float2(a.x, b.y)).rgb * w0.x * w12.y
                 + sceneTex.Sample(float2(b.x, b.y)).rgb * w12.x * w12.y
                 + sceneTex.Sample(float2(c.x, b.y)).rgb * w3.x * w12.y
                 + sceneTex.Sample(float2(a.x, c.y)).rgb * w0.x * w3.y
                 + sceneTex.Sample(float2(b.x, c.y)).rgb * w12.x * w3.y
                 + sceneTex.Sample(float2(c.x, c.y)).rgb * w3.x * w3.y;
    return gradeSample(max(color, float3(0.0)), uv);
}

// Which reconstruction a pipeline can run, fixed at pipeline creation. The CAS path inlines nine reconstructions (81 fetches with the cubic upscale), so a
// pipeline that never sharpens or never upscales compiles them out instead of carrying their registers into every pixel.
[[vk::constant_id(2)]] const bool CAS_PATH = true;
[[vk::constant_id(3)]] const bool CUBIC_PATH = true;

float3 reconstructedColor(float2 uv)
{
    return (CUBIC_PATH && u.p0.w != 0.0) ? upscaleColor(uv) : gradeColor(uv);
}

// Options.cfg PostCAS: contrast adaptive sharpening (AMD FidelityFX CAS) on the graded colour. Adaptive weight from the local min/max of the
// 3x3 neighbourhood, blended over the diamond ring; PostCASSharpness 0..1 maps to the AMD peak -1/8 .. -1/5.
float3 casFilter(float2 uv)
{
    float2 rcp = float2(u.p0.y, u.p0.z);
    float3 a = reconstructedColor(uv + float2(-rcp.x, -rcp.y));
    float3 b = reconstructedColor(uv + float2( 0.0,   -rcp.y));
    float3 c = reconstructedColor(uv + float2( rcp.x, -rcp.y));
    float3 d = reconstructedColor(uv + float2(-rcp.x,  0.0));
    float3 e = reconstructedColor(uv);
    float3 f = reconstructedColor(uv + float2( rcp.x,  0.0));
    float3 g = reconstructedColor(uv + float2(-rcp.x,  rcp.y));
    float3 h = reconstructedColor(uv + float2( 0.0,    rcp.y));
    float3 i = reconstructedColor(uv + float2( rcp.x,  rcp.y));

    float3 mnRing = min(min(min(d, e), min(f, b)), h);
    float3 mnCorner = min(min(a, c), min(g, i));
    float3 mn = mnRing + min(mnRing, mnCorner);

    float3 mxRing = max(max(max(d, e), max(f, b)), h);
    float3 mxCorner = max(max(a, c), max(g, i));
    float3 mx = mxRing + max(mxRing, mxCorner);

    float3 rcpMx = 1.0 / max(mx, float3(1.0 / 32768.0));
    float3 amp = clamp(min(mn, 2.0 - mx) * rcpMx, 0.0, 1.0);
    amp = sqrt(amp);

    float peak = -1.0 / lerp(8.0, 5.0, u.p3.z);
    float3 w = amp * peak;

    float3 rcpWeight = 1.0 / (1.0 + 4.0 * w);
    float3 outColor = (b * w + d * w + f * w + h * w + e) * rcpWeight;
    return max(outColor, 0.0);
}

// Options.cfg TonemapMode: filmic curves on the final graded colour (1 AgX, 2 Hable, 3 Reinhard; 0 leaves the colour alone).
float3 tmAgxContrast(float3 x)
{
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x
         + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

float3 tmAgx(float3 c)
{
    // GLSL mat3(...) args fill columns; Slang's float3x3 constructor fills
    // rows, so each scalar order below is the transpose of the GLSL one.
    const float3x3 m = float3x3(0.842479062253094, 0.0784335999999992, 0.0792237451477643,
                                0.0423282422610123, 0.878468636469772, 0.0791661274605434,
                                0.0423756549057051, 0.0784336, 0.879142973793104);
    const float3x3 mi = float3x3(1.19687900512017, -0.0980208811401368, -0.0990297440797205,
                                 -0.0528968517574562, 1.15190312990417, -0.0989611768448433,
                                 -0.0529716355144438, -0.0980434501171241, 1.15107367264116);
    const float lo = -12.47393;
    const float hi = 4.026069;
    c = mul(m, max(c, float3(0.0)));
    c = clamp(log2(max(c, float3(1e-10))), lo, hi);
    c = (c - lo) / 16.4999981; // glslang folded hi - lo before rounding to float32.
    c = tmAgxContrast(c);
    return clamp(mul(mi, c), 0.0, 1.0);
}

float3 tmHableP(float3 x)
{
    const float A = 0.15;
    const float B = 0.50;
    const float C = 0.10;
    const float D = 0.20;
    const float E = 0.02;
    // Match glslang's float32 constants for D * F and E / F (F = 0.30).
    const float df = 0.0599999987, ef = 0.0666666701;
    return ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + df)) - ef;
}

float3 tmHable(float3 c)
{
    return clamp(tmHableP(c * 2.0) / tmHableP(float3(11.2)), 0.0, 1.0);
}

float3 applyTonemap(float3 c)
{
    int mode = int(u.p3.w + 0.5);
    if (mode == 1) return tmAgx(c);
    if (mode == 2) return tmHable(c);
    if (mode == 3) return c / (1.0 + c);
    return c;
}

// Interleaved gradient noise: two deterministic per-pixel hashes (no frame term), combined into zero-mean triangular noise over [-1,1].
// Applied after the tonemap in display encoding so the 8-bit present store breaks the sky gradient's 1/255 contour bands.
float ignTriangle(float2 p)
{
    const float2 magic = float2(0.06711056, 0.00583715);
    float n0 = frac(52.9829189 * frac(dot(p, magic)));
    float n1 = frac(52.9829189 * frac(dot(p + float2(37.0, 17.0), magic)));
    return n0 + n1 - 1.0;
}

#include "output_transform.slang"

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord, float4 fragCoord : SV_Position) : SV_Target0
{
    float3 color = (CAS_PATH && u.p1.w != 0.0) ? casFilter(TexCoord)
               : reconstructedColor(TexCoord);
    if (u.p1.x != 0.0)
    {
        return float4(outputTransform(color, true, fragCoord), 1.0);
    }
    color = outputTransform(color, false, fragCoord);

    int viewMode = int(u.p2.x + 0.5);
    if (viewMode == 1)
    {
        uint id = objectIdTex.Sample(TexCoord).r;
        if (id == 0u)
        {
            color = float3(0.1);
        }
        else
        {
            color = float3(
                float((id       ) & 0xffu) / 255.0,
                float((id >>  8) & 0xffu) / 255.0,
                float((id >> 16) & 0xffu) / 255.0);
        }
    }
    else if (viewMode == 3)
    {
        float t = clamp(dot(color, float3(0.299, 0.587, 0.114)), 0.0, 1.0);
        int engineIdxBase = int(u.p3.y + 0.5);
        if (engineIdxBase > 0)
        {
            uint idx = objectIdTex.Sample(TexCoord).r & 0xfffffu;
            if (idx >= uint(engineIdxBase))
                t = max(t, 0.9);
        }
        float3 c0 = float3(0.00, 0.00, 0.10);
        float3 c1 = float3(0.30, 0.00, 0.40);
        float3 c2 = float3(0.85, 0.10, 0.05);
        float3 c3 = float3(1.00, 0.55, 0.00);
        float3 c4 = float3(1.00, 0.95, 0.40);
        float3 c5 = float3(1.00, 1.00, 1.00);
        if      (t < 0.2) color = lerp(c0, c1, t / 0.2);
        else if (t < 0.4) color = lerp(c1, c2, (t - 0.2) / 0.2);
        else if (t < 0.6) color = lerp(c2, c3, (t - 0.4) / 0.2);
        else if (t < 0.8) color = lerp(c3, c4, (t - 0.6) / 0.2);
        else              color = lerp(c4, c5, (t - 0.8) / 0.2);
    }
    else if (viewMode == 5)
    {
        float lum = dot(color, float3(0.299, 0.587, 0.114));
        float boosted = lum * u.p2.y;
        boosted = boosted / (1.0 + boosted * 0.3);
        float3 nv = boosted * float3(u.p2.z, u.p2.w, u.p3.x);
        float2 vd = TexCoord - float2(0.5);
        float vdist = length(vd * float2(1.0, 0.75));
        float nvVignette = 1.0 - smoothstep(0.20, 0.70, vdist);
        color = nv * lerp(0.65, 1.0, nvVignette);
    }

    return float4(color, 1.0);
}

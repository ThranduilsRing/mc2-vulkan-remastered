#include "include/retain_bindings.slang"
// VK-POST-SCREENFX-NATIVE-1 (rung 8.3) -- Vulkan port of shaders/shoreline.frag
// (fullscreen shoreline-foam pass, multiplicative DST_COLOR/ZERO -- values >1
// BRIGHTEN water pixels at the land/water boundary).
//
// Preserve the original noise, neighbor footprint and water classification.
//   set=0,binding=0  sceneDepthTex   -> sampler2D (declared by the GL source
//                    but never sampled; kept + bound for interface parity)
//   set=0,binding=1  sceneNormalTex  -> sampler2D (SHARED GBuffer1 -- the .a
//                    water tag 0.15..0.35 is what the pass keys on)
//   set=0,binding=2  ShorelineFxParams -> std140 UBO (screenSize, time).
//
// Convention matches ssao.frag: TexCoord = interpolated [0,1] screen UV from
// the fullscreen triangle; shared images are the very texels GL samples.

[[vk::binding(0, 0)]] Sampler2D<float4> sceneDepthTex;
[[vk::binding(1, 0)]] Sampler2D<float4> sceneNormalTex;

// std140 offsets (cross-checked offline by tools/check_ubo_layout.py label
// screenfx_shore against the CPU POD in vulkan_post_screenfx_native.cpp):
//   fxScreenSize @ 0  (vec2)
//   fxTime       @ 8
struct ShorelineFxParams {
    float2  fxScreenSize;
    float fxTime;
};
[[vk::binding(2, 0)]] ConstantBuffer<ShorelineFxParams> u;

// Aliases so the ported GL block below stays textually VERBATIM.
#define screenSize u.fxScreenSize
#define time       u.fxTime

//PORT-BEGIN:shorelineNoise
float3 mod289_3(float3 x) { return x - floor(x * (1.0 / 289.0)) * 289.0; }
float2 mod289_2(float2 x) { return x - floor(x * (1.0 / 289.0)) * 289.0; }
float3 permute(float3 x) { return mod289_3(((x * 34.0) + 1.0) * x); }

float snoise(float2 v) {
    const float4 C = float4(0.211324865405187,   // (3.0 - sqrt(3.0)) / 6.0
                             0.366025403784439,   // 0.5 * (sqrt(3.0) - 1.0)
                            -0.577350269189626,   // -1.0 + 2.0 * C.x
                             0.024390243902439);  // 1.0 / 41.0

    float2 i  = floor(v + dot(v, C.yy));
    float2 x0 = v - i + dot(i, C.xx);

    float2 i1 = (x0.x > x0.y) ? float2(1.0, 0.0) : float2(0.0, 1.0);
    float4 x12 = x0.xyxy + C.xxzz;
    x12.xy -= i1;

    i = mod289_2(i);
    float3 p = permute(permute(i.y + float3(0.0, i1.y, 1.0))
                                      + i.x + float3(0.0, i1.x, 1.0));

    float3 m = max(0.5 - float3(dot(x0, x0), dot(x12.xy, x12.xy), dot(x12.zw, x12.zw)), 0.0);
    m = m * m;
    m = m * m;

    float3 x = 2.0 * frac(p * C.www) - 1.0;
    float3 h = abs(x) - 0.5;
    float3 ox = floor(x + 0.5);
    float3 a0 = x - ox;

    m *= 1.79284291400159 - 0.85373472095314 * (a0 * a0 + h * h);

    float3 g;
    g.x = a0.x * x0.x + h.x * x0.y;
    g.yz = a0.yz * x12.xz + h.yz * x12.yw;

    return 130.0 * dot(m, g);
}

// Fractal Brownian Motion — layered noise for natural-looking patterns
float fbm(float2 p, int octaves) {
    float value = 0.0;
    float amplitude = 0.5;
    float frequency = 1.0;
    for (int i = 0; i < octaves; i++) {
        value += amplitude * snoise(p * frequency);
        frequency *= 2.0;
        amplitude *= 0.5;
    }
    return value;
}
//PORT-END:shorelineNoise

//PORT-BEGIN:shorelineMain
[shader("fragment")]
void main([[vk::location(0)]] float2 TexCoord, out float4 FragColor : SV_Target0)
{
    if (retainUnusedBindings()) {
        uint width, height;
        sceneDepthTex.GetDimensions(width, height);
        if (width == 0) TexCoord = 0.0;
    }
    float4 normalData = sceneNormalTex.Sample(TexCoord);
    float myAlpha = normalData.a;

    // Only process water pixels (alpha ~0.25 from terrain or water overlay)
    bool isWater = (myAlpha > 0.15 && myAlpha < 0.35);
    if (!isWater) {
        FragColor = float4(1.0);  // multiplicative identity — no change
        return;
    }

    float2 texelSize = 1.0 / screenSize;

    // Sample 8 neighbors at multiple radii to detect land/water boundary
    int landNeighbors = 0;
    const float2 offsets[8] = float2[](
        float2(-1, 0), float2(1, 0), float2(0, -1), float2(0, 1),
        float2(-1, -1), float2(1, -1), float2(-1, 1), float2(1, 1)
    );

    for (int r = 1; r <= 3; r++) {
        for (int i = 0; i < 8; i++) {
            float2 sampleUV = TexCoord + offsets[i] * texelSize * float(r) * 2.0;
            float neighborAlpha = sceneNormalTex.Sample(sampleUV).a;
            if (neighborAlpha > 0.5) landNeighbors++;  // terrain
        }
    }

    if (landNeighbors == 0) {
        FragColor = float4(1.0);  // no shore
        return;
    }

    // Shore intensity based on land neighbor count
    float shoreIntensity = float(landNeighbors) / 24.0;
    shoreIntensity = smoothstep(0.1, 0.5, shoreIntensity);

    const float foam = 1.0;

    // Brighten water at shore (multiplicative > 1.0)
    float foamBrightness = shoreIntensity * foam * 0.4;
    FragColor = float4(1.0 + foamBrightness, 1.0 + foamBrightness, 1.0 + foamBrightness * 0.9, 1.0);
}
//PORT-END:shorelineMain

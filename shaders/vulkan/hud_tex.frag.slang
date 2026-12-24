// HUD text/scene-blit fragment shader (Slang port of hud_tex.frag): samples
// the packed RGBA atlas SSBO (nearest texel, or trilinear-ish mip blend with
// premultiply un-do for text modes >= 2; flat foreground color for mode 1;
// reverse-Z depth rejection against sceneNormal/sceneDepth for mode 3).
// Interface preserved exactly (set 0 bindings 0/1/2, location 0 out,
// locations 0..3 in with NoPerspective on 2/3, 24-byte push constant, spec
// constant id 0 bool) -- see SLANG-CONVERT batch 01.

[[vk::constant_id(0)]] const bool HDR_OPAQUE = false;

[[vk::binding(0, 0)]] StructuredBuffer<uint> texels;
[[vk::binding(1, 0)]] Sampler2D<float4> sceneNormal;
[[vk::binding(2, 0)]] Sampler2D<float4> sceneDepth;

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

float4 unpackRgba(uint c)
{
    float r = float( c        & 0xffu) / 255.0;
    float g = float((c >>  8) & 0xffu) / 255.0;
    float b = float((c >> 16) & 0xffu) / 255.0;
    float a = float((c >> 24) & 0xffu) / 255.0;
    return float4(r, g, b, a);
}

float4 unpackArgb(uint c)
{
    float a = float((c >> 24) & 0xffu) / 255.0;
    float r = float((c >> 16) & 0xffu) / 255.0;
    float g = float((c >>  8) & 0xffu) / 255.0;
    float b = float( c        & 0xffu) / 255.0;
    return float4(r, g, b, a);
}

float4 mipSample(float2 uv, uint level)
{
    uint w = pc.texW >> level;
    uint offset = (pc.texW * pc.texW - w * w) * 4u / 3u;
    float2 p = clamp(uv * float(w) - 0.5, float2(0.0), float2(float(w - 1u)));
    float2 f = frac(p);
    uint2 a = uint2(p);
    uint2 b = min(a + 1u, uint2(w - 1u));
    return lerp(lerp(unpackRgba(texels[offset + a.y * w + a.x]),
                     unpackRgba(texels[offset + a.y * w + b.x]), f.x),
                lerp(unpackRgba(texels[offset + b.y * w + a.x]),
                     unpackRgba(texels[offset + b.y * w + b.x]), f.x), f.y);
}

[shader("fragment")]
float4 main([[vk::location(0)]] float4 vColor, [[vk::location(1)]] float2 vUv,
            [[vk::location(2)]] noperspective float2 vSceneUv,
            [[vk::location(3)]] noperspective float vSceneDepth) : SV_Target0
{
    float2 dx = ddx(vUv) * float(pc.texW), dy = ddy(vUv) * float(pc.texH);   // before the discard: undefined after it
    float4 sampleColor;
    if (pc.textMode == 3u) {
        // Reverse-Z depth rejects foreground solids; terrain, water and grass stay below the flat compass.
        uint sceneW, sceneH;
        sceneNormal.GetDimensions(sceneW, sceneH);   // base-level size (GLSL textureSize(..., 0))
        int2 pixel = clamp(int2(vSceneUv * float2(float(sceneW), float(sceneH))),
                           int2(0), int2(int(sceneW) - 1, int(sceneH) - 1));
        float surfaceClass = sceneNormal.Load(int3(pixel, 0)).a;
        bool underlay = surfaceClass > 247.5 / 255.0 || abs(surfaceClass - 0.875) < 0.01 || abs(surfaceClass - 0.9375) < 0.01;
        if (!underlay && sceneDepth.Load(int3(pixel, 0)).r > vSceneDepth + 0.00005) discard;
    }
    if (pc.textMode >= 2u) {
        float lod = clamp(log2(max(max(length(dx), length(dy)), 1.0)), 0.0, 11.0);
        uint level = uint(lod);
        sampleColor = lerp(mipSample(vUv, level), mipSample(vUv, min(level + 1u, 11u)), frac(lod));
        sampleColor.rgb /= max(sampleColor.a, 0.000001);
    } else {
        uint x = uint(clamp(vUv.x, 0.0, 0.999999) * float(pc.texW));
        uint y = uint(clamp(vUv.y, 0.0, 0.999999) * float(pc.texH));
        sampleColor = unpackRgba(texels[y * pc.texW + x]);
    }
    float4 outColor;
    if (pc.textMode == 1u) {
        outColor = unpackArgb(pc.foreground) * sampleColor.rrrr;
    } else {
        outColor = vColor * sampleColor;
    }
    if (HDR_OPAQUE) outColor.a = 1.0;
    return outColor;
}

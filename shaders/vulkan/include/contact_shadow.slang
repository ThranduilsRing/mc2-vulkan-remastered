// LIGHTING-25 screen-space sun contact shadows (slice 1, default OFF).
// A short world-space march from the receiver toward the sun, each step projected into the scene depth buffer: a step that lands
// behind the depth surface (reverse-Z: the stored depth is nearer the camera) within `thickness` world units is occluded. It catches
// the small-scale contact the shadow map and the RT ray floor miss (mech feet, rocks, wall bases). Not temporal: the per-pixel start
// offset is a fixed screen-space dither, the same every frame, so it cannot ghost. Depth-only: it works for every receiver class.
#ifndef MC2_CONTACT_SHADOW_SLANG
#define MC2_CONTACT_SHADOW_SLANG

static const int kContactSteps = 12;

// Interleaved gradient noise (Jimenez 2014), screen position only: a stable dither, never animated.
float contactDither(float2 pixel)
{
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// The camera position: the near-plane point at the screen centre (reverse-Z: depth 1 is the near plane).
float3 contactEye(float4x4 invViewProj)
{
    float4 c = mul(transpose(invViewProj), float4(0.0, 0.0, 1.0, 1.0));
    return c.xyz / c.w;
}

// Returns occlusion 0 (lit) .. 1 (contact shadow). worldPos/sunDir are Z-up world space (sunDir unit, toward the sun).
// viewProj/invViewProj use the same storage as the rest of this pass (mul(transpose(M), v)).
float contactShadowOcclusion(Sampler2D<float4> depthTex, float4x4 viewProj, float4x4 invViewProj, float2 pixel,
                             float3 worldPos, float3 sunDir, float rayLength, float thickness)
{
    if (rayLength <= 0.0 || sunDir.z <= 0.0) return 0.0;
    float3 eye = contactEye(invViewProj);
    float stepLen = rayLength / float(kContactSteps);
    float t = stepLen * (0.5 + contactDither(pixel));
    float occlusion = 0.0;
    for (int i = 0; i < kContactSteps; ++i, t += stepLen) {
        float3 p = worldPos + sunDir * t;
        float4 clip = mul(transpose(viewProj), float4(p, 1.0));
        if (clip.w <= 0.0) break;
        float3 ndc = clip.xyz / clip.w;
        float2 uv = ndc.xy * 0.5 + 0.5;
        if (any(uv != saturate(uv))) break;
        float sceneDepth = depthTex.SampleLevel(uv, 0.0).r;
        if (sceneDepth <= 0.0001) continue;              // sky: nothing in front of the ray here
        if (sceneDepth <= ndc.z) continue;               // the ray point is in front of the stored surface: open
        float4 s = mul(transpose(invViewProj), float4(ndc.xy, sceneDepth, 1.0));
        float3 surface = s.xyz / s.w;
        float gap = distance(eye, p) - distance(eye, surface);   // > 0: the stored surface hides the ray point
        if (gap > 0.05 * stepLen && gap < thickness) {   // small bias: depth quantisation at grazing angles is not an occluder
            // Fade the far end of the ray so the shadow edge is soft, not a hard cut at rayLength.
            occlusion = max(occlusion, 1.0 - smoothstep(0.6 * rayLength, rayLength, t));
            if (occlusion >= 0.999) break;
        }
    }
    return occlusion;
}

#endif

// Native Slang port of atmosphere_luts.frag -- interface preserved exactly (location 0 in/out,
// set 0 binding 0 depth sampler / binding 1 view UBO / binding 2 readonly LUT SSBO, push
// constants) -- see SLANG-CONVERT batch 06.
#include "include/atmosphere.slang"
#include "include/cloud_field.slang"

// LIGHTING-04.3: the moving cloud deck over the HDRI sky, per pixel. The deck is the same field, wind and clock the cloud shadows
// and the volumetric deck use (cloudCoverage at the deck's centre height), so a cloud seen in the sky is the cloud whose shadow
// crosses the ground. One fbm for coverage and one toward the sun for self-shade: ~0.1 ms at 4096x2160 [ESTIMATE, NOT RUN].
float4 skyCloudDeck(float2 uv)
{
    if (atmo.cloud.w < 1.0) return float4(0.0);                 // cloud shadows off: no deck
    float3 origin = unprojectAtmosphere(uv, 1.0);
    float3 ray = viewRay(uv, origin);
    if (ray.z < 0.002 || origin.z >= cloudCenter) return float4(0.0);   // looking down, or above the deck
    float t = (cloudCenter - origin.z) / ray.z;
    float3 p = origin + ray * t;
    float2 cuv = p.xy * atmo.cloud.z + atmo.ambient.w * atmo.cloud.xy;
    int octaves = int(atmo.cloud.w);
    float cover = cloudCoverage(cuv, atmo.threshold, octaves);
    if (cover <= 0.0) return float4(0.0);
    // Self-shade: coverage a little toward the sun darkens the lit side, as in the volumetric deck.
    float2 toSun = atmo.sun.xy * (170.0 * atmo.cloud.z) / max(atmo.sun.z, 0.15);
    float shade = cloudCoverage(cuv + toSun, atmo.threshold, octaves);
    float3 light = atmo.ambient.rgb * 0.65 + atmo.sunlight.rgb * (0.35 + 1.35 * exp(-shade * 3.0));
    // Thin out toward the horizon (long grazing paths would read as a wall) and with distance.
    float alpha = cover * smoothstep(0.002, 0.06, ray.z) * (1.0 - smoothstep(8000.0, 18000.0, t)) * atmo.fade;
    return float4(light * atmo.skyDeck * alpha, alpha);         // premultiplied: src ONE, dst ONE_MINUS_SRC_ALPHA
}

[[vk::binding(0, 0)]]
Sampler2D<float4> depthTex;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0
{
    float depth = depthTex.Sample(TexCoord).r;
    if (depth <= 0.0) {
        // Sky pixels keep the HDRI sky already in the scene (src 0, dst x (1 - 0)), unless the cloud deck is on.
        return atmo.skyDeck > 0.0 ? skyCloudDeck(TexCoord) : float4(0.0);
    }
    float3 origin = unprojectAtmosphere(TexCoord, 1.0);
    float distance = length(unprojectAtmosphere(TexCoord, depth) - origin) * kmPerWorldUnit;
    float z = sqrt(clamp(distance / aerialRange, 0.0, 1.0)) * float(froxelSlices - 1);
    int plane = froxelSize.x * froxelSize.y;
    int slice = int(z);
    float4 a = sampleLut(froxelOffset + slice * plane, froxelSize, TexCoord);
    float4 b = sampleLut(froxelOffset + min(slice + 1, froxelSlices - 1) * plane, froxelSize, TexCoord);
    float4 air = lerp(a, b, frac(z));
    // atmo.fade: 1 by day, 0 at night. The aerial term has no skylight, so it must leave the dusk to the legacy haze.
    // Owner 12-10 "much too blue": Rayleigh in-scatter alone is B/R ~2-3 over water and distant ground (sea B/R 1.0 -> 1.6, far land 1.3 -> 2.0).
    // Keep its brightness, but take its hue from the mission's authored ambient (half desaturated): a neutral haze, not a clear-sky blue.
    const float3 lumaW = float3(0.299, 0.587, 0.114);
    float hazeLuma = dot(air.rgb, lumaW);
    float3 ambTint = atmo.ambient.rgb / max(dot(atmo.ambient.rgb, lumaW), 1e-4);
    float3 haze = hazeLuma * lerp(ambTint, float3(1.0), 0.5);
    return float4(haze * atmo.fade, (1.0 - air.a) * atmo.fade);
}

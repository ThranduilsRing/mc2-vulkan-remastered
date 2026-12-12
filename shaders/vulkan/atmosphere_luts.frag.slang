// Native Slang port of atmosphere_luts.frag -- interface preserved exactly (location 0 in/out,
// set 0 binding 0 depth sampler / binding 1 view UBO / binding 2 readonly LUT SSBO, push
// constants) -- see SLANG-CONVERT batch 06.
#include "include/atmosphere.slang"

[[vk::binding(0, 0)]]
Sampler2D<float4> depthTex;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0
{
    float depth = depthTex.Sample(TexCoord).r;
    if (depth <= 0.0) {
        return float4(0.0);   // sky pixels keep the HDRI sky already in the scene (src 0, dst x (1 - 0))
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

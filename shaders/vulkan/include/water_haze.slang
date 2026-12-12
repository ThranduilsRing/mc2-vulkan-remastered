#include "../terrain/fog_policy.slang"

float mc2RangeHazeAlpha(float d, float downSin, float hazeStart, float hazeFull, int profile, float fogMax,
                        int horizonClampOn, float horizonStartSin, float horizonEndSin)
{
    if (profile == 4) return 0.0;
    float r = (profile == 0)
        ? mc2FogSmooth(mc2FogRamp(d, mc2FogDistance(6000.0), mc2FogDistance(12000.0)))
        : mc2FogSmooth(mc2FogRamp(d, mc2FogDistance(hazeStart), mc2FogDistance(hazeFull)));
    r *= mc2FogRangeViewFactor(downSin);
    float hf = 1.0;
    if (profile == 0 && horizonClampOn != 0) hf = 1.0 - smoothstep(horizonStartSin, horizonEndSin, downSin);
    return clamp(r * fogMax * hf, 0.0, 1.0);
}
// Atmosphere layer (extinction + height fog + HG in-scatter) between two world points: (rgb, alpha).
float4 mc2AtmosphereLayerP(float4 atmoParams, float4 atmoSun, float4 atmoColor, float3 camPos, float3 surfPos)
{
    float3 rd = surfPos - camPos;
    float d = length(rd);
    if (atmoParams.x < 0.5 || d < 1.0) return float4(0.0);
    rd /= d;
    float k = atmoParams.z;
    float x = k * rd.z * d;
    float path = abs(x) < 1e-4 ? d : (1.0 - exp(-x)) / (k * rd.z);
    float camH = max(camPos.z - atmoColor.w, 0.0);
    float tau = atmoParams.y * exp(-min(k * camH, 30.0)) * path;
    float alpha = 1.0 - exp(-max(tau, 0.0));
    float3 scatter = atmoColor.rgb;
    if (atmoParams.x > 1.5) {
        float g = atmoParams.w;
        float c = dot(rd, atmoSun.xyz);
        float phase = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * c, 1e-3), 1.5);  // 1 = isotropic
        scatter += float3(1.0, 0.86, 0.64) * (atmoSun.w * phase * clamp(atmoSun.z * 2.0, 0.0, 1.0));
    }
    return float4(min(scatter, float3(1.2)), alpha);
}
// Haze of the reflected leg (water point -> hit point) of a ray the eye sees at distance d1 (eye->water), view ray
// downSin1. The post pass already hazed the d1 leg; the range term here is the exact remainder so that
// (1 - A1)(1 - A2) = 1 - A(d1 + d2) (no double count). The atmosphere is the segment's own extinction (tau is additive).
// Map-edge ramp / seal are not applied to the reflected leg. Returns (rgb, alpha) to mix the reflected colour toward.
float4 mc2ReflectionLegHaze(float3 fogColor, float fogMax, float hazeStart, float hazeFull, int profile,
                          int horizonClampOn, float horizonStartSin, float horizonEndSin,
                          float4 atmoParams, float4 atmoSun, float4 atmoColor,
                          float d1, float downSin1, float d2, float downSin2, float3 waterPos, float3 hitPos)
{
    float a1 = mc2RangeHazeAlpha(d1, downSin1, hazeStart, hazeFull, profile, fogMax, horizonClampOn, horizonStartSin, horizonEndSin);
    float aT = mc2RangeHazeAlpha(d1 + d2, downSin2, hazeStart, hazeFull, profile, fogMax, horizonClampOn, horizonStartSin, horizonEndSin);
    float range = aT > a1 ? clamp((aT - a1) / max(1.0 - a1, 1e-4), 0.0, 1.0) : 0.0;
    float4 atmo = mc2AtmosphereLayerP(atmoParams, atmoSun, atmoColor, waterPos, hitPos);
    float outA = range + atmo.a * (1.0 - range);
    float3 outC = outA > 1e-5 ? (fogColor * range + atmo.rgb * atmo.a * (1.0 - range)) / outA : fogColor;
    return float4(outC, outA);
}

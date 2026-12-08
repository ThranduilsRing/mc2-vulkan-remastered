#include "glsl_compat.slang"
#ifndef MC2_LIGHTING_VK_GLSL
#define MC2_LIGHTING_VK_GLSL
// Incident irradiance, before albedo/BRDF, emission and local lights. Callers
// supply material-specific normal/SH response and baked-art compensation.
// Live sun/SH already carry the mission scale; only prelit art needs nightScale.
float3 incidentLight(float3 ambient, float3 sun, float3 nightScale, float visibility)
{
    return (ambient + sun * visibility) * nightScale;
}

float computeNdotLBand(float3 N, float3 lightDir)
{
    float NdotL   = dot(N, lightDir);
    float diffuse = clamp(NdotL, 0.02, 1.0);
    return lerp(0.35, 1.20, diffuse);
}

#endif

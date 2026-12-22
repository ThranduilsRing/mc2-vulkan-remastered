// Native Slang port of atmosphere_luts.comp -- interface preserved exactly (8x8xN
// workgroup, set 0 binding 1 UBO / binding 2 writable LUT SSBO, push constants) --
// see SLANG-CONVERT batch 06.
#define MC2_ATMO_LUT_WRITE 1
#include "include/atmosphere.slang"
#include "include/cloud_field.slang"

void medium(float height, out float3 rayleigh, out float3 mie, out float3 extinction)
{
    height = max(0.0, height);
    rayleigh = float3(0.005802, 0.013558, 0.033100) * exp(-height / 8.0);
    mie = float3(0.003996) * atmo.sun.w * exp(-height / 1.2);
    float3 ozone = float3(0.000650, 0.001881, 0.000085) * max(0.0, 1.0 - abs(height - 25.0) / 15.0);
    extinction = rayleigh + mie * 1.11 + ozone;
}

float3 integrateTransmittance(float2 uv)
{
    float h = sqrt(atmosphereRadius * atmosphereRadius - planetRadius * planetRadius);
    float rho = uv.y * h;
    float r = sqrt(rho * rho + planetRadius * planetRadius);
    float d = lerp(atmosphereRadius - r, rho + h, uv.x);
    float mu = clamp((h * h - rho * rho - d * d) / (2.0 * r * d), -1.0, 1.0);
    float3 opticalDepth = float3(0.0);
    for (int i = 0; i < 24; ++i) {
        float t = (float(i) + 0.5) * d / 24.0;
        float height = sqrt(r * r + t * t + 2.0 * r * mu * t) - planetRadius;
        float3 rayleigh, mie, extinction;
        medium(height, rayleigh, mie, extinction);
        opticalDepth += extinction * (d / 24.0);
    }
    return exp(-opticalDepth);
}

// Analytic integration over each constant-density step. For the multi-scatter
// LUT use isotropic phase and accumulate the unit-input response separately.
float4 integrateAir(float3 origin, float3 ray, float3 sun, float distance, int steps,
                    bool isotropic, out float3 response)
{
    float c = dot(ray, sun);
    float rayPhase = isotropic ? 1.0 / (4.0 * pi) : 3.0 * (1.0 + c * c) / (16.0 * pi);
    const float g = 0.76;
    float miePhase = isotropic ? rayPhase : (1.0 - g * g) / (4.0 * pi * pow(1.0 + g * g - 2.0 * g * c, 1.5));
    float3 radiance = float3(0.0), throughput = float3(1.0);
    response = float3(0.0);
    for (int i = 0; i < steps; ++i) {
        float a = float(i) / float(steps), b = float(i + 1) / float(steps);
        float dt = (b * b - a * a) * distance;
        float3 p = origin + ray * (a * a * distance + dt * 0.5);
        float r = length(p), mu = dot(p, sun) / r;
        float3 rayleigh, mie, extinction;
        medium(r - planetRadius, rayleigh, mie, extinction);
        float3 stepT = exp(-extinction * dt);
        float3 integral = throughput * (1.0 - stepT) / max(extinction, float3(1e-8));
        float3 source = sunTransmittance(r, mu) * (rayleigh * rayPhase + mie * miePhase);
        if (isotropic) response += integral * (rayleigh + mie);
        else source += sampleLut(multiOffset, multiSize, float2(mu * 0.5 + 0.5, (r - planetRadius) / 100.0)).rgb * (rayleigh + mie);
        radiance += source * integral;
        throughput *= stepT;
    }
    return float4(radiance, dot(throughput, float3(0.2126, 0.7152, 0.0722)));
}

float3 integrateMultipleScattering(float2 uv)
{
    float r = planetRadius + uv.y * 100.0;
    float mu = uv.x * 2.0 - 1.0;
    float3 sun = float3(sqrt(max(0.0, 1.0 - mu * mu)), 0.0, mu);
    float3 light = float3(0.0), response = float3(0.0);
    for (int i = 0; i < 12; ++i) {
        float z = (float(i) + 0.5) / 6.0 - 1.0, azimuth = float(i) * 2.3999632;
        float3 ray = float3(float2(cos(azimuth), sin(azimuth)) * sqrt(1.0 - z * z), z);
        float3 sampleResponse;
        light += integrateAir(float3(0.0, 0.0, r), ray, sun, min(topDistance(r, z), groundDistance(r, z)),
                              12, true, sampleResponse).rgb;
        response += sampleResponse;
    }
    return light / max(float3(0.1), 12.0 - response);
}

float density(float3 p)
{
    float height = (p.z - cloudCenter) / cloudHalfHeight;
    if (abs(height) >= 1.0) return 0.0;
    float2 uv = p.xy * atmo.cloud.z + atmo.ambient.w * atmo.cloud.xy;
    float shape = cloudCoverage(uv, atmo.threshold, int(atmo.cloud.w));
    float erosion = 0.18 + 0.14 * snoise(uv * 4.5 + float2(height, -height) * 1.7);
    return max(0.0, shape - erosion) * (1.0 - height * height);
}

float4 integrateCloud(float3 origin, float3 ray, float airRadius)
{
    if (atmo.cloud.w < 1.0 || abs(ray.z) < 0.001) return float4(0.0, 0.0, 0.0, 1.0);
    float2 hit = (float2(cloudCenter - cloudHalfHeight, cloudCenter + cloudHalfHeight) - origin.z) / ray.z;
    float start = max(0.0, min(hit.x, hit.y)), end = min(18000.0, max(hit.x, hit.y));
    if (end <= start) return float4(0.0, 0.0, 0.0, 1.0);
    int steps = atmo.quality == 2 ? 16 : 8;
    float stepSize = (end - start) / float(steps);
    float3 light = float3(0.0);
    float throughput = 1.0;
    float3 sunLight = sunTransmittance(airRadius, atmo.sun.z) * atmo.sunlight.rgb;
    for (int i = 0; i < steps && throughput > 0.015; ++i) {
        float3 p = origin + ray * (start + (float(i) + 0.5) * stepSize);
        float mass = density(p);
        if (mass <= 0.0) continue;
        float t = exp(-mass * stepSize * 0.007);
        float shadow = density(p + atmo.sun.xyz * 85.0);
        if (atmo.quality == 2) shadow += density(p + atmo.sun.xyz * 170.0);
        float3 source = atmo.ambient.rgb * 0.65 + sunLight * (0.35 + 1.35 * exp(-shadow * 3.0));
        light += throughput * (1.0 - t) * source;
        throughput *= t;
    }
    float fade = 1.0 - smoothstep(8000.0, 18000.0, start);
    return float4(light * fade, lerp(1.0, throughput, fade));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 globalId : SV_DispatchThreadID)
{
    int2 id = int2(globalId.xy);
    int slice = int(globalId.z);
    int2 size = atmo.stage == 0 ? transSize : atmo.stage == 1 ? multiSize : atmo.stage == 2 ? skySize : froxelSize;
    if (any(id >= size)) return;
    float2 uv = (float2(id) + 0.5) / float2(size);
    int index = id.y * size.x + id.x;
    if (atmo.stage == 0) {
        lut[transOffset + index] = float4(integrateTransmittance(uv), 1.0);
        return;
    }
    if (atmo.stage == 1) {
        lut[multiOffset + index] = float4(integrateMultipleScattering(uv), 1.0);
        return;
    }
    float3 origin = unprojectAtmosphere(uv, 1.0);
    float3 ray = viewRay(uv, origin);
    float r = planetRadius + clamp((origin.z - atmo.sunlight.w) * kmPerWorldUnit, 0.025, 12.0);
    float3 response;
    if (atmo.stage == 2) {
        // Below the geometric horizon, extend tangent haze into the unmapped void.
        float3 skyRay = normalize(float3(ray.xy, max(ray.z, 0.001)));
        float3 clear = integrateAir(float3(0.0, 0.0, r), skyRay, atmo.sun.xyz, topDistance(r, skyRay.z),
                                    atmo.quality == 2 ? 28 : 16, false, response).rgb * atmo.sunlight.rgb * 9.0;
        float4 cloud = integrateCloud(origin, ray, r);
        lut[skyOffset + index] = float4(cloud.rgb + cloud.a * clear, cloud.a);
    } else {
        float z = float(slice) / float(froxelSlices - 1);
        // Scene depth is authoritative. Keep marching through a valley below the reference plane.
        float4 air = integrateAir(float3(0.0, 0.0, r), ray, atmo.sun.xyz, z * z * aerialRange,
                                  atmo.quality == 2 ? 8 : 5, false, response);
        lut[froxelOffset + slice * size.x * size.y + index] = float4(air.rgb * atmo.sunlight.rgb * 9.0, air.a);
    }
}

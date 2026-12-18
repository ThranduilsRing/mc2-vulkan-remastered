// Night fog composite. Extinction comes from the froxel grid (smooth: no lights in it); the coned lamps' in-scatter is
// integrated along this pixel's own ray, so the glow and the shafts have no froxel slice or column steps.
// Native Slang port of volumetric_fog.frag -- interface preserved exactly (location 0 in/out,
// set 0 bindings 0/5, set 1 terrain resources, set 0 froxel UBO) -- see SLANG-CONVERT batch 06.
#define TERRAIN_OBJECT_RECEIVER 1
#include "include/terrain_frame_vk_set1.slang"
#include "include/fog_froxel.slang"
#include "include/fog_medium.slang"
#include "include/beam_study07.slang"

[[vk::binding(0, 0)]]
Sampler2D<float4> depthTex;
[[vk::binding(5, 0)]]
Sampler3D<float4> scattering;

// Per 16x16-pixel tile: the CPU supplies the same conservative lamp mask as GLSL.
[[vk::binding(2, 0)]] StructuredBuffer<uint> tileMask;

static const int kShaftSamples = 12;
// Beam shape, tuned at mc2_05 night on the 2070 (searchlight site, lamp side view, owner bookmark 144534):
// the core keeps the receiver cone's peak (a flux gain clipped the shafts white), a Gaussian cross-section
// gives the shaft soft edges, and the length fade keeps the far end from pooling into a bright oval.
// Owner 12-05: the beam core was white-hot and the shaft too narrow. kBeamCore scales the core brightness, kBeamWiden
// the shaft's angular width, kBeamFalloff the Gaussian softness (lower = a softer, wider cone edge).
static const float kBeamFalloff = 1.6;
static const float kBeamCore = 0.4;
static const float kBeamWiden = 1.3;
static const float kBeamFade = 8.0;
// Searchlight lens radius (spotlight.ase L_SpotBattery octagon): the shaft is lens-wide at the lamp (owner 12-05).
static const float kLensRadius = 5.6;
// The per-pixel integral carries more of a mech lamp's light than the -1 froxel average did (1.65x at 144534):
// this keeps the mech-lamp glow at its -1 level.
static const float kMechLampScale = 0.45;
// Peak of the rolled-off shaft: luminance L maps to L / (1 + L / kShaftShoulder), so the sum can never pass kShaftShoulder.
static const float kShaftShoulder = 0.55;

#include "include/retain_bindings.slang"
// Preserve the raw descriptor layout. Fold away the reads before shipping.
float fogFragKeepUnused()
{
    if (!retainUnusedBindings()) return 1.0;
    float a = uEnv.sceneLight.x;
    float b = moverFrame.light.x;
    float c = moverShadowMap.Load(int3(0, 0, 0)).x;
    float d = u_colormap.Load(int3(0, 0, 0)).x;
    float e = u_cementArt.Load(int4(0, 0, 0, 0)).x;
    float f = float(uC_cementWordsF[0]);
    uint n1, s1, n2, s2;
    lightGridCells.GetDimensions(n1, s1);
    lightGridIndices.GetDimensions(n2, s2);
    return (a < a || b < b || c < c || d < d || e < e || f < f ||
            float(n1) < float(n1) || float(n2) < float(n2)) ? 0.0 : 1.0;
}

float froxelOpacity(float2 pixel, float t) {
    float slice = sqrt(clamp(t / float(volume.grid.w), 0.0, 1.0)) * float(volume.grid.z - 1);
    return scattering.SampleLevel(float3(pixel, slice + 0.5) / float3(volume.grid.xyz), 0.0).a;
}

// In-scatter of one coned lamp along origin + t * ray, t in [0, tMax]: sigma(t) * T(t) * profile * phase * shadow.
// Mech lamps (mover bit) keep the -1 two-lobe profile on the 0.42-narrowed receiver cone. Searchlights and building
// lamps light the air only in their drawn core (the receiver cone widens it for ground spill, cone_glow.cpp
// ConfigureBeamLight: outer = clamp(2 * core + 12, 25, 60) deg) with a Gaussian cross-section and a fall along the
// beam, so a beam reads as a shaft instead of a dim wide wash.
// volume.shaft.z == 1 (MODDING-11.1 toy prototype, the toy's --beam study07; the game never sets it): searchlights and
// building lamps take the glsl-studies 07 sweeping-searchlight beam instead (include/beam_study07.slang: two-lobe cone,
// softened inverse-square falloff, their billow medium drifting with volume.medium.w seconds, their g = 0.32).
float3 lampInScatter(PoolLight light, ShaftCone cone, float3 origin, float3 ray, float tMax, float2 pixel, float jitter) {
    uint packed = light.lightType;
    float reach = light.farDistance;
    float3 offset = origin - light.position;
    float b = dot(offset, ray);
    float disc = b * b - (dot(offset, offset) - reach * reach);
    if (disc <= 0.0) return float3(0.0);
    float lo = max(-b - sqrt(disc), 0.0);
    float hi = min(-b + sqrt(disc), tMax);
    if (hi <= lo) return float3(0.0);

    // The aim, the cone edge, the core angle and the lens-fill apex are the lamp's own constants: the CPU computes them once
    // per frame (vulkan_post_fog_native.cpp buildShaftCone). Lens fill: a truncated cone, lens-wide at the lamp and unchanged
    // at its reach. Its apex is virtual, lensBack behind the lamp; the lamp (reach sphere, shadow, range) stays at
    // light.position and nothing behind the lens plane lights.
    float3 aim = cone.aimEdge.xyz;
    bool mechLamp = (packed & 8u) != 0u;
    bool study07 = !mechLamp && volume.shaft.z == 1;
    float edge = cone.aimEdge.w;
    float coreAngle = cone.lens.x;
    float lensBack = cone.lens.y;
    float3 coneOffset = offset + aim * lensBack;
    // Clip the span to the forward cone: points inside satisfy a*t*t + 2*bq*t + c >= 0 in front of the apex.
    float edge2 = edge * edge;
    float axisOffset = dot(aim, coneOffset);
    float axisRay = dot(aim, ray);
    float planeOffset = dot(aim, offset);
    if (abs(axisRay) > 1e-6) {
        float apex = -planeOffset / axisRay;
        if (axisRay > 0.0) lo = max(lo, apex); else hi = min(hi, apex);
    } else if (planeOffset <= 0.0) return float3(0.0);
    float a = axisRay * axisRay - edge2;
    float bq = axisOffset * axisRay - edge2 * dot(coneOffset, ray);
    float c = axisOffset * axisOffset - edge2 * dot(coneOffset, coneOffset);
    if (abs(a) < 1e-6) {
        if (bq > 0.0) lo = max(lo, -0.5 * c / bq);
        else if (bq < 0.0) hi = min(hi, -0.5 * c / bq);
        else if (c < 0.0) return float3(0.0);
    } else {
        float discriminant = bq * bq - a * c;
        if (discriminant <= 0.0) {
            if (a < 0.0) return float3(0.0);
        } else {
            float root = sqrt(discriminant);
            float first = (-bq - root) / a;
            float second = (-bq + root) / a;
            if (a < 0.0) {
                lo = max(lo, second);
                hi = min(hi, first);
            } else if (axisRay > 0.0) {
                lo = max(lo, second);
            } else {
                hi = min(hi, first);
            }
        }
    }
    if (hi <= lo) return float3(0.0);

    float g = study07 ? BS7_G : volume.medium.y;
    float dt = (hi - lo) / float(kShaftSamples);
    float sum = 0.0;
    LpaShadowBasis shadowBasis = lpa_localShadowBasis(light.position, packed, reach);   // per light, not per sample
    for (int j = 0; j < kShaftSamples; ++j) {
        float t = lo + (float(j) + jitter) * dt;
        float3 world = origin + t * ray;
        float3 delta = offset + t * ray;
        float len = max(length(delta), 1e-3);
        float3 fromLamp = delta / len;
        float3 coneDelta = coneOffset + t * ray;
        float cosAxis = dot(aim, coneDelta / max(length(coneDelta), 1e-3));
        float range = len / reach;
        float profile;
        if (mechLamp) {
            float align = (cosAxis - edge) / (1.0 - edge);
            float coneProfile = 0.24 * smoothstep(0.0, 0.56, align) + 0.76 * smoothstep(0.69, 0.95, align);
            profile = kMechLampScale * coneProfile * (1.0 - smoothstep(0.65, 1.0, range)) / (1.0 + 12.0 * range * range);
        } else if (study07) {
            float across = lpa_acos01(cosAxis) / coreAngle;
            profile = kBeamCore * BS7_GAIN * bs7Cone(across) * bs7Falloff(range);
        } else {
            float across = lpa_acos01(cosAxis) / coreAngle;
            float coneProfile = exp(-kBeamFalloff * across * across) * (1.0 - smoothstep(1.6, 2.0, across));
            profile = kBeamCore * coneProfile * (1.0 - smoothstep(0.6, 1.0, range)) / (1.0 + kBeamFade * range * range);
        }
        if (profile <= 0.0) continue;
        // The heightmap density (four buffer reads) only where the beam profile is nonzero.
        float sigma = fogDensity(world);
        if (sigma <= 0.0) continue;
        if (study07) sigma *= bs7Density(world.x, world.y, world.z, volume.medium.w);
        // Broad forward scattering retains visible side-on light at gameplay angles.
        float phase = (1.0 - g * g) * pow(1.0 + g * g + 2.0 * g * dot(fromLamp, ray), -1.5);
        float transmittance = 1.0 - froxelOpacity(pixel, t);
        sum += sigma * transmittance * profile * phase * lpa_localShadowEval(shadowBasis, world);
    }
    return light.color * light.intensity * (sum * dt);
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord, float4 fragCoord : SV_Position) : SV_Target0
{
    float keep = fogFragKeepUnused();
    float2 ndc = TexCoord * 2.0 - 1.0;
    float depth = depthTex.Load(int3(int2(fragCoord.xy), 0)).r;
    float froxelRange = float(volume.grid.w);
    float3 origin = fogWorldAt(ndc, 1.0);
    float3 ray = normalize(fogWorldAt(ndc, 0.5) - origin);
    float distanceWu = froxelRange;
    if (depth > 0.0)
        distanceWu = min(distance(fogWorldAt(ndc, depth), origin), froxelRange);
    float2 pixel = clamp(TexCoord * float2(volume.grid.xy), float2(0.5), float2(volume.grid.xy) - 0.5);
    // Fixed screen-space offset of the shaft samples (interleaved gradient noise): shadow edges inside a beam
    // become fine grain instead of bands. Spatial only, the same every frame.
    float jitter = frac(52.9829189 * frac(dot(fragCoord.xy, float2(0.06711056, 0.00583715))));
    float3 inScatter = float3(0.0);
    uint2 tile = uint2(fragCoord.xy) >> 4;
    uint tileBits = tileMask[tile.y * uint(volume.shaft.y) + tile.x];
    while (tileBits != 0u) {
        int k = firstbitlow(tileBits);
        tileBits &= tileBits - 1u;
        uint i = volume.shaftLights[k >> 2][k & 3];
        if (int(i) >= uT.numPoolLights) continue;
        // Outside the lamp's projected cone: nothing of it reaches this pixel.
        float4 r = volume.cone[k].rect;
        if (ndc.x < r.x || ndc.y < r.y || ndc.x > r.z || ndc.y > r.w) continue;
        inScatter += lampInScatter(poolLights[i], volume.cone[k], origin, ray, distanceWu, pixel, jitter);
    }
    // Keep the existing night grade through the haze while compositing the lit shafts.
    // Soft shoulder on the integrated shaft: the near end of a lamp (a mech pool seen along its own beam) integrates the densest air
    // under the brightest profile and clips white; the shoulder is the identity for a dim shaft and rolls the peak off (owner 12-05).
    float3 shaft = inScatter * volume.medium.z * keep;
    shaft /= 1.0 + max(max(shaft.r, shaft.g), shaft.b) / kShaftShoulder;
    return float4(shaft, froxelOpacity(pixel, distanceWu) * 0.4);
}

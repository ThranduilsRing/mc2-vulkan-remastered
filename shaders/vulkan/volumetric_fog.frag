#version 450
#extension GL_GOOGLE_include_directive : require
#define PREC highp
#define TERRAIN_RESOURCE_SET 1
#define TERRAIN_OBJECT_RECEIVER 1
#include "include/terrain_frame_vk.glsl"
#include "include/fog_froxel.glsl"
#include "include/fog_medium.glsl"

// Night fog composite. Extinction comes from the froxel grid (smooth: no lights in it); the coned lamps' in-scatter is
// integrated along this pixel's own ray, so the glow and the shafts have no froxel slice or column steps.
layout(location = 0) in vec2 TexCoord;
layout(location = 0) out vec4 outFog;
layout(set = 0, binding = 0) uniform sampler2D depthTex;
layout(set = 0, binding = 5) uniform sampler3D scattering;

// Per 16x16-pixel tile: bit k set when lamp slot k's NDC rect can reach the tile (CPU conservative superset of the per-pixel
// rect test below, so the lamps a pixel integrates and their order are unchanged). shaft.y = tiles per row.
layout(set = 0, binding = 2, std430) readonly buffer ShaftTileMasks { uint tileMask[]; };

const int kShaftSamples = 12;
// Beam shape, tuned at mc2_05 night on the 2070 (searchlight site, lamp side view, owner bookmark 144534):
// the core keeps the receiver cone's peak (a flux gain clipped the shafts white), a Gaussian cross-section
// gives the shaft soft edges, and the length fade keeps the far end from pooling into a bright oval.
// Owner 12-05: the beam core was white-hot and the shaft too narrow. kBeamCore scales the core brightness, kBeamWiden
// the shaft's angular width, kBeamFalloff the Gaussian softness (lower = a softer, wider cone edge).
const float kBeamFalloff = 1.6;
const float kBeamCore = 0.4;
const float kBeamWiden = 1.3;
const float kBeamFade = 8.0;
// Searchlight lens radius (spotlight.ase L_SpotBattery octagon): the shaft is lens-wide at the lamp (owner 12-05).
const float kLensRadius = 5.6;
// The per-pixel integral carries more of a mech lamp's light than the -1 froxel average did (1.65x at 144534):
// this keeps the mech-lamp glow at its -1 level.
const float kMechLampScale = 0.45;
// Peak of the rolled-off shaft: luminance L maps to L / (1 + L / kShaftShoulder), so the sum can never pass kShaftShoulder.
const float kShaftShoulder = 0.55;

float froxelOpacity(vec2 pixel, float t) {
    float slice = sqrt(clamp(t / float(volume.grid.w), 0.0, 1.0)) * float(volume.grid.z - 1);
    return textureLod(scattering, vec3(pixel, slice + 0.5) / vec3(volume.grid.xyz), 0.0).a;
}

// In-scatter of one coned lamp along origin + t * ray, t in [0, tMax]: sigma(t) * T(t) * profile * phase * shadow.
// Mech lamps (mover bit) keep the -1 two-lobe profile on the 0.42-narrowed receiver cone. Searchlights and building
// lamps light the air only in their drawn core (the receiver cone widens it for ground spill, cone_glow.cpp
// ConfigureBeamLight: outer = clamp(2 * core + 12, 25, 60) deg) with a Gaussian cross-section and a fall along the
// beam, so a beam reads as a shaft instead of a dim wide wash.
vec3 lampInScatter(PoolLight light, ShaftCone cone, vec3 origin, vec3 ray, float tMax, vec2 pixel, float jitter) {
    uint packed = light.lightType;
    float reach = light.farDistance;
    vec3 offset = origin - light.position;
    float b = dot(offset, ray);
    float disc = b * b - (dot(offset, offset) - reach * reach);
    if (disc <= 0.0) return vec3(0.0);
    float lo = max(-b - sqrt(disc), 0.0);
    float hi = min(-b + sqrt(disc), tMax);
    if (hi <= lo) return vec3(0.0);

    // The aim, the cone edge, the core angle and the lens-fill apex are the lamp's own constants: the CPU computes them once
    // per frame (vulkan_post_fog_native.cpp buildShaftCone). Lens fill: a truncated cone, lens-wide at the lamp and unchanged
    // at its reach. Its apex is virtual, lensBack behind the lamp; the lamp (reach sphere, shadow, range) stays at
    // light.position and nothing behind the lens plane lights.
    vec3 aim = cone.aimEdge.xyz;
    bool mechLamp = (packed & 8u) != 0u;
    float edge = cone.aimEdge.w;
    float coreAngle = cone.lens.x;
    float lensBack = cone.lens.y;
    vec3 coneOffset = offset + aim * lensBack;
    // Clip the span to the forward cone: points inside satisfy a*t*t + 2*bq*t + c >= 0 in front of the apex.
    float edge2 = edge * edge;
    float axisOffset = dot(aim, coneOffset);
    float axisRay = dot(aim, ray);
    float planeOffset = dot(aim, offset);
    if (abs(axisRay) > 1e-6) {
        float apex = -planeOffset / axisRay;
        if (axisRay > 0.0) lo = max(lo, apex); else hi = min(hi, apex);
    } else if (planeOffset <= 0.0) return vec3(0.0);
    float a = axisRay * axisRay - edge2;
    float bq = axisOffset * axisRay - edge2 * dot(coneOffset, ray);
    float c = axisOffset * axisOffset - edge2 * dot(coneOffset, coneOffset);
    if (abs(a) < 1e-6) {
        if (bq > 0.0) lo = max(lo, -0.5 * c / bq);
        else if (bq < 0.0) hi = min(hi, -0.5 * c / bq);
        else if (c < 0.0) return vec3(0.0);
    } else {
        float discriminant = bq * bq - a * c;
        if (discriminant <= 0.0) {
            if (a < 0.0) return vec3(0.0);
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
    if (hi <= lo) return vec3(0.0);

    float g = volume.medium.y;
    float dt = (hi - lo) / float(kShaftSamples);
    float sum = 0.0;
    LpaShadowBasis shadowBasis = lpa_localShadowBasis(light.position, packed, reach);   // per light, not per sample
    for (int j = 0; j < kShaftSamples; ++j) {
        float t = lo + (float(j) + jitter) * dt;
        vec3 world = origin + t * ray;
        vec3 delta = offset + t * ray;
        float len = max(length(delta), 1e-3);
        vec3 fromLamp = delta / len;
        vec3 coneDelta = coneOffset + t * ray;
        float cosAxis = dot(aim, coneDelta / max(length(coneDelta), 1e-3));
        float range = len / reach;
        float profile;
        if (mechLamp) {
            float align = (cosAxis - edge) / (1.0 - edge);
            float cone = 0.24 * smoothstep(0.0, 0.56, align) + 0.76 * smoothstep(0.69, 0.95, align);
            profile = kMechLampScale * cone * (1.0 - smoothstep(0.65, 1.0, range)) / (1.0 + 12.0 * range * range);
        } else {
            float across = lpa_acos01(cosAxis) / coreAngle;
            float cone = exp(-kBeamFalloff * across * across) * (1.0 - smoothstep(1.6, 2.0, across));
            profile = kBeamCore * cone * (1.0 - smoothstep(0.6, 1.0, range)) / (1.0 + kBeamFade * range * range);
        }
        if (profile <= 0.0) continue;
        // The heightmap density (four buffer reads) only where the beam profile is nonzero.
        float sigma = fogDensity(world);
        if (sigma <= 0.0) continue;
        // Broad forward scattering retains visible side-on light at gameplay angles.
        float phase = (1.0 - g * g) * pow(1.0 + g * g + 2.0 * g * dot(fromLamp, ray), -1.5);
        float transmittance = 1.0 - froxelOpacity(pixel, t);
        sum += sigma * transmittance * profile * phase * lpa_localShadowEval(shadowBasis, world);
    }
    return light.color * light.intensity * (sum * dt);
}

void main() {
    vec2 ndc = TexCoord * 2.0 - 1.0;
    float depth = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r;
    float froxelRange = float(volume.grid.w);
    vec3 origin = fogWorldAt(ndc, 1.0);
    vec3 ray = normalize(fogWorldAt(ndc, 0.5) - origin);
    float distanceWu = froxelRange;
    if (depth > 0.0)
        distanceWu = min(distance(fogWorldAt(ndc, depth), origin), froxelRange);
    vec2 pixel = clamp(TexCoord * vec2(volume.grid.xy), vec2(0.5), vec2(volume.grid.xy) - 0.5);
    // Fixed screen-space offset of the shaft samples (interleaved gradient noise): shadow edges inside a beam
    // become fine grain instead of bands. Spatial only, the same every frame.
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec3 inScatter = vec3(0.0);
    uvec2 tile = uvec2(gl_FragCoord.xy) >> 4;
    uint tileBits = tileMask[tile.y * uint(volume.shaft.y) + tile.x];
    while (tileBits != 0u) {
        int k = findLSB(tileBits);
        tileBits &= tileBits - 1u;
        uint i = volume.shaftLights[k >> 2][k & 3];
        if (int(i) >= uT.numPoolLights) continue;
        // Outside the lamp's projected cone: nothing of it reaches this pixel.
        vec4 r = volume.cone[k].rect;
        if (ndc.x < r.x || ndc.y < r.y || ndc.x > r.z || ndc.y > r.w) continue;
        inScatter += lampInScatter(poolLights[i], volume.cone[k], origin, ray, distanceWu, pixel, jitter);
    }
    // Keep the existing night grade through the haze while compositing the lit shafts.
    // Soft shoulder on the integrated shaft: the near end of a lamp (a mech pool seen along its own beam) integrates the densest air
    // under the brightest profile and clipped white; the shoulder is the identity for a dim shaft and rolls the peak off (owner 12-05).
    vec3 shaft = inScatter * volume.medium.z;
    shaft /= 1.0 + max(max(shaft.r, shaft.g), shaft.b) / kShaftShoulder;
    outFog = vec4(shaft, froxelOpacity(pixel, distanceWu) * 0.4);
}

#version 450
#extension GL_GOOGLE_include_directive : require
#include "include/atmosphere.glsl"

layout(location = 0) in vec2 TexCoord;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform sampler2D depthTex;

void main()
{
    float depth = texture(depthTex, TexCoord).r;
    if (depth <= 0.0) {
        color = vec4(0.0);   // sky pixels keep the HDRI sky already in the scene (src 0, dst x (1 - 0))
        return;
    }
    vec3 origin = unprojectAtmosphere(TexCoord, 1.0);
    float distance = length(unprojectAtmosphere(TexCoord, depth) - origin) * kmPerWorldUnit;
    float z = sqrt(clamp(distance / aerialRange, 0.0, 1.0)) * float(froxelSlices - 1);
    int plane = froxelSize.x * froxelSize.y;
    int slice = int(z);
    vec4 a = sampleLut(froxelOffset + slice * plane, froxelSize, TexCoord);
    vec4 b = sampleLut(froxelOffset + min(slice + 1, froxelSlices - 1) * plane, froxelSize, TexCoord);
    vec4 air = mix(a, b, fract(z));
    // atmo.fade: 1 by day, 0 at night. The aerial term has no skylight, so it must leave the dusk to the legacy haze.
    // Owner 12-10 "much too blue": Rayleigh in-scatter alone is B/R ~2-3 over water and distant ground (sea B/R 1.0 -> 1.6, far land 1.3 -> 2.0).
    // Keep its brightness, but take its hue from the mission's authored ambient (half desaturated): a neutral haze, not a clear-sky blue.
    const vec3 lumaW = vec3(0.299, 0.587, 0.114);
    float hazeLuma = dot(air.rgb, lumaW);
    vec3 ambTint = atmo.ambient.rgb / max(dot(atmo.ambient.rgb, lumaW), 1e-4);
    vec3 haze = hazeLuma * mix(ambTint, vec3(1.0), 0.5);
    color = vec4(haze * atmo.fade, (1.0 - air.a) * atmo.fade);
}

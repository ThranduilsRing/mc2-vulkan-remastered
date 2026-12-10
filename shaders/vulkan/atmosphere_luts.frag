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
    color = vec4(air.rgb * atmo.fade, (1.0 - air.a) * atmo.fade);
}

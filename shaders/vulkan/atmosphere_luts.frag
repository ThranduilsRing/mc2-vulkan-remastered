#version 450
#extension GL_GOOGLE_include_directive : require
#include "include/atmosphere.glsl"

layout(location = 0) in vec2 TexCoord;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform sampler2D depthTex;

void main()
{
    float depth = texture(depthTex, TexCoord).r;
    vec3 origin = unprojectAtmosphere(TexCoord, 1.0);
    if (depth <= 0.0) {
        vec4 sky = sampleLut(skyOffset, skySize, TexCoord);
        vec3 ray = viewRay(TexCoord, origin);
        float disc = smoothstep(0.99992, 0.99997, dot(ray, atmo.sun.xyz));
        if (disc > 0.0 && ray.z > 0.0) {
            float r = planetRadius + clamp((origin.z - atmo.sunlight.w) * kmPerWorldUnit, 0.025, 12.0);
            sky.rgb += sky.a * disc * 12.0 * atmo.sunlight.rgb * sunTransmittance(r, ray.z);
        }
        color = vec4(sky.rgb, 1.0);
        return;
    }
    float distance = length(unprojectAtmosphere(TexCoord, depth) - origin) * kmPerWorldUnit;
    float z = sqrt(clamp(distance / aerialRange, 0.0, 1.0)) * float(froxelSlices - 1);
    int plane = froxelSize.x * froxelSize.y;
    int slice = int(z);
    vec4 a = sampleLut(froxelOffset + slice * plane, froxelSize, TexCoord);
    vec4 b = sampleLut(froxelOffset + min(slice + 1, froxelSlices - 1) * plane, froxelSize, TexCoord);
    vec4 air = mix(a, b, fract(z));
    color = vec4(air.rgb, 1.0 - air.a);
}

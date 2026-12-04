#version 450
#extension GL_GOOGLE_include_directive : require
#include "include/fog_froxel.glsl"

layout(location = 0) in vec2 TexCoord;
layout(location = 0) out vec4 outFog;
layout(set = 0, binding = 0) uniform sampler2D depthTex;
layout(set = 0, binding = 5) uniform sampler3D scattering;

void main() {
    vec2 ndc = TexCoord * 2.0 - 1.0;
    float depth = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r;
    float froxelRange = float(volume.grid.w);
    float distanceWu = froxelRange;
    if (depth > 0.0)
        distanceWu = distance(fogWorldAt(ndc, depth), fogWorldAt(ndc, 1.0));
    float slice = sqrt(clamp(distanceWu / froxelRange, 0.0, 1.0)) * float(volume.grid.z - 1);
    vec2 pixel = clamp(TexCoord * vec2(volume.grid.xy), vec2(0.5), vec2(volume.grid.xy) - 0.5);
    outFog = texture(scattering, vec3(pixel, slice + 0.5) / vec3(textureSize(scattering, 0)));
    // Keep the existing night grade through the haze while compositing the lit shafts.
    outFog.a *= 0.4;
}

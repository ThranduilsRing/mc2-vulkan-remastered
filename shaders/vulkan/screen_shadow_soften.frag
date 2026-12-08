// Screen-space distance softening of the sun/moon shadow on the ground (owner 12-08: "same as sun shadow and we will do a screen space distance
// softening pass"). The terrain shaders keep the shadow term they applied in GBuffer1.a (0.97 + 0.03 * term); this pass finds a shadow edge within
// a few pixels, measures how far the shadow runs toward the light from the edge (a long run = a distant occluder = a wide penumbra), blurs the term over
// that radius on the ground pixels of the same surface only (the depth test keeps it from bleeding across depth edges), and multiplies the light
// that changed into the scene colour. Spatial only: no history, no jitter.
#version 460
#extension GL_GOOGLE_include_directive : require
#include "include/mover_shadow.glsl"
layout(location=0) in vec2 TexCoord;
layout(location=0) out vec4 FragColor;
layout(set=0,binding=0) uniform sampler2D sceneDepthTex;
layout(set=0,binding=1) uniform sampler2D sceneNormalTex;
layout(std140,set=0,binding=3) uniform ScreenShadowParams {
    mat4 inverseViewProj;
    mat4 lightSpaceMatrix;
    int enableShadows;
    int enableDynamicShadows;
    float mechSoft;
    int debugMode;
    mat4 treeFreeLightMatrix;
    float terrainMaskTexel;
    mat4 viewProj;
    vec4 soften;     // y: the sun's share of an unshadowed pixel's light
} u;
const float kGroundMin = 0.9694;   // terrain GBuffer1.a = 0.97 + 0.03 * term; trees are 0.96875
const int kMarch = 10;
const float kStride = 3.0;         // pixels per march step
const float kMaxRadius = 6.0;      // pixels at 1080p
const float kRunToRadius = 0.15;   // blur radius per pixel of shadow run toward the light
const int kTaps = 12;
const float kEdge = 0.03;
vec2 gSize;
float termAt(ivec2 c) {
    float a = texelFetch(sceneNormalTex, c, 0).a;
    return a > kGroundMin ? clamp((a - 0.97) * (1.0 / 0.03), 0.0, 1.0) : -1.0;
}
vec3 worldAt(ivec2 c) {
    vec4 p = u.inverseViewProj * vec4((vec2(c) + 0.5) / gSize * 2.0 - 1.0, texelFetch(sceneDepthTex, c, 0).r, 1.0);
    return p.xyz / p.w;
}
void main() {
    gSize = vec2(textureSize(sceneDepthTex, 0));
    ivec2 c0 = ivec2(gl_FragCoord.xy);
    float s0 = termAt(c0);
    if (s0 < 0.0 || texelFetch(sceneDepthTex, c0, 0).r <= 0.0001) discard;
    float scale = gSize.y / 1080.0, rMax = kMaxRadius * scale;
    // A shadow edge within rMax: the darkest ground pixel of a ring, and the lit level beside it.
    ivec2 dark = c0; float darkT = s0, hi = s0;
    for (int i = 0; i < 8; ++i) {
        float a = 0.785398163 * float(i);
        ivec2 c = c0 + ivec2(round(vec2(cos(a), sin(a)) * rMax));
        float t = termAt(c);
        if (t < 0.0) continue;
        hi = max(hi, t);
        if (t < darkT) { darkT = t; dark = c; }
    }
    if (hi - darkT < kEdge) discard;
    // How far the shadow runs from there toward the light: the receiver-to-occluder distance, seen on screen.
    vec3 w0 = worldAt(c0);
    float pxW = length(worldAt(c0 + ivec2(1, 0)) - w0);
    vec4 q0 = u.viewProj * vec4(w0, 1.0), q1 = u.viewProj * vec4(w0 + moverFrame.sun.xyz * 64.0, 1.0);
    vec2 dir = (q1.xy / q1.w - q0.xy / q0.w) * 0.5 * gSize;
    dir = length(dir) > 1e-3 ? normalize(dir) : vec2(0.0, -1.0);
    int run = 0;
    for (int i = 1; i <= kMarch; ++i) {
        float t = termAt(dark + ivec2(round(dir * kStride * float(i))));
        if (t < 0.0 || t > hi - kEdge) break;   // the caster's own surface, or the light again past the shadow's start
        run = i;
    }
    float radius = min(rMax, kRunToRadius * kStride * float(run));
    if (radius < 0.75) discard;                 // at the caster's foot the shadow stays sharp
    float sum = s0, wsum = 1.0;
    for (int i = 0; i < kTaps; ++i) {
        float a = 2.39996323 * float(i);
        ivec2 c = c0 + ivec2(round(vec2(cos(a), sin(a)) * radius * sqrt((float(i) + 0.5) / float(kTaps))));
        float t = termAt(c);
        if (t < 0.0 || distance(worldAt(c), w0) > 3.0 * radius * pxW + 2.0) continue;
        sum += t; wsum += 1.0;
    }
    float f = u.soften.y, sSoft = sum / wsum;
    FragColor = vec4(vec3((1.0 - f + f * sSoft) / max(1.0 - f + f * s0, 1e-3)), 1.0);
}

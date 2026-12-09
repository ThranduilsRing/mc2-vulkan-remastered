// Screen-space distance softening of the sun/moon shadow term (owner 12-08: "same as sun shadow and we will do a screen space distance
// softening pass"). One pass over every receiver of that term:
//   ground (terrain, road overlays, decals): shade the shadow in-shader and keep the term in GBuffer1.a ((248 + 7 * term) / 255); this pass multiplies
//     the ratio of the softened term to the hard one into the scene colour.
//   objects (mechs, props, anything the screen shadow resolve covers): the resolve writes its term to objTermTex instead of multiplying it in, and this
//     pass applies the softened term.
// A shadow edge is softened by an amount that grows with how far the shadow runs from the caster toward the light (found by marching on screen along
// the sun direction): hard at the caster's foot, softer with distance, measured in screen pixels so it also shrinks with view depth. The blur only takes
// pixels of the same receiver kind within a world-space distance of the centre, so it does not bleed over a mech or a building standing in the shadow.
// Spatial only: no history; the taps are rotated per pixel by a fixed hash, so a frame is identical to the next.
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
    vec4 soften;
} u;
layout(set=1,binding=0) uniform sampler2D objTermTex;   // the resolve's term for the object receivers

const float kGroundMin = 247.5 / 255.0;   // ground GBuffer1.a = (248 + 7 * term) / 255; trees are 247 / 255
const int kRayN = 16;              // steps of the blocker march
const float kRayStepPx = 10.0;     // world step of the march, in pixel widths at the receiver (the same 160 px reach as 32 steps of 5)
const float kRayDepthEps = 0.012;  // relative depth margin that counts as a surface in front of the ray
const float kPenumbra = 0.14;      // penumbra width per unit of blocker distance (tan of the artistic light size)
const float kMinRadius = 3.0;      // pixels at 1080p: even the contact edge loses its stair-steps
const float kMaxRadius = 26.0;
const int kTaps = 20;
const float kEdge = 0.03;
const int kRing = 8;               // edge-search taps, on one ring
const float kRingAt = 0.7;         // that ring's radius, in blur radii
vec2 gSize;
// x: the shadow term, y: the receiver kind (0 none, 1 ground, 2 object)
vec2 termAt(ivec2 c) {
    c = clamp(c, ivec2(0), ivec2(gSize) - 1);
    float a = texelFetch(sceneNormalTex, c, 0).a;
    if (a > kGroundMin) return vec2(clamp((a * 255.0 - 248.0) * (1.0 / 7.0), 0.0, 1.0), 1.0);
    if (a <= 0.5 && texelFetch(sceneDepthTex, c, 0).r > 0.0001) return vec2(texelFetch(objTermTex, c, 0).r, 2.0);
    return vec2(0.0);
}
vec3 worldAt(ivec2 c) {
    vec4 p = u.inverseViewProj * vec4((vec2(c) + 0.5) / gSize * 2.0 - 1.0, texelFetch(sceneDepthTex, c, 0).r, 1.0);
    return p.xyz / p.w;
}
// The ground shades its whole lit colour by the term and the resolve multiplies the object colour by it, so the correction is the ratio of the softened term to the
// hard one. Half of it is written: the pipeline blends 2 * src * dst, so a ratio above 1 (lightening the shadow side of an edge) survives a normalized target.
void emit(bool obj, float s0, float s) {
    float m = obj ? s : clamp(s / max(s0, 1e-3), 0.0, 2.0);
    FragColor = vec4(vec3(0.5 * m), 1.0);
}
void main() {
    gSize = vec2(textureSize(sceneDepthTex, 0));
    ivec2 c0 = ivec2(gl_FragCoord.xy);
    if (texelFetch(sceneDepthTex, c0, 0).r <= 0.0001) discard;
    vec2 t0 = termAt(c0);
    if (t0.y < 0.5) discard;
    bool obj = t0.y > 1.5;
    float s0 = t0.x;
    float scale = gSize.y / 1080.0, rMax = kMaxRadius * scale;
    // A shadow edge within the blur's reach: the darkest same-kind pixel of one ring, and the lit level beside it.
    ivec2 dark = c0; float darkT = s0, hi = s0;
    for (int i = 0; i < kRing; ++i) {
        float a = 6.283185307 / float(kRing) * float(i) + 0.3926990817;
        ivec2 c = c0 + ivec2(round(vec2(cos(a), sin(a)) * (rMax * kRingAt)));
        vec2 t = termAt(c);
        if (t.y != t0.y) continue;
        hi = max(hi, t.x);
        if (t.x < darkT) { darkT = t.x; dark = c; }
    }
    if (hi - darkT < kEdge) {
        if (obj) emit(obj, s0, s0);
        else discard;
        return;
    }
    // The blocker distance: march the ray from the shadowed point toward the light through the depth buffer; the first surface in front of the ray is
    // the caster. Penumbra width grows with that distance (contact-hard, softer away from the caster), in screen pixels so it shrinks with view depth.
    vec3 wd = worldAt(dark);
    vec3 w0 = worldAt(c0);
    float pxW = length(worldAt(c0 + ivec2(1, 0)) - w0);
    float stepW = max(pxW, 1e-3) * kRayStepPx;
    float blockerW = stepW * float(kRayN) * 0.5;          // no caster seen on screen: one at a middling distance
    for (int i = 1; i <= kRayN; ++i) {
        vec3 p = wd + moverFrame.sun.xyz * (stepW * float(i));
        vec4 q = u.viewProj * vec4(p, 1.0);
        if (q.w <= 0.0) break;
        vec3 n = q.xyz / q.w;
        if (abs(n.x) > 1.0 || abs(n.y) > 1.0) break;
        float d = texelFetch(sceneDepthTex, ivec2((n.xy * 0.5 + 0.5) * gSize), 0).r;
        if (d > n.z * (1.0 + kRayDepthEps) + 1e-6) { blockerW = stepW * float(i); break; }   // reverse-Z: larger is nearer
    }
    float radius = clamp(kPenumbra * blockerW / max(pxW, 1e-3) / scale, kMinRadius, kMaxRadius) * scale;
    // Every pixel rotates the same tap pattern by its own angle (interleaved gradient noise, fixed per pixel, no history): a shared pattern would stack 48 shifted
    // copies of the shadow's texel stairs into nested contours, a rotated one turns them into fine grain.
    float rot = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    float sum = s0, wsum = 1.0;
    float reach = 2.5 * radius * pxW + 1.0;
    for (int i = 0; i < kTaps; ++i) {
        float a = rot + 2.39996323 * float(i);
        float d = radius * sqrt((float(i) + 0.5) / float(kTaps));
        ivec2 c = c0 + ivec2(round(vec2(cos(a), sin(a)) * d));
        vec2 t = termAt(c);
        if (t.y != t0.y || distance(worldAt(c), w0) > reach) continue;
        float w = exp(-2.0 * d * d / (radius * radius));
        sum += t.x * w; wsum += w;
    }
    emit(obj, s0, sum / wsum);
}

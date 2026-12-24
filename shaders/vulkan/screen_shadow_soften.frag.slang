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
#include "include/retain_bindings.slang"
#include "terrain/glsl_compat.slang"
#include "include/mover_shadow.slang"
[[vk::binding(0, 0)]] Sampler2D<float4> sceneDepthTex;
[[vk::binding(1, 0)]] Sampler2D<float4> sceneNormalTex;
struct ScreenShadowParams {
    row_major float4x4 inverseViewProj;
    row_major float4x4 lightSpaceMatrix;
    int enableShadows;
    int enableDynamicShadows;
    float mechSoft;
    int debugMode;
    row_major float4x4 treeFreeLightMatrix;
    float terrainMaskTexel;
    row_major float4x4 viewProj;
    float4 soften;
};
[[vk::binding(3, 0)]] ConstantBuffer<ScreenShadowParams> u;
[[vk::binding(0, 1)]] Sampler2D<float4> objTermTex;   // the resolve's term for the object receivers

static const float kGroundMin = 247.5 / 255.0;   // ground GBuffer1.a = (248 + 7 * term) / 255; trees are 247 / 255
static const int kRayN = 16;              // steps of the blocker march
static const float kRayStepPx = 10.0;     // world step of the march, in pixel widths at the receiver (the same 160 px reach as 32 steps of 5)
static const float kRayDepthEps = 0.012;  // relative depth margin that counts as a surface in front of the ray
static const float kPenumbra = 0.14;      // penumbra width per unit of blocker distance (tan of the artistic light size)
static const float kMinRadius = 3.0;      // pixels at 1080p: even the contact edge loses its stair-steps
static const float kMaxRadius = 26.0;
static const int kTaps = 20;
static const float kEdge = 0.03;
static const int kRing = 8;               // edge-search taps, on one ring
static const float kRingAt = 0.7;         // that ring's radius, in blur radii
static float2 gSize;
// x: the shadow term, y: the receiver kind (0 none, 1 ground, 2 object)
float2 termAt(int2 c) {
    c = clamp(c, int2(0), int2(gSize) - 1);
    float a = sceneNormalTex.Load(int3(c, 0)).a;
    if (a > kGroundMin) return float2(clamp((a * 255.0 - 248.0) * (1.0 / 7.0), 0.0, 1.0), 1.0);
    if (a <= 0.5 && sceneDepthTex.Load(int3(c, 0)).r > 0.0001) return float2(objTermTex.Load(int3(c, 0)).r, 2.0);
    return float2(0.0);
}
float3 worldAt(int2 c) {
    float4 p = mul(transpose(u.inverseViewProj), float4((float2(c) + 0.5) / gSize * 2.0 - 1.0, sceneDepthTex.Load(int3(c, 0)).r, 1.0));
    return p.xyz / p.w;
}
// The ground shades its whole lit colour by the term and the resolve multiplies the object colour by it, so the correction is the ratio of the softened term to the
// hard one. Half of it is written: the pipeline blends 2 * src * dst, so a ratio above 1 (lightening the shadow side of an edge) survives a normalized target.
float4 emit(bool obj, float s0, float s) {
    float m = obj ? s : clamp(s / max(s0, 1e-3), 0.0, 2.0);
    return float4(float3(0.5 * m), 1.0);
}
[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord, float4 fragCoord : SV_Position) : SV_Target0 {
    if (retainUnusedBindings()) return moverShadowMap.Sample(TexCoord);
    gSize = float2(texSize2D(sceneDepthTex));
    int2 c0 = int2(fragCoord.xy);
    if (sceneDepthTex.Load(int3(c0, 0)).r <= 0.0001) discard;
    float2 t0 = termAt(c0);
    if (t0.y < 0.5) discard;
    bool obj = t0.y > 1.5;
    float s0 = t0.x;
    float scale = gSize.y / 1080.0, rMax = kMaxRadius * scale;
    // A shadow edge within the blur's reach: the darkest same-kind pixel of one ring, and the lit level beside it.
    int2 dark = c0; float darkT = s0, hi = s0;
    for (int i = 0; i < kRing; ++i) {
        float a = 6.283185307 / float(kRing) * float(i) + 0.3926990817;
        int2 c = c0 + int2(round(float2(cos(a), sin(a)) * (rMax * kRingAt)));
        float2 t = termAt(c);
        if (t.y != t0.y) continue;
        hi = max(hi, t.x);
        if (t.x < darkT) { darkT = t.x; dark = c; }
    }
    if (hi - darkT < kEdge) {
        if (!obj) discard;
        return emit(obj, s0, s0);
    }
    // The blocker distance: march the ray from the shadowed point toward the light through the depth buffer; the first surface in front of the ray is
    // the caster. Penumbra width grows with that distance (contact-hard, softer away from the caster), in screen pixels so it shrinks with view depth.
    float3 wd = worldAt(dark);
    float3 w0 = worldAt(c0);
    float pxW = length(worldAt(c0 + int2(c0.x + 1 < int(gSize.x) ? 1 : -1, 0)) - w0);   // the last column looks left
    float stepW = max(pxW, 1e-3) * kRayStepPx;
    float blockerW = stepW * float(kRayN) * 0.5;          // no caster seen on screen: one at a middling distance
    for (int i = 1; i <= kRayN; ++i) {
        float3 p = wd + moverFrame.sun.xyz * (stepW * float(i));
        float4 q = mul(transpose(u.viewProj), float4(p, 1.0));
        if (q.w <= 0.0) break;
        float3 n = q.xyz / q.w;
        if (abs(n.x) > 1.0 || abs(n.y) > 1.0) break;
        float d = sceneDepthTex.Load(int3(int2((n.xy * 0.5 + 0.5) * gSize), 0)).r;
        if (d > n.z * (1.0 + kRayDepthEps) + 1e-6) { blockerW = stepW * float(i); break; }   // reverse-Z: larger is nearer
    }
    float radius = clamp(kPenumbra * blockerW / max(pxW, 1e-3) / scale, kMinRadius, kMaxRadius) * scale;
    // Every pixel rotates the same tap pattern by its own angle (interleaved gradient noise, fixed per pixel, no history): a shared pattern would stack 48 shifted
    // copies of the shadow's texel stairs into nested contours, a rotated one turns them into fine grain.
    float rot = 6.2831853 * frac(52.9829189 * frac(dot(fragCoord.xy, float2(0.06711056, 0.00583715))));
    float sum = s0, wsum = 1.0;
    float reach = 2.5 * radius * pxW + 1.0;
    for (int i = 0; i < kTaps; ++i) {
        float a = rot + 2.39996323 * float(i);
        float d = radius * sqrt((float(i) + 0.5) / float(kTaps));
        int2 c = c0 + int2(round(float2(cos(a), sin(a)) * d));
        float2 t = termAt(c);
        if (t.y != t0.y || distance(worldAt(c), w0) > reach) continue;
        float w = exp(-2.0 * d * d / (radius * radius));
        sum += t.x * w; wsum += w;
    }
    return emit(obj, s0, sum / wsum);
}

#include "glsl_compat.slang"
#ifndef MC2_LIGHT_POOL_ATTENUATION_HGLSL
#define MC2_LIGHT_POOL_ATTENUATION_HGLSL

// Shared object/terrain pool attenuation. nearD returns the scaled contact radius.
bool lpa_falloff(float3 delta, bool mover, float moverScale, int soft,
                 inout float nearD, float farD, float ooD,
                 out float len, out float falloff)
{
    if (mover && moverScale < 0.999) {
        float scale = max(moverScale, 0.05);
        farD *= scale; nearD *= scale; ooD /= scale;
    }
    float distance2 = dot(delta, delta);
    if (farD <= 0.0 || distance2 >= farD * farD) return false;
    len = sqrt(distance2);
    falloff = (len <= nearD) ? 1.0 : (farD - len) * ooD;
    if (soft != 0) {
        float t = clamp(falloff, 0.0, 1.0);
        falloff = t * t * (3.0 - 2.0 * t);
    }
    return true;
}

// LOCAL-LIGHTS-1: spot cone packed into the pool record's lightType by the producer
// (gos_terrain_lighting.cpp PackPoolLightType; lockstep):
//   bits 0-3   type (1 point, 2 spot, 3 terrain; 0 = skip)
//   bits 4-7   shadow tile + 1 (0 = unshadowed)
//   bits 8-15  octahedral aim u, bits 16-23 aim v (MC2 world frame)
//   bits 24-31 cos(outer half-angle) * 255; 0 = omni (no cone)
// Omni records keep the exact pre-cone value (type in the low bits only), so the
// equality tests of the vertex-lighting compute still see them; coned records fail
// those tests on purpose and light only through these per-fragment loops.

// LIGHTS-R3: the pool term's slow radial gradient quantised into concentric bands in the
// 8-bit scene target. A world-space triangular dither of +-1 LSB (two interleaved-gradient
// noise taps) breaks the bands; unlit fragments (no pool) are returned untouched.
float3 lpa_dither(float3 c, float3 worldPos)
{
    if (max(c.r, max(c.g, c.b)) <= 0.0) return c;
    const float3 k = float3(0.06711056, 0.00583715, 52.9829189);
    float2 key = floor(worldPos.xy * 4.0);
    float n1 = frac(k.z * frac(dot(key, k.xy)));
    float n2 = frac(k.z * frac(dot(key + float2(19.0, 47.0), k.xy)));
    return max(c + float3((n1 + n2 - 1.0) * (1.0 / 255.0)), float3(0.0));
}

float3 lpa_octDecode(float2 e)
{
    float3 v = float3(e, 1.0 - abs(e.x) - abs(e.y));
    if (v.z < 0.0) v.xy = (1.0 - abs(v.yx)) * float2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
    return normalize(v);
}
float3 lpa_spotAim(uint packed)
{
    return lpa_octDecode(float2(float((packed >> 8) & 255u), float((packed >> 16) & 255u)) * (2.0 / 255.0) - 1.0);
}
// The 8-bit octahedral aim above steps ~0.7 deg: a sweeping searchlight's shaft and pool then moved in visible jumps (owner 12-05).
// A coned record's otherwise unused mover-flag float (_plPad1) carries the rounding residual of both components, 10 bits each
// (gos_terrain_lighting.h PackAimResidual; lockstep): (u10 * 1024 + v10) / 2^22, always < 0.25 so it never reads as a mover.
// lpa_localShadow keeps the quantised aim: the atlas tiles are baked from it.
float3 lpa_spotAimFine(uint packed, float res)
{
    uint n = uint(res * 4194304.0 + 0.5);
    float2 r = float2(float(n >> 10), float(n & 1023u)) * (1.0 / 1023.0) - 0.5;
    float2 q = float2(float((packed >> 8) & 255u), float((packed >> 16) & 255u)) + r;
    return lpa_octDecode(q * (2.0 / 255.0) - 1.0);
}
// LOCAL-LIGHTS-3: attenuation of a coned light, replacing the omni pool ramp. Angular:
// measured in ANGLE (not cosine, whose flat top read as a disc with a thin blurred
// rim), a squared smooth roll-off from the axis to the outer half-angle. Distance:
// inverse-square with a smooth window to zero at farD, so the pool fades gradually
// from the lamp instead of ending at an edge. Omni lights keep `omniFalloff`.
// LIGHTS-R4: acos for x in [0,1] (Abramowitz-Stegun 4.4.45, |err| < 7e-5 rad): no transcendental per fragment
// and light. Negative cosines are behind the lamp and clamp to the outer edge, so [0,1] suffices.
float lpa_acos01(float x)
{
    x = clamp(x, 0.0, 1.0);
    return sqrt(1.0 - x) * (1.5707288 + x * (-0.2121144 + x * (0.0742610 - 0.0187293 * x)));
}
float lpa_spotCone(float3 delta, uint packed, float aimRes, float len, float farD, float omniFalloff)
{
    uint c = packed >> 24;
    if (c == 0u) return omniFalloff;
    float outer = lpa_acos01(float(c) * (1.0 / 255.0));
    float cd = dot(delta, lpa_spotAimFine(packed, aimRes)) / max(len, 1e-3);
    if (cd <= float(c) * (1.0 / 255.0) && outer >= 1e-3) return 0.0;   // outside the cone: t = 0 so angular = 0 (exact; skips the second acos)
    float t = clamp(1.0 - lpa_acos01(cd) / max(outer, 1e-3), 0.0, 1.0);
    float angular = t * t * (3.0 - 2.0 * t) * t;
    float d0 = 0.35 * farD;
    // A searchlight or building lamp lights surfaces only within kGroundReach of its drawn reach (owner 12-06: a hill hundreds of
    // wu away glowed in the beam's shape). The shaft keeps the full reach (volumetric_fog.frag); mech lamps keep their own tuned pool.
    const float kGroundReach = 0.65;
    float r = len / max(((packed & 8u) != 0u ? farD : farD * kGroundReach), 1e-3);
    float window = clamp(1.0 - r * r * r * r, 0.0, 1.0);
    float distance = window * window / (1.0 + (len / d0) * (len / d0));
    return angular * distance * 2.0;
}

// LOCAL-LIGHTS-2: shadow of a coned light that holds a tile of the local-light shadow atlas (bits 4-7 of lightType).
// The projection is rebuilt from the record exactly as GameOS/gameos/local_light_shadow.h lightMatrix() (lockstep).
// The includer defines MC2_LOCAL_SHADOW_ATLAS and declares `Sampler2D<float4> u_localShadowAtlas` (D16 depth, 4x2 tiles of 512^2);
// without it every light is unshadowed.
// The per-light half of the shadow lookup (light basis, cone, near plane, depth-linearisation terms): constant for every receiver point,
// so a caller that evaluates one light at many points builds it once (volumetric_fog.frag walks 12 samples per light per pixel).
struct LpaShadowBasis { float3 lightPos, f, r, u; float tanHalf, kNear, A, B; float2 tileOrigin; uint tile1; bool contact; };
LpaShadowBasis lpa_localShadowBasis(float3 lightPos, uint packed, float farD)
{
    LpaShadowBasis b;
    b.lightPos = lightPos;
    b.tile1 = (packed >> 4) & 15u;
    b.f = float3(0.0); b.r = float3(0.0); b.u = float3(0.0);
    b.tanHalf = 1.0; b.kNear = 0.0; b.A = 0.0; b.B = 0.0; b.tileOrigin = float2(0.0); b.contact = false;
#ifdef MC2_LOCAL_SHADOW_ATLAS
    if (b.tile1 == 0u) return b;
    b.f = lpa_spotAim(packed);
    float3 up = abs(b.f.z) < 0.95 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    b.r = normalize(cross(b.f, up));
    b.u = cross(b.r, b.f);
    float c = float(packed >> 24) * (1.0 / 255.0);
    b.tanHalf = sqrt(max(1.0 - c * c, 1e-6)) / max(c, 1e-3) * 1.05;
    // The near plane clips the lamp's own housing, or a night mech lamp's whole hull (local_light_shadow.h nearPlane).
    b.kNear = (packed & 4u) != 0u ? 30.0 : 12.0;
    uint t = b.tile1 - 1u;
    b.tileOrigin = float2(float(t % 4u), float(t / 4u));
    float F = max(farD, b.kNear + 1.0);
    b.A = F / (F - b.kNear); b.B = -F * b.kNear / (F - b.kNear);
    b.contact = (packed & 4u) != 0u;   // Night mech lamp (local_light_shadow.h kContactBit).
#endif
    return b;
}
float lpa_localShadowEval(LpaShadowBasis b, float3 wp)
{
#ifdef MC2_LOCAL_SHADOW_ATLAS
    if (b.tile1 == 0u) return 1.0;
    float3 d = wp - b.lightPos;
    float z = dot(d, b.f);
    if (z <= b.kNear) return 1.0;
    float2 ndc = float2(dot(d, b.r), dot(d, b.u)) / (z * b.tanHalf);
    if (abs(ndc.x) >= 1.0 || abs(ndc.y) >= 1.0) return 1.0;
    float2 tileUV = clamp(ndc * 0.5 + 0.5, float2(1.0 / 512.0), float2(1.0 - 1.0 / 512.0));
    float2 uv = (b.tileOrigin + tileUV) * float2(0.25, 0.5);
#ifdef MC2_OBJECT_TERRAIN_GRID
    // Object shading uses a red gather with no offset. Passing a zero offset to
    // slangc would add ImageGatherExtended to this pipeline.
    float4 g = u_localShadowAtlas.GatherRed(uv);
#elif defined(TERRAIN_COMPATIBILITY)
    float4 g = u_localShadowAtlas.Gather(uv);
#else
    float4 g = terrainGatherRed(u_localShadowAtlas, uv);
#endif
    float4 zs = b.B / min(g - b.A, float4(-1e-6));   // occluder distance along the aim; cleared 1.0 -> far
    // Receivers carry no normal here, and ground-hugging casters (pads, rubble, flat props) sit at the
    // receiving terrain's own depth at grazing angles: a generous distance-scaled bias keeps them from
    // shadowing the ground under them while props and trees (tens of units tall) still cast.
    float bias = 3.0 + 0.06 * z;
    float4 lit = step(float4(z - bias), zs);
    // A night mech lamp's shadow fades out once its occluder is far in front of the receiver (90..200 wu): distant silhouettes in
    // a 512 px tile spread over the whole cone show as stair-stepped blocks on the ground at 4K (owner 12-05). The old 35..85 wu
    // fade also erased the shadow a mech casts in a squadmate's beam (owner 12-18 OWNERFB-23).
    if (b.contact)
        lit = lerp(lit, float4(1.0), smoothstep(float4(90.0), float4(200.0), float4(z) - zs));
    float2 w = frac(uv * float2(2048.0, 1024.0) - 0.5);
    return lerp(lerp(lit.w, lit.z, w.x), lerp(lit.x, lit.y, w.x), w.y);
#else
    return 1.0;
#endif
}
float lpa_localShadow(float3 wp, float3 lightPos, uint packed, float farD)
{
    return lpa_localShadowEval(lpa_localShadowBasis(lightPos, packed, farD), wp);
}
// LOCAL-LIGHTS-RT: receivers built with ray-traced sun shadows also trace a lamp that holds no atlas tile (omni pole and
// building lamps, coned lamps past the atlas' nearest few). Defined in rt_sun_shadow.glsl; 1.0 when the player option is off.
#if defined(MC2_RT_SUN_SHADOWS) && !defined(MC2_RT_SUN_BAKE)
#define MC2_RT_POINT_SHADOWS 1
float lpa_rtLampVisibility(float3 wp, float3 lightPos, float len, uint packed);
#endif
// Shared incident local light: radial fade, spot cone and local visibility.
// Material response and mover/contact composition remain with the receiver.
bool lpa_evaluate(float3 wp, float3 lightPos, uint packed, float aimRes, bool mover,
                  float moverScale, int soft, inout float nearD,
                  float farD, float ooD, out float len, out float falloff)
{
    float3 delta = wp - lightPos;
    if (!lpa_falloff(delta, mover, moverScale, soft, nearD, farD, ooD, len, falloff)) return false;
    falloff = lpa_spotCone(delta, packed, aimRes, len, farD, falloff);
    if (falloff <= 0.0) return false;
    // A lamp is LIGHT (owner 12-05): what blocks it only removes this lamp's own added light, and only where that light is
    // visible. The occlusion fades out with the lamp's own falloff, so a weakly lit stretch of ground never shows a shadow
    // shape: no map-wide fans, and a blocked spot is never darker than its unlit night value (the pool is additive).
    // A blocked spot keeps (1 - kLampOcclusion) of the lamp: the occlusion reads as a soft dimming of the lit pool, never a dark wedge.
    // A night mech lamp (bit 2, local_light_shadow.h kContactBit) blocks 0.9: a mech in a squadmate's beam casts a readable shadow (OWNERFB-23).
    const float kLampOcclusion = (packed & 4u) != 0u ? 0.9 : 0.65;
    const float lit = smoothstep(0.03, 0.30, falloff) * kLampOcclusion;
    // lit is exactly 0 below falloff 0.03 and lerp(1, s, 0) is exactly 1: that fringe of every lamp skips the shadow lookup and the ray.
    if (lit > 0.0) falloff *= lerp(1.0, lpa_localShadow(wp, lightPos, packed, farD), lit);
#ifdef MC2_RT_POINT_SHADOWS
    // Only coned lamps (searchlights, towers) are traced: a small omni building lamp sits on its own prop, and a few rays through that geometry read as spokes of shadow on the yard (owner 12-06). A mover's own glow is never traced; a lamp under 1/255 is not worth a ray.
    if (lit > 0.0 && !mover && (packed >> 24) != 0u && ((packed >> 4) & 15u) == 0u && falloff > 0.004)
        falloff *= lerp(1.0, lpa_rtLampVisibility(wp, lightPos, len, packed), lit);
#endif
    return true;
}
#endif

// TERRAIN-STONES (MC2_TERRAIN_STONES): our own small stones. Their colour is the ground's colour at that spot (painted map,
// tint, night roll-off and mottle as terrain_tier1_baked.frag has them) under the stone's own grain; they are lit and
// shadowed by the ground's own functions. The second pass is their shadow and a thin contact on the ground.
#include "terrain/glsl_compat.slang"
// slang-allow-glsl: the RT variant includes include/rt_sun_shadow.glsl, as vfx_vegetation.frag does.
#ifdef MC2_RT_SUN_SHADOWS
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#endif
#include "terrain/terrain_frame.slang"
#ifdef MC2_RT_SUN_SHADOWS
#define MC2_TERRAIN_RT_TREE_RECEIVER 1
#define MC2_RT_RAY_CENSUS_PASS 0
#include "include/rt_sun_shadow.glsl"
#endif
#include "terrain/ground_lighting.slang"
#include "terrain/world_patch_noise.slang"

[[vk::binding(15, 0)]] Sampler2D<float4> u_materialWeights;   // grass, dirt, snow, hard surface

struct Varyings {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 wp;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] float4 local;        // xy: texture coordinate, z: height above the ground in wu, w: unused
    [[vk::location(3)]] nointerpolation float4 info;   // contact pass, seed, size, fade
    [[vk::location(4)]] nointerpolation float2 up;     // the ground normal xy
    [[vk::location(5)]] nointerpolation uint2 atlas;
    [[vk::location(6)]] nointerpolation float own;    // the set's share of its atlas's own colour
};
struct Out { [[vk::location(0)]] float4 color; [[vk::location(1)]] float4 gbuffer; };

// The atlas: one word a texel (colour 5-6-5, normal 6-6, occlusion 4), 1024 x 1024 with mips.
struct Texel { float3 colour; float2 slope; float ao; };
Texel stoneTexel(uint* words, uint base, int size, int2 at) {
    const int2 c = clamp(at, int2(0), int2(size - 1));
    const uint w = words[base + uint(c.y * size + c.x)];
    Texel t;
    t.colour = float3(float(w & 31u) / 31.0, float((w >> 5) & 63u) / 63.0, float((w >> 11) & 31u) / 31.0);
    t.slope = float2(float((w >> 16) & 63u), float((w >> 22) & 63u)) / 31.5 - 1.0;
    t.ao = float(w >> 28) / 15.0;
    return t;
}
Texel stoneSample(uint* words, float2 uv) {
    const float2 dx = ddx(uv) * 1024.0, dy = ddy(uv) * 1024.0;
    const uint level = uint(clamp(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8)) - 0.25, 0.0, 9.0));
    const int size = 1024 >> level;
    const uint base = (4194304u - (4194304u >> (2u * level))) / 3u;
    const float2 p = uv * float(size) - 0.5;
    const int2 i = int2(floor(p));
    const float2 f = p - floor(p);
    const Texel a = stoneTexel(words, base, size, i), b = stoneTexel(words, base, size, i + int2(1, 0));
    const Texel c = stoneTexel(words, base, size, i + int2(0, 1)), d = stoneTexel(words, base, size, i + int2(1, 1));
    Texel t;
    t.colour = lerp(lerp(a.colour, b.colour, f.x), lerp(c.colour, d.colour, f.x), f.y);
    t.slope = lerp(lerp(a.slope, b.slope, f.x), lerp(c.slope, d.slope, f.x), f.y);
    t.ao = lerp(lerp(a.ao, b.ao, f.x), lerp(c.ao, d.ao, f.x), f.y);
    return t;
}

static const float3 kLuma = float3(0.299, 0.587, 0.114);

// The colour the ground shows at this spot, on average. Own copy of the steps of terrain_tier1_baked.frag.
float3 groundColour(float3 wp, float3 G, float footprintWU) {
    const float2 uv = float2((wp.x - uT.atlasTopLeftX) * uT.atlasOneOverWorldUnits, (uT.atlasTopLeftY - wp.y) * uT.atlasOneOverWorldUnits);
    float3 base = uT.colormapReady != 0 ? u_colormap.SampleLevel(uv, 1.0).rgb : float3(0.42, 0.40, 0.28);
    const float4 m = u_materialWeights.SampleLevel(uv, 0.0);
    const float4 w = float4(max(1.0 - m.x - m.y - m.w, 0.0), m.x, m.y, m.w);
    const float3 tint = float3(uT.tintRockR, uT.tintRockG, uT.tintRockB) * w.x + float3(uT.tintGrassR, uT.tintGrassG, uT.tintGrassB) * w.y
                      + float3(uT.tintDirtR, uT.tintDirtG, uT.tintDirtB) * w.z + float3(uT.tintConcreteR, uT.tintConcreteG, uT.tintConcreteB) * w.w
                      + float3(uT.tintSnowR, uT.tintSnowG, uT.tintSnowB) * m.z;
    float lum = dot(base, kLuma);
    base = lerp(base, tint, lerp(lerp(0.18, 0.50, smoothstep(0.1, 0.6, lum)), 0.85, m.z) * uT.tintStrengthScale);
    if ((uT.groundRockLook & 33) != 0 && uEnv.sceneLight.x < 1.0) {
        const float night = saturate((1.0 - uEnv.sceneLight.x) / 0.45);
        const float gl = dot(base, kLuma);
        const bool gentle = (uT.groundRockLook & 32) != 0;
        const float knee = gentle ? 0.32 : 0.18;
        const float gc = gl > knee ? knee * pow(gl / knee, gentle ? 0.55 : 0.25) : gl;
        const float3 moonTint = float3(0.97, 1.0, 1.04);
        const float3 moon = lerp(base, float3(gl), 0.5) * (gc / max(gl, 1e-4)) * (moonTint / dot(moonTint, kLuma));
        base = lerp(base, moon, night);
    }
    if ((uT.groundRockLook & 192) != 0 && uEnv.sceneLight.x < 1.0)
        base *= lerp(1.0, (uT.groundRockLook & 128) != 0 ? 0.35 : 0.55, saturate((1.0 - uEnv.sceneLight.x) / 0.45));
    if (uT.groundMottleOn != 0 && uT.vegetationEnabled != 0) {
        float natural = saturate(m.x + m.y) * (1.0 - m.z) * smoothstep(0.80, 0.92, G.z);
        natural *= smoothstep(10.0, 45.0, wp.z - uT.shorelineWaterElev);   // the beach stays sand
        float3 mottle = worldPatchColor(worldPatchField(wp.xy, footprintWU), 0.0);
        lum = dot(base, kLuma);
        const float keep = lerp(1.0, 0.25, smoothstep(0.12, 0.26, lum));
        mottle *= lerp(1.0, clamp(lum / max(dot(mottle, kLuma), 1e-3), 0.3, 1.5), keep);
        base = lerp(base, mottle, natural * 0.9);
    }
    return base;
}

[shader("fragment")]
[earlydepthstencil]   // no discard and no depth written: covered pixels are never shaded
Out main(Varyings i) {
    Out o;
    const float footprintWU = wpnFootprint(i.wp.xy);
    if (i.info.x < 0.0) {   // on the ground beside the stone, multiplied onto it. local.x: 0 in the middle, 1 at the rim
        float shade;
        if (i.local.y < 0.5) shade = 1.0 - 0.30 * (1.0 - smoothstep(0.76, 1.0, i.local.x)) * i.info.w;   // the contact: thin, all round
        else {   // the shadow, as dark as the ground's own; where the ground lies in shade already it adds nothing
            const float dark = sunShadowFloor(0.4), there = uT.enableShadows != 0 ? terrainStaticShadow(i.wp) : 1.0;
            shade = lerp(1.0, min(dark / max(there, 1e-3), 1.0), (1.0 - smoothstep(0.80, 1.0, i.local.x)) * i.info.w);
        }
        o.color = float4(float3(shade), 1.0);
        o.gbuffer = float4(0.0);
        return o;
    }
    uint* words = (uint*)(uint64_t(i.atlas.x) | (uint64_t(i.atlas.y) << 32));
    const float2 uv = i.local.xy;
    const Texel t = stoneSample(words, uv);
    const float3 G = float3(i.up, sqrt(max(1.0 - dot(i.up, i.up), 0.04)));
    const float3 ground = groundColour(i.wp, G, footprintWU);
    const float groundLum = max(dot(ground, kLuma), 1e-3);
    // Its own grain (the atlas mean is 0.44), the ground's hue a little greyer, 15 to 30 % lighter than the ground so that it reads.
    const float grain = clamp(1.0 + (dot(t.colour, kLuma) / 0.44 - 1.0) * 1.35, 0.55, 1.35);
    const float tone = 1.18 + 0.22 * frac(i.info.y * 7.13);
    float3 albedo = lerp(ground, float3(groundLum), 0.30) * lerp(float3(1.0), t.colour / max(dot(t.colour, kLuma), 0.05), 0.20) * grain * tone;
    albedo *= min(1.0, groundLum * 1.35 / max(dot(albedo, kLuma), 1e-3));
    // A stone of few pixels has no contact disc: its own dark foot reaches higher instead.
    const float band = lerp(0.11, 0.09,smoothstep(9.0, 16.0, i.info.x));
    albedo = lerp(albedo, ground * 0.85, (1.0 - smoothstep(0.0, max(0.22, band * 1.3), i.local.z / i.info.z)) * 0.6);   // soil on the lowest part
    // A set with its own colour (made of another material than the ground): its atlas, dimmed at night as the ground is.
    if (i.own > 0.0) albedo = lerp(albedo, t.colour * min(1.0, 0.55 + 0.45 * uEnv.sceneLight.x), i.own);

    // Normal map in the frame of the texture coordinates (from the screen derivatives: the meshes carry no tangents).
    float3 N = normalize(i.normal);
    const float3 p1 = ddx(i.wp), p2 = ddy(i.wp);
    const float2 u1 = ddx(uv), u2 = ddy(uv);
    const float3 r1 = cross(p2, N), r2 = cross(N, p1);
    const float3 T = r1 * u1.x + r2 * u2.x, B = r1 * u1.y + r2 * u2.y;
    const float det = max(dot(T, T), dot(B, B));
    if (det > 1e-12) N = normalize(N * sqrt(max(1.0 - dot(t.slope, t.slope), 0.1)) + (T * t.slope.x - B * t.slope.y) / sqrt(det));
    const float3 L = uEnv.sunDirLive.xyz;
    const float normalLight = clamp(max(dot(N, L), 0.0) / max(dot(G, L), 0.35) * 0.82 + 0.30, 0.48, 1.18);
    // The contact: the lowest third of what stands above the ground darkens towards the soil.
    const float contact = lerp(0.72, 1.0, smoothstep(0.0, max(band * i.info.z, 0.05), i.local.z));
    albedo *= lerp(1.0, saturate(t.ao * 1.25), 0.5) * contact;   // the baked occlusion's open parts stay at full

    float shadow = 1.0;
    if (uT.enableShadows != 0) {
        const float staticS0 = terrainStaticShadow(i.wp), dynS = terrainDynamicShadow(i.wp, G);
        float staticS = staticS0;
#ifdef MC2_RT_SUN_SHADOWS
        staticS = rtSunTerrainTreeShadow(i.wp, G, staticS, 1.0);
        if (i.wp.z >= uT.shorelineWaterElev)
            // A stone of up to 24 pixels takes one hard ray a kind; only a larger one pays for the soft edge.
            staticS = min(staticS, i.info.x > 24.0
                ? rtSunShadowFactorCeil(i.wp, G, moverFrame.sun.xyz, false, min(staticS, dynS))
                : rtSunShadowFactorCeilMover(i.wp, G, G, 1.0, moverFrame.sun.xyz, false, min(staticS, dynS), true, true));
#endif
        shadow = min(staticS, dynS);
    }
    const float3 lit = shadeGround(albedo, N, normalLight, shadow, 0.0, i.wp, G, false, 0.0);
    o.color = float4(lit, 1.0);    o.gbuffer = float4(N * 0.5 + 0.5, (248.0 + 7.0 * shadow) / 255.0);   // terrain's own receiver class
    return o;
}

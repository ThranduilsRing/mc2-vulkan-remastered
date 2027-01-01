// VALLEY-FOG (ground-fog-4) -- low-lying fog banks filling the low ground of a mission.
//
// The fog is a slab under top(x,y) = fogFloor(x,y) + thickness. The fog floor is the regional low ground baked from the
// height field (TerrainFieldStore::fogFloor), so basins and rivers fill while ridges and tree tops above the top stand clear.
// One fullscreen pass before the edge fog: no raymarch, no history, no fog-of-war cut.
//   per pixel: 10 (Low: 6) fixed samples of the density between the slab entry and the visible surface give the optical depth
//   tau, alpha = 1 - exp(-tau); a noise relief on the top is lit by the live sun and ambient for rolling sunlit tops.
//   set=0,binding=0  depthTex         -> shared scene depth (reverse-Z, 0 = sky)
//   set=0,binding=1  ValleyFogParams  -> std140 UBO (tools/check_ubo_layout.py postfog_valley)
//   set=0,binding=2  FogFloorBuf      -> the fog floor, mapSide^2 floats in the height field layout
//   set=0,binding=3  staticMask      -> the terrain's baked static ground-shadow mask (binding 17 of the ground set)
//   set=1            mc2veg::GroundLighting: uT (halfMap, mapSide, static light matrix) and uEnv (live sun and ambient)
// Output is straight alpha; the pipeline blends SRC_ALPHA / ONE_MINUS_SRC_ALPHA.
#include "include/retain_bindings.slang"
#include "include/terrain_frame_vk_set1.slang"
#include "include/noise2d_vk.slang"
#ifdef MC2_RT_SUN_SHADOWS
#define MC2_SUN_TLAS_SET 2
#include "include/rt_sun_shadow.slang"
#endif


[[vk::binding(0, 0)]] Sampler2D<float4> depthTex;
[[vk::binding(2, 0)]] StructuredBuffer<float> fogFloor;
[[vk::binding(3, 0)]] Sampler2D<float4> staticMask;
struct ValleyFogParams {
    row_major float4x4  invViewProj;   // off 0
    float4  eye;           // off 64  xyz the camera, w the highest fog floor on the map
    float4  layer;         // off 80  x thickness, y sigma (per wu), z coverage threshold, w noise scale (wu)
    float4  shape;         // off 96  x top relief (wu), y soft top (wu), z time (s), w quality (1 low, 2 high)
    float4  fogColor;      // off 112 rgb, the colour of a sunlit top
    float4  sunTint;       // off 128 rgb multiplier of the sun term, w static-shadow strength
};
[[vk::binding(1, 0)]] ConstantBuffer<ValleyFogParams> fog;

// Bilinear fog floor at world xy, indexed like the terrain heights: grid = (x + halfMap, halfMap - y) / 128.
float fogFloorAt(float2 xy) {
    int ms = uT.mapSide;
    float2 g = clamp(float2(xy.x + uT.halfMap, uT.halfMap - xy.y) / 128.0, float2(0.0), float2(ms - 1));
    int2 c = int2(g), d = min(c + 1, int2(ms - 1));
    float2 f = g - float2(c);
    return lerp(lerp(fogFloor[c.y * ms + c.x], fogFloor[c.y * ms + d.x], f.x),
               lerp(fogFloor[d.y * ms + c.x], fogFloor[d.y * ms + d.x], f.x), f.y);
}

// 1 inside a bank, 0 in a gap. fbm (std about 0.16) is widened so the +-0.08 band around the threshold is a defined edge.
float bankCoverage(float2 xy) {
    float n = 0.5 + 1.8 * fbm(xy / fog.layer.w + float2(0.85, 0.53) * (0.02 * fog.shape.z), 5);
    return smoothstep(fog.layer.z - 0.30, fog.layer.z + 0.30, n);   // wide band: banks thin out gradually, no blob outline
}

// Extinction per wu at p: peaks at the valley floor, falls off exponentially with height above it (scale height 35% of the
// layer), ramps to zero over softTop under the layer top. Coverage thins the banks, it never gates them off.
float valleyDensity(float3 p) {
    float top = fog.layer.x;
    // Above the highest floor plus the layer the density is exactly 0 (the bilinear floor never exceeds eye.w): skip the floor reads.
    if (p.z > fog.eye.w + top) return 0.0;
    float h = p.z - fogFloorAt(p.xy);
    float under = smoothstep(0.0, fog.shape.y, top - h);
    if (under <= 0.0) return 0.0;
    return fog.layer.y * under * exp(-max(h, 0.0) / (0.35 * top)) * (0.25 + 0.75 * bankCoverage(p.xy));
}

// The lit surface of a bank: the top plus a rolling relief at half the coverage scale.
float fogTopAt(float2 xy) {
    return fogFloorAt(xy) + fog.shape.x * fbm(xy / (fog.layer.w * 0.5), 3);
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0 {
    // Retain the unused terrain slots shared with the other receivers.
    if (retainUnusedBindings()) {
        uint count, stride;
        poolLights.GetDimensions(count, stride);
        float keep = float(count) + moverFrame.light.x + moverShadowMap.Load(int3(0)).x
            + u_colormap.Load(int3(0)).x + u_cementArt.Load(int4(0)).x + u_localShadowAtlas.Load(int3(0)).x
            + uC_cementWordsF[0] + lightGridCells[0].x + lightGridIndices[0];
#ifdef MC2_RT_SUN_SHADOWS
        keep += staticMask.Load(int3(0)).x + terrainSun[0];
#endif
        return float4(keep);
    }
    float rawDepth = depthTex.Sample(TexCoord).r;
    // The pass alpha-blends over the scene color: zero alpha is the identity, so such a pixel is left unwritten.
    if (rawDepth <= 0.0 || fog.layer.x <= 0.0) discard;
    float2 ndc = TexCoord * 2.0 - 1.0;
    float4 nearPoint = mul(transpose(fog.invViewProj), float4(ndc, 1.0, 1.0));
    float3 eye = nearPoint.xyz / nearPoint.w;
    float4 hit = mul(transpose(fog.invViewProj), float4(ndc, rawDepth, 1.0));
    float3 surface = hit.xyz / hit.w;
    // A straight ray whose both ends are above the highest fog top never enters the layer: ridges, tree tops, tall units.
    float maxTop = fog.eye.w + fog.layer.x + fog.shape.x;
    if (min(eye.z, surface.z) > maxTop) discard;
    float3 ray = surface - eye;
    float span = length(ray);
    ray /= span;
    // Slab entry (wu from the camera): the camera itself, or where the ray crosses the highest fog top.
    float start = eye.z > maxTop ? (maxTop - eye.z) / ray.z : 0.0;
    int samples = fog.shape.w < 1.5 ? 6 : 10;
    float ds = (span - start) / float(samples);
    float tau = 0.0, wsum = 0.0;
    float3 litSum = float3(0.0);   // density-weighted position of the fog the pixel sees: where it is lit and shadowed
    // Midpoints keep neighboring rays coherent in both density and lighting.
    for (int i = 0; i < samples; ++i) {
        float3 p = eye + ray * (start + (float(i) + 0.5) * ds);
        float rho = valleyDensity(p);
        float w = rho * ds * exp(-tau);
        litSum += p * w;
        wsum += w;
        tau += rho * ds;
    }
    float3 lit = wsum > 0.0 ? litSum / wsum : eye + ray * start;
    // Mist is thin: the scene always shows through (cap 0.8), reached smoothly.
    float alpha = 0.8 * (1.0 - exp(-tau));
    if (alpha < 1e-3) discard;

    // Sun on the top: forward differences of the relief 64 wu apart give the normal; slopes away from the sun sit in shade.
    const float stepWu = 64.0;
    float h0 = fogTopAt(lit.xy);
    float3 normal = normalize(float3(h0 - fogTopAt(lit.xy + float2(stepWu, 0.0)), h0 - fogTopAt(lit.xy + float2(0.0, stepWu)), stepWu));
    float3 sunDir = uEnv.sunLiveDir.xyz;
    float ndl = dot(sunDir, sunDir) > 1e-6 ? max(dot(normal, normalize(sunDir)), 0.0) : 0.0;
    float3 amb = uEnv.ambLive.rgb;
    float3 light = amb + uEnv.sunLive.rgb * fog.sunTint.rgb * (0.25 + 0.55 * ndl);
    // A ground mask has already projected the casters onto the terrain. Query the
    // live sun at the actual fog height so its shadow cannot repeat above the caster.
#ifdef MC2_RT_SUN_SHADOWS
    if (uT.enableShadows != 0 && moverFrame.sun.z > 0.0 && fog.sunTint.w > 0.0) {
        SunRing ring = rtSunRing(lit, float3(0.0), moverFrame.sun.xyz, rtSunCellRotation(lit), moverFrame.sun.w);
        float shadow = rtSunVisibilityRing(ring, 0.0, 1.0);
        shadow = min(shadow, rtSunMoverHardVisibility(ring));
        shadow = min(shadow, rtSunTreeVisibility(lit, ring.L, 512.0));
        light = amb + (light - amb) * lerp(1.0, shadow, fog.sunTint.w);
    }
#else
    if (fog.sunTint.w > 0.0 && texSize2D(staticMask).x > 1) {
        float2 uv = float2(lit.x + uT.halfMap, uT.halfMap - lit.y) / (128.0 * float(max(uT.mapSide - 1, 1)));
        if (all(uv >= float2(0.0)) && all(uv <= float2(1.0))) {
            float shadow = staticMask.Sample(uv).r;
            light = amb + (light - amb) * lerp(1.0, shadow, fog.sunTint.w);
        }
    }
#endif
    // A sunlit top is fogColor itself (brighter and bluer than the ground) while the scene light is at least 1; dimmer scenes
    // dim the fog with them. Clamped to the atmosphere layer's HDR white (fog_policy.hglsl atmosphereLayer).
    light *= lerp(0.72, 1.0, clamp((lit.z - fogFloorAt(lit.xy)) / max(fog.layer.x, 1.0), 0.0, 1.0));
    float white = max(max(light.r, light.g), max(light.b, 1.0));
    return float4(min(fog.fogColor.rgb * light / white * 0.9, float3(1.0)), alpha);
}

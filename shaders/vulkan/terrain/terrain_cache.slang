// TERRAIN-CACHE-PROTO: the world-space terrain material cache (camera-centred toroidal clipmap).
// The terrain fragment shader itself bakes it (kTerrainCache 2) and samples it (1, or 3 with a level tint), so the two cannot drift.
// Albedo target: rgb = base colour after the whole material composite; a = 0.5 + 0.5*concrete - 0.5*sand.
// Detail target: rg = detail-normal xy * 0.5 / kCacheSlopeRange + 0.5; b = material AO, not yet faded by distance; a = asphalt flag
// (concrete detail layer and road relief).
#ifdef TERRAIN_LIVE_ONLY
static const int kTerrainCache = 0;
static const int kGroundSkipDetail = 0;
#else
[[vk::constant_id(35)]] const int kTerrainCache = 0;   // 0 live, 1 sample, 2 bake, 3 sample + level tint
[[vk::constant_id(39)]] const int kGroundSkipDetail = 0;   // MC2_GROUND_SKIP_DETAIL: leave out the stored detail read where live detail fully replaces it
#endif
static const float kCacheSlopeRange = 2.0;   // the layer sum can pass 1 at its peaks

struct TerrainCacheInfo {
    float4 level[3];   // x: texel wu; y: 1 / (window wu); z: cross-fade width wu; w: near detail mode (level 0 entry; MC2_TERRAIN_CACHE_DETAIL)
    float4 rect[3];    // resident world rectangle min.xy, max.xy (min > max: level not usable)
};
[[vk::binding(27, 0)]] ConstantBuffer<TerrainCacheInfo> uCache;
[[vk::binding(28, 0)]] Sampler2DArray<float4> u_cacheAlbedo;
[[vk::binding(29, 0)]] Sampler2DArray<float4> u_cacheDetail;

struct TerrainCacheSample {
    float4 albedo;
    float4 detail;
    float3 weight;   // share of each level (debug tint)
};

// Finest resident level first; the next one fills what is left across the edge band. The last level covers the whole map.
TerrainCacheSample terrainCacheSample(float2 wp, float2 wpDx, float2 wpDy) {
    TerrainCacheSample r;
    r.albedo = float4(0.0);
    r.detail = float4(0.0);
    r.weight = float3(0.0);
    float left = 1.0;
    for (int i = 0; i < 3 && left > 0.0; ++i) {
        float w = left;
        if (i < 2) {
            const float4 rc = uCache.rect[i];
            const float2 inside = min(wp - rc.xy, rc.zw - wp);
            w = left * saturate(min(inside.x, inside.y) / uCache.level[i].z);
        }
        if (w <= 0.0) continue;
        const float s = uCache.level[i].y;
        const float3 uv = float3(float2(wp.x, -wp.y) * s, float(i));
        const float2 dx = float2(wpDx.x, -wpDx.y) * s, dy = float2(wpDy.x, -wpDy.y) * s;
        r.albedo += w * u_cacheAlbedo.SampleGrad(uv, dx, dy);
        r.detail += w * u_cacheDetail.SampleGrad(uv, dx, dy);
        r.weight[i] = w;
        left -= w;
    }
    return r;
}

// MC2_GROUND_SKIP_DETAIL: read the stored colour or the stored detail alone, with the same weights and footprints.
TerrainCacheSample terrainCacheSamplePart(float2 wp, float2 wpDx, float2 wpDy, bool detail) {
    TerrainCacheSample r = (TerrainCacheSample)0;
    float left = 1.0;
    for (int i = 0; i < 3 && left > 0.0; ++i) {
        float w = left;
        if (i < 2) {
            const float4 rc = uCache.rect[i];
            const float2 inside = min(wp - rc.xy, rc.zw - wp);
            w = left * saturate(min(inside.x, inside.y) / uCache.level[i].z);
        }
        if (w <= 0.0) continue;
        const float s = uCache.level[i].y;
        const float3 uv = float3(float2(wp.x, -wp.y) * s, float(i));
        const float2 dx = float2(wpDx.x, -wpDx.y) * s, dy = float2(wpDy.x, -wpDy.y) * s;
        if (detail) r.detail += w * u_cacheDetail.SampleGrad(uv, dx, dy);
        else { r.albedo += w * u_cacheAlbedo.SampleGrad(uv, dx, dy); r.weight[i] = w; }
        left -= w;
    }
    return r;
}

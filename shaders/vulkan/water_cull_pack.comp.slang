// water_cull_pack.comp.slang -- native Vulkan port of shaders/gpu_driven_water.comp, full-recipe mode (step 3.4P).
//
// One invocation per world-indexed water recipe. Applies the water-eligibility predicate (terrain.cpp narrow-walk
// mirror), projects the four corners through the GL clip matrix, runs the per-triangle depth-admission gate and
// packs a WaterThinRecord (lightRGB / fogRGB straight from the terrain-lighting buffer; the water pass reads only the fog byte).
// The visible count lands in header[0] (atomic); water_draw_args.comp.slang turns it into the indirect draw.
//
// Set 0:
//   b0  StructuredBuffer<WaterRecipe>              mission-static recipes (64 B)
//   b1  StructuredBuffer<GpuTerrainLightingOutput> per-vertex lighting, indexed by absolute vertex number
//   b2  RWStructuredBuffer<WaterThinRecord>        packed output (48 B)
//   b3  ConstantBuffer<WaterCullParams>
//   b4  RWStructuredBuffer<uint>                   header; [0] = visibleCount (coastal count when the offshore split is on), [1] = offshore count
//   b5  StructuredBuffer<float>                    shoreSurface (the vertex shader's shoreBed grid); read only when P.shore.y > 0
// Struct layouts are LOCKSTEP with gos_terrain_water_stream.h (WaterRecipe 64 B, WaterThinRecord 48 B) and
// gos_terrain_lighting.h (GpuTerrainLightingOutput 8 B).

struct WaterRecipe {
    float v0x; float v0y;
    float v1x; float v1y;
    float v2x; float v2y;
    float v3x; float v3y;
    float v0e; float v1e; float v2e; float v3e;
    uint  quadIdx;
    uint  flags;
    uint  terrainTypes;
    uint  waterBits;
};

struct WaterThinRecord {
    uint recipeIdx;
    uint flags;
    uint pad0_;
    uint pad1_;
    uint lightRGB0; uint lightRGB1; uint lightRGB2; uint lightRGB3;
    uint fogRGB0;   uint fogRGB1;   uint fogRGB2;   uint fogRGB3;
};

struct GpuTerrainLightingOutput {
    uint lightRGB;
    uint fogRGB;
};

// std140. Lockstep with VkWaterCullParams in vk_native_producers.h.
// c0..c3 are the four columns of u_worldToClipGL: the raw 16 floats the GL path uploads with GL_FALSE.
struct WaterCullParams {
    float4 c0;
    float4 c1;
    float4 c2;
    float4 c3;
    float4 misc0;   // x waterElevation, y frameCos, z shoreExt, w unused
    int4   misc1;   // x recipeCount, y maxThinRecords, z mapSide, w unused (ABI padding)
    float4 shore;   // x halfMap (shoreBed origin), y shoreSurface side (> 1 turns the offshore split on), zw unused
};

[[vk::binding(0, 0)]] StructuredBuffer<WaterRecipe> recipes;
[[vk::binding(1, 0)]] StructuredBuffer<GpuTerrainLightingOutput> lighting;
[[vk::binding(2, 0)]] RWStructuredBuffer<WaterThinRecord> thin;
[[vk::binding(4, 0)]] RWStructuredBuffer<uint> header;
[[vk::binding(5, 0)]] StructuredBuffer<float> shoreSurface;
[[vk::binding(3, 0)]] ConstantBuffer<WaterCullParams> P;

static const uint  kFlagBitUvModeBottomLeft   = 0x1u;
static const uint  kWaterThinFlagPzTri1Valid  = 0x1u;
static const uint  kWaterThinFlagPzTri2Valid  = 0x2u;

// Conservative triangle admission: clipping is the rasterizer's job. Requiring
// every corner inside near Z removed whole water tiles in low cinematic views.
// The draw puts a corner on the flat water plane, or up to the swell above or below it (water_geom.vert.slang), so a
// side plane rejects only if every corner is outside at BOTH height bounds. Testing one wave height dropped quads that
// still reached the first pixel rows, and the bed showed there.
static const float kSwellReach = 0.9; // sum of the swell height amplitudes in water_geom.vert.slang

bool triangleVisible(float2 p0, float2 p1, float2 p2)
{
    float reach = max(abs(P.misc0.y), kSwellReach);
    float2 p[3] = { p0, p1, p2 };
    uint behind = 0u;
    uint outside = 0xFu;
    for (int i = 0; i < 6; ++i)
    {
        float elev = P.misc0.x + ((i & 1) != 0 ? reach : -reach);
        float4 c = P.c0 * p[i / 2].x + P.c1 * p[i / 2].y + P.c2 * elev + P.c3;
        if (c.w <= 1e-4) { ++behind; continue; }
        outside &= (c.x < -c.w ? 1u : 0u) | (c.x > c.w ? 2u : 0u) | (c.y < -c.w ? 4u : 0u) | (c.y > c.w ? 8u : 0u);
    }
    // A triangle crossing the camera plane has no valid side test (x < -w flips for w < 0): admit it, the rasterizer clips.
    if (behind != 0u) return behind < 6u;
    return outside == 0u;
}

// LOCKSTEP with shoreBed() in water_geom.vert.slang (same grid, same bilinear lerp).
float shoreBed(float2 p)
{
    int side = int(P.shore.y);
    float2 q = clamp(float2(p.x + P.shore.x, P.shore.x - p.y) / 32.0, float2(0, 0), float2(side - 1, side - 1));
    int2 a = min(int2(floor(q)), int2(side - 2, side - 2));
    float2 f = q - float2(a);
    int i = a.x + a.y * side;
    return lerp(lerp(shoreSurface[i], shoreSurface[i + 1], f.x),
                lerp(shoreSurface[i + side], shoreSurface[i + side + 1], f.x), f.y);
}

// LOCKSTEP with the subdivision decision in water_geom.vert.slang: true = the quad keeps its original two triangles.
bool offshoreQuad(WaterRecipe r)
{
    float2 c0 = float2(r.v0x, r.v0y);
    float2 diagonal = float2(r.v2x, r.v2y) - c0;
    float2 center = c0 + diagonal * 0.5;
    float2 gradient = float2(shoreBed(center + float2(32, 0)) - shoreBed(center - float2(32, 0)),
                             shoreBed(center + float2(0, 32)) - shoreBed(center - float2(0, 32))) / 64.0;
    float distance = max(P.misc0.x - shoreBed(center), 0.0) / max(length(gradient), 0.08);
    return distance > 100.0 + length(diagonal);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    uint id = tid.x;
    if (id >= uint(P.misc1.x)) return;

    WaterRecipe r = recipes[id];

    uint w0 = (r.waterBits      ) & 0xFFu;
    uint w1 = (r.waterBits >>  8) & 0xFFu;
    uint w2 = (r.waterBits >> 16) & 0xFFu;
    uint w3 = (r.waterBits >> 24) & 0xFFu;
    bool waterFlagged = ((w0 | w1 | w2 | w3) & 1u) != 0u;
    float thr = P.misc0.x + P.misc0.z;
    bool submergedSand = !waterFlagged && (r.v0e < thr || r.v1e < thr || r.v2e < thr || r.v3e < thr);
    if (!(waterFlagged || submergedSand || (r.flags & 0x4u) != 0u)) return; // load-time fine visual minimum

    float2 v0 = float2(r.v0x, r.v0y), v1 = float2(r.v1x, r.v1y), v2 = float2(r.v2x, r.v2y), v3 = float2(r.v3x, r.v3y);
    bool isBottomLeft = (r.flags & kFlagBitUvModeBottomLeft) != 0u;
    bool pzTri1 = isBottomLeft ? triangleVisible(v0, v1, v3) : triangleVisible(v0, v1, v2);
    bool pzTri2 = isBottomLeft ? triangleVisible(v1, v2, v3) : triangleVisible(v0, v2, v3);
    if (!pzTri1 && !pzTri2) return;


    uint ms  = uint(P.misc1.z);
    uint vn0 = r.quadIdx;
    uint vn1 = r.quadIdx + 1u;
    uint vn2 = r.quadIdx + ms + 1u;
    uint vn3 = r.quadIdx + ms;

    // One atomic per wave over the lanes that reach the append; a lane's slot is the wave base plus its rank among them.
    // Count and rank BEFORE the elect branch: a wave op inside `if (WaveIsFirstLane())` sees one active lane, so the atomic
    // added 1 per wave while every lane took base + rank (overlapping slots, header[0] far too small: no water drawn).
    // Offshore split: coastal records fill the buffer from the front (header[0]), offshore ones from the back (header[1]),
    // so each class is one contiguous run the two indirect draws can address.
    const bool split = P.shore.y > 1.0;
    const bool offshore = split && offshoreQuad(r);
    const bool coastal = !offshore;
    uint waveCount = WaveActiveCountBits(coastal);
    uint waveRank = WavePrefixCountBits(coastal);
    uint waveBase = 0u;
    if (waveCount > 0u && WaveIsFirstLane()) InterlockedAdd(header[0], waveCount, waveBase);
    uint outSlot = WaveReadLaneFirst(waveBase) + waveRank;
    if (split)
    {
        uint offCount = WaveActiveCountBits(offshore);
        uint offRank = WavePrefixCountBits(offshore);
        uint offBase = 0u;
        if (offCount > 0u && WaveIsFirstLane()) InterlockedAdd(header[1], offCount, offBase);
        uint offIdx = WaveReadLaneFirst(offBase) + offRank;
        if (offshore)
        {
            if (offIdx >= uint(P.misc1.y)) return;
            outSlot = uint(P.misc1.y) - 1u - offIdx;
        }
    }
    if (coastal && outSlot >= uint(P.misc1.y)) return;

    WaterThinRecord tr;
    tr.recipeIdx = id;
    uint pzFlags = 0u;
    if (pzTri1) pzFlags |= kWaterThinFlagPzTri1Valid;
    if (pzTri2) pzFlags |= kWaterThinFlagPzTri2Valid;
    tr.flags = pzFlags;
    tr.pad0_ = 0u;
    tr.pad1_ = 0u;
    tr.lightRGB0 = lighting[vn0].lightRGB;
    tr.lightRGB1 = lighting[vn1].lightRGB;
    tr.lightRGB2 = lighting[vn2].lightRGB;
    tr.lightRGB3 = lighting[vn3].lightRGB;
    tr.fogRGB0 = lighting[vn0].fogRGB;
    tr.fogRGB1 = lighting[vn1].fogRGB;
    tr.fogRGB2 = lighting[vn2].fogRGB;
    tr.fogRGB3 = lighting[vn3].fogRGB;
    thin[outSlot] = tr;
}

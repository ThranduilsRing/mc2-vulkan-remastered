// terrain_baked_detail.slang -- ground detail from the cook-time baked layers (tools/mc2texcook/bake_terrain_detail.py).
//
// WHAT: replaces the ~10 per-pixel hex-tiled taps per ground material with one non-repeating, pre-composed fetch (two for the
// grass and the dirt: the base+macro composite "L" and the fine tap "H"). Rock and the forest floor need one fetch each.
// WHY: the composition (hex untiling, the 0.29x/0.31x macro tap, the 4.3x fine tap) is a pure function of the source scan, so it
// is paid once at cook time instead of 30+ normal taps per pixel; the bake is periodic over kPL / kPH source tiles, which is far
// beyond the screen footprint, so the texture does not repeat in view.
//
// Pure module: no UBO and no GLSL globals; the caller passes weights, tilings and boosts (so any shader stage can use it). The
// baked array lives on descriptor set 0 binding 23 (docs/render-backend-seams/binding-slot-occupancy.json).
module terrain_baked_detail;

[[vk::binding(23, 0)]] Sampler2DArray<float4> gBaked;

// Array layers, in the order the baker writes them (tools/mc2texcook/bake_terrain_detail.py LAYER_ORDER).
static const int kLayerGrassL = 0;
static const int kLayerDirtL = 1;
static const int kLayerRockL = 2;
static const int kLayerForestL = 3;
static const int kLayerGrassH = 4;
static const int kLayerDirtH = 5;

static const float kRange = 2.0;    // stored slope range (+-kRange); must match the baker's RANGE
static const float kPL = 8.0;       // L period in material tiles
static const float kPH = 6.0;       // H period in fine-domain tiles
static const float kFineScale = 4.3;
static const float kFineWeight = 0.8;
static const float kDfL0 = 2.0;     // detail fade (log2 texels per pixel of the 2048 source array at tiling 1), as terrain_detail_normal.glsl
static const float kDfL1 = 4.0;

float detailFade(float texelsPerPixel)
{
    return 1.0 - smoothstep(kDfL0, kDfL1, log2(max(texelsPerPixel, 1e-6)));
}

// Fade a tap to zero as its tiling goes sub-pixel (the old fwidth rule).
float footprintFade(float2 uvWidth, float tiling)
{
    return clamp(1.0 - (length(uvWidth * tiling) - 0.5) * 2.0, 0.0, 1.0);
}

float2 decodeSlope(float4 t)
{
    // Stored R = 0.5 + d.x / (2 kRange), G = 0.5 - d.y / (2 kRange): the source normals' y runs up the image.
    return float2((t.x - 0.5) * 2.0 * kRange, (0.5 - t.y) * 2.0 * kRange);
}

// One ground material: which baked layers it reads and how its fade scales. New materials add a struct, not a branch.
public interface IBakedMaterial
{
    static int layerL();
    static int layerH();         // -1: no fine tap
    static float fadeScale();    // the composite fades with its largest-scale tap (macro 0.29x / 0.31x), others 1
    static bool hasAo();         // B channel is source AO that feeds the material AO proxy
}

public struct RockMaterial : IBakedMaterial
{
    public static int layerL() { return kLayerRockL; }
    public static int layerH() { return -1; }
    public static float fadeScale() { return 1.0; }
    public static bool hasAo() { return false; }
}
public struct GrassMaterial : IBakedMaterial
{
    public static int layerL() { return kLayerGrassL; }
    public static int layerH() { return kLayerGrassH; }
    public static float fadeScale() { return 0.29; }
    public static bool hasAo() { return true; }
}
public struct DirtMaterial : IBakedMaterial
{
    public static int layerL() { return kLayerDirtL; }
    public static int layerH() { return kLayerDirtH; }
    public static float fadeScale() { return 0.31; }
    public static bool hasAo() { return false; }
}
public struct ForestMaterial : IBakedMaterial
{
    public static int layerL() { return kLayerForestL; }
    public static int layerH() { return -1; }
    public static float fadeScale() { return 1.0; }
    public static bool hasAo() { return false; }
}

public struct BakedCommon
{
    public float2 uv;          // world * detailTiling / wuPerTile
    public float2 uvDx;        // continuous uv footprint per pixel
    public float2 uvDy;
    public float texelGM;      // geometric-mean texels per pixel of the source array at tiling 1
    public bool needAo;        // evaluate even when faded out (the AO proxy reads the unfaded values)
}

public struct BakedLayer
{
    public float weight;       // blend weight of the material at this pixel
    public float tiling;       // material tiles per uv unit (rock already /3, forest already x0.8)
    public float boost;        // slope strength (rock already /3, forest already x1.2)
}

public struct BakedAcc
{
    public float2 dN;          // faded slope sum (what shapes the lit normal)
    public float2 cav;         // unfaded slope sum (material AO proxy)
    public float aoSum;        // source-AO sum and its weight
    public float aoW;
}

// Accumulate one material's baked relief into acc.
public void accumulateBaked<M : IBakedMaterial>(inout BakedAcc acc, BakedCommon c, BakedLayer p)
{
    if (p.weight <= 0.01) return;
    float2 uvWidth = abs(c.uvDx) + abs(c.uvDy);
    float fs = M.fadeScale();
    float fade = detailFade(c.texelGM * p.tiling * fs) * footprintFade(uvWidth, p.tiling * fs);
    if (fade > 0.0 || c.needAo)
    {
        float2 uvM = c.uv * p.tiling;
        float4 t = gBaked.SampleGrad(float3(uvM / kPL, (float)M.layerL()), c.uvDx * (p.tiling / kPL), c.uvDy * (p.tiling / kPL));
        float2 s = decodeSlope(t);
        acc.dN += (p.weight * p.boost * fade) * s;
        acc.cav += (p.weight * p.boost) * s;
        if (M.hasAo())
        {
            acc.aoSum += p.weight * t.z;
            acc.aoW += p.weight;
        }
    }
    if (M.layerH() >= 0)
    {
        // The fine tap is baked in its own rotated 4.3x domain; rotate the sampled slope back into terrain space.
        float fineTiling = p.tiling * kFineScale;
        float fineFade = detailFade(c.texelGM * fineTiling) * footprintFade(uvWidth, fineTiling);
        if (fineFade > 0.0 || c.needAo)
        {
            float2x2 rot = float2x2(0.6, -0.8, 0.8, 0.6) * kFineScale;   // rows (0.6,-0.8), (0.8,0.6)
            float2 uvF = mul(rot, c.uv * p.tiling);
            float2 dxF = mul(rot, c.uvDx * p.tiling);
            float2 dyF = mul(rot, c.uvDy * p.tiling);
            float4 t = gBaked.SampleGrad(float3(uvF / kPH, (float)M.layerH()), dxF / kPH, dyF / kPH);
            float2 g = decodeSlope(t);
            float2 gBack = float2(0.6 * g.x + 0.8 * g.y, -0.8 * g.x + 0.6 * g.y);
            acc.dN += (p.weight * p.boost * kFineWeight * fineFade) * gBack;
            acc.cav += (p.weight * p.boost * kFineWeight) * gBack;
        }
    }
}

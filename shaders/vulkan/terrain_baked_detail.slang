// terrain_baked_detail.slang -- ground detail from the cook-time baked layers (tools/mc2texcook/bake_terrain_detail.py).
//
// WHAT: replaces the ~10 per-pixel hex-tiled taps per ground material with two pre-composed fetches (three for grass and dirt):
//   L  the LOW band of the source, hex-untiled with the macro tap folded in, baked non-repeating over kPL material tiles;
//   D  the HIGH band of the source at native resolution (plain tap at the material tiling; grass/dirt add a second tap in the
//      rotated 4.3x fine domain).
// WHY: the hex untiling and the macro tap are a pure function of the source scan, so they are paid once at cook time instead of
// 30+ normal taps per pixel. Everything a viewer can use to spot a repeat lives in L, which does not repeat inside kPL tiles;
// the D band is landmark-free grain at the old base-tap texel density, so near-camera sharpness is not reduced.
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
static const int kLayerGrassD = 4;
static const int kLayerDirtD = 5;
static const int kLayerRockD = 6;
static const int kLayerForestD = 7;
static const int kLayerGrassF = 8;   // full-band source (its low band kept) for the rotated fine tap; grass and dirt only
static const int kLayerDirtF = 9;

static const float kRange = 2.0;    // stored slope range of L (+-kRange); must match the baker's RANGE
static const float kRangeD = 1.0;   // stored slope range of D; must match the baker's RANGE_D
static const float kPL = 8.0;       // L period in material tiles
static const float kBaseShare = 0.5;   // share of L's slope energy that is the base tap's low band (rest: the 0.29x macro tap)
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

float2 decodeSlope(float4 t, float range)
{
    // Stored R = 0.5 + d.x / (2 range), G = 0.5 - d.y / (2 range): the source normals' y runs up the image.
    return float2((t.x - 0.5) * 2.0 * range, (0.5 - t.y) * 2.0 * range);
}

// One ground material: which baked layers it reads and how its fade scales. New materials add a struct, not a branch.
public interface IBakedMaterial
{
    static int layerL();
    static int layerD();
    static bool hasFine();       // second tap in the rotated 4.3x domain
    static int layerF();         // that tap's layer (full band: the old shader's fine tap carried the source's low band too)
    static float fadeScale();    // the composite fades with its largest-scale tap (macro 0.29x / 0.31x), others 1
    static bool hasAo();         // B channel is source AO that feeds the material AO proxy
    static bool hasGrain();      // D's B channel may hold a lightness grain (below 1; the stock layers store 1 = none)
}

public struct RockMaterial : IBakedMaterial
{
    public static int layerL() { return kLayerRockL; }
    public static int layerD() { return kLayerRockD; }
    public static bool hasFine() { return false; }
    public static int layerF() { return kLayerRockD; }
    public static float fadeScale() { return 1.0; }
    public static bool hasAo() { return false; }
    public static bool hasGrain() { return false; }
}
public struct GrassMaterial : IBakedMaterial
{
    public static int layerL() { return kLayerGrassL; }
    public static int layerD() { return kLayerGrassD; }
    public static bool hasFine() { return true; }
    public static int layerF() { return kLayerGrassF; }
    public static float fadeScale() { return 0.29; }
    public static bool hasAo() { return true; }
    public static bool hasGrain() { return false; }
}
public struct DirtMaterial : IBakedMaterial
{
    public static int layerL() { return kLayerDirtL; }
    public static int layerD() { return kLayerDirtD; }
    public static bool hasFine() { return true; }
    public static int layerF() { return kLayerDirtF; }
    public static float fadeScale() { return 0.31; }
    public static bool hasAo() { return false; }
    public static bool hasGrain() { return true; }
}
public struct ForestMaterial : IBakedMaterial
{
    public static int layerL() { return kLayerForestL; }
    public static int layerD() { return kLayerForestD; }
    public static bool hasFine() { return false; }
    public static int layerF() { return kLayerForestD; }
    public static float fadeScale() { return 1.0; }
    public static bool hasAo() { return false; }
    public static bool hasGrain() { return false; }
}
// Stony earth for bare slopes: three layers (L, D, F) after main's, only loaded with GroundRockLook bit 1024.
public static int gEarthBase = -1;   // first of the three, from the frame data; -1 = not loaded (the caller sets it)
public struct EarthMaterial : IBakedMaterial
{
    public static int layerL() { return gEarthBase; }
    public static int layerD() { return gEarthBase + 1; }
    public static bool hasFine() { return true; }
    public static int layerF() { return gEarthBase + 2; }
    public static float fadeScale() { return 1.0; }
    public static bool hasAo() { return false; }
    public static bool hasGrain() { return false; }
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
    public float grain;   // lightness grain from D's B channel (only the replaced dirt layer has one)
}

// Accumulate one material's baked relief into acc.
public void accumulateBaked<M : IBakedMaterial>(inout BakedAcc acc, BakedCommon c, BakedLayer p)
{
    if (p.weight <= 0.01) return;
    float2 uvWidth = abs(c.uvDx) + abs(c.uvDy);
    float2 uvM = c.uv * p.tiling;
    float2 dxM = c.uvDx * p.tiling;
    float2 dyM = c.uvDy * p.tiling;
    float fs = M.fadeScale();
    float fadeBase = detailFade(c.texelGM * p.tiling) * footprintFade(uvWidth, p.tiling);
    // L = base low band + 0.6 x macro. The old shader faded the base tap at tiling 1 and the macro tap at its own (fs) scale; the
    // two are fused in L, so fade by their slope-energy shares (about half each for grass and dirt: low band rms 0.106 vs 0.6 x 0.172).
    float fadeL = fs < 1.0 ? lerp(detailFade(c.texelGM * p.tiling * fs) * footprintFade(uvWidth, p.tiling * fs), fadeBase, kBaseShare) : fadeBase;
    if (fadeL > 0.0 || c.needAo)
    {
        float4 t = gBaked.SampleGrad(float3(uvM / kPL, (float)M.layerL()), dxM / kPL, dyM / kPL);
        float2 s = decodeSlope(t, kRange);
        acc.dN += (p.weight * p.boost * fadeL) * s;
        acc.cav += (p.weight * p.boost) * s;
    }
    float fadeD = fadeBase;
    if (fadeD > 0.0 || c.needAo)
    {
        float4 td = gBaked.SampleGrad(float3(uvM, (float)M.layerD()), dxM, dyM);
        float2 g = decodeSlope(td, kRangeD);
        acc.dN += (p.weight * p.boost * fadeD) * g;
        acc.cav += (p.weight * p.boost) * g;
        if (M.hasGrain() && td.z < 0.97) acc.grain += p.weight * fadeD * (td.z - 0.5) * 0.5;
        if (M.hasAo())   // source AO lives in D (native resolution); L's low band blurs the turf's dark pits away
        {
            acc.aoSum += p.weight * td.z;
            acc.aoW += p.weight;
        }
    }
    else if (M.hasAo())
    {
        acc.aoW += p.weight;   // tap skipped (faded out, AO proxy not needed): the weight still counts, the sum is unused at that distance
    }
    if (M.hasFine())
    {
        // The fine tap is the same high band read in a rotated 4.3x domain; rotate the sampled slope back into terrain space.
        float fineTiling = p.tiling * kFineScale;
        float fineFade = detailFade(c.texelGM * fineTiling) * footprintFade(uvWidth, fineTiling);
        if (fineFade > 0.0 || c.needAo)
        {
            float2x2 rot = float2x2(0.6, -0.8, 0.8, 0.6) * kFineScale;   // rows (0.6,-0.8), (0.8,0.6)
            float2 g = decodeSlope(gBaked.SampleGrad(float3(mul(rot, uvM), (float)M.layerF()), mul(rot, dxM), mul(rot, dyM)), kRangeD);
            float2 gBack = float2(0.6 * g.x + 0.8 * g.y, -0.8 * g.x + 0.6 * g.y);
            acc.dN += (p.weight * p.boost * kFineWeight * fineFade) * gBack;
            acc.cav += (p.weight * p.boost * kFineWeight) * gBack;
        }
    }
}

// Terrain material cache: the high band of one material minus the same tap at `coarse` times the pixel footprint, i.e. what a
// copy filtered to the cache texel lost. acc.xy gets the slope, acc.z the source AO (grass and dirt). The gain reaches zero with
// the weight, so a material joins and leaves without a seam and a minor one costs no taps.
public void accumulateBakedHighPass<M : IBakedMaterial>(inout float3 acc, BakedCommon c, BakedLayer p, float2 coarse)
{
    float gain = p.weight * smoothstep(0.08, 0.25, p.weight);
    if (gain <= 0.0) return;
    float fade = detailFade(c.texelGM * p.tiling) * footprintFade(abs(c.uvDx) + abs(c.uvDy), p.tiling);
    if (fade <= 0.0) return;
    float3 uvL = float3(c.uv * p.tiling, (float)M.layerD());
    float2 dx = c.uvDx * p.tiling, dy = c.uvDy * p.tiling;
    float4 fine = gBaked.SampleGrad(uvL, dx, dy);
    float4 base = gBaked.SampleGrad(uvL, dx * coarse.x, dy * coarse.y);
    acc.xy += (gain * p.boost * fade) * (decodeSlope(fine, kRangeD) - decodeSlope(base, kRangeD));
    if (M.hasAo()) acc.z += gain * fade * (fine.z - base.z);
}

// slang-profile: spirv_1_3
// Render-only static-prop occlusion. Bounds are projected with this draw's matrix.
// One dispatch: each prop projects locally, picks its pyramid level and samples it
// through a literal-index switch (a non-uniform index into a sampler array is undefined on AMD).
// Native Slang port of hzb_cull.comp -- interface preserved exactly (64 threads, set 0
// bindings 0..3, push constants, subgroup reduce+elect) -- see SLANG-CONVERT batch 06.
// Push/SSBO matrices carry `row_major` (SPIR-V ColMajor, the GLSL CPU upload); the Slang
// value is the transpose of the GLSL matrix, so GLSL [col][row] index spellings keep their
// text under HLSL [row][col] indexing (see docs/shaders-slang.md). The Visibility block
// (culled word 0, visible[] from word 1) is one RWStructuredBuffer<uint> (vk_actor_cull
// result[] spelling); slangc cannot address a trailing-array struct in a StructuredBuffer.

#include "../include/gpu_abi_static_prop_instance.gen.slang"
#include "../include/axis.slang"

// Slots past the real mip count repeat the last level; lod is clamped below mipCount.
[[vk::binding(0, 0)]]
Sampler2D<float4> levelDepth[16];
[[vk::binding(1, 0)]]
RWStructuredBuffer<uint> uVisibility;
[[vk::binding(2, 0)]]
StructuredBuffer<GpuStaticPropInstance> instances;
struct LocalBounds { float4 lo; float4 hi; };
[[vk::binding(3, 0)]]
StructuredBuffer<LocalBounds> types;

struct Params {
    uint count; uint reserved; uint typeCount; uint levels;
    row_major float4x4 worldToClip;
    float4 viewportDepth;
};

[[vk::push_constant]]
Params params;

// Ceil ladder uses exact integer 2x2 footprints, including odd extents.
float farthestIn(Sampler2D<float4> level, float4 pixels, uint lod) {
    float scale = float(1u << lod);
    uint tw, th;
    level.GetDimensions(tw, th);
    int2 hi = int2(int(tw), int(th)) - 1;
    int2 p0 = clamp(int2(floor(pixels.xy / scale)), int2(0), hi);
    int2 p1 = clamp(int2(floor(pixels.zw / scale)), int2(0), hi);
    float farthest = 1.0;
    for (int y = p0.y; y <= p1.y; ++y)
        for (int x = p0.x; x <= p1.x; ++x)
            farthest = min(farthest, level.Load(int3(x, y, 0)).r);
    return farthest;
}

float farthestAtLod(float4 pixels, uint lod) {
    switch (lod) {
        case 0u:  return farthestIn(levelDepth[0],  pixels, 0u);
        case 1u:  return farthestIn(levelDepth[1],  pixels, 1u);
        case 2u:  return farthestIn(levelDepth[2],  pixels, 2u);
        case 3u:  return farthestIn(levelDepth[3],  pixels, 3u);
        case 4u:  return farthestIn(levelDepth[4],  pixels, 4u);
        case 5u:  return farthestIn(levelDepth[5],  pixels, 5u);
        case 6u:  return farthestIn(levelDepth[6],  pixels, 6u);
        case 7u:  return farthestIn(levelDepth[7],  pixels, 7u);
        case 8u:  return farthestIn(levelDepth[8],  pixels, 8u);
        case 9u:  return farthestIn(levelDepth[9],  pixels, 9u);
        case 10u: return farthestIn(levelDepth[10], pixels, 10u);
        case 11u: return farthestIn(levelDepth[11], pixels, 11u);
        case 12u: return farthestIn(levelDepth[12], pixels, 12u);
        case 13u: return farthestIn(levelDepth[13], pixels, 13u);
        case 14u: return farthestIn(levelDepth[14], pixels, 14u);
        default:  return farthestIn(levelDepth[15], pixels, 15u);
    }
}

// Small-instance rejection (mirrors RenderCore/hzb_prop_bounds.h tiny_box): snap the box outward to a 1/256 px grid; a box covering no
// pixel centre (k+0.5, half-open [lo,hi)) in either axis cannot rasterize a fragment. Sub-pixel boxes that straddle a centre are kept.
// Evaluated on a fixed 1080p reference grid: lo/hi are scaled by 1080/render height (capped at 1, same both axes) so 4K culls the same
// props as 1080 (twin: mc2hzb::ref_scale). Colour/depth static-prop path only; this shader is not used for shadow casters.
static const float kRefHeight = 1080.0;
bool tinyBox(float2 lo, float2 hi) {
    float refScale = params.viewportDepth.y > kRefHeight ? kRefHeight / params.viewportDepth.y : 1.0;
    lo *= refScale; hi *= refScale;
    float2 slo = floor(lo * 256.0) / 256.0;
    float2 shi = ceil(hi * 256.0) / 256.0;
    float2 ext = shi - slo;
    bool2 covers = (ceil(slo - 0.5) + 0.5) < shi;
    return ext.x <= 0.0 || ext.y <= 0.0 || !covers.x || !covers.y;
}

// Reject wholly clipped bounds before the conservative HZB projection keep rules.
// slangc drops precise on indexed vector updates. The two projection loops
// require separate, ordered float32 multiply and add as in GLSL.
float accumulatePrecise(float sum, float a, float b) {
    return spirv_asm {
        %product : $$float = OpFMul $a $b;
        OpDecorate %product NoContraction;
        %total : $$float = OpFAdd $sum %product;
        OpDecorate %total NoContraction;
        result : $$float = OpCopyObject %total;
    };
}

bool propHidden(uint id) {
    GpuStaticPropInstance inst = instances[id];
    if (inst.typeID >= params.typeCount || types[inst.typeID].lo.w == 0) return false;
    LocalBounds local = types[inst.typeID];
    float2 lo = float2(3.402823466e+38), hi = -lo;
    float nearest = 0;
    // Only wholly off-screen bounds are rejected; retain edge intersections for the HZB keep rule.
    // Leaf sway is bounded by (1.5, 0.9) world units; add two pixels for jitter/rounding.
    float2 viewLo = lo, viewHi = hi;
    bool occlusionSafe = true;
    bool projectable = true;
    float3 maxClip = float3(-3.402823466e+38);
    float4 maxSide = float4(-3.402823466e+38); // per side plane: max over corners of the padded inside-distance (w+x, w-x, w+y, w-y)
    float4 swayPad = (inst.flags & 4u) != 0u ? 1.5 * (abs(params.worldToClip[0]) + 0.6 * abs(params.worldToClip[1])) : float4(0.0);
    // The larger leaves of undergrowth reach past the model's box (hzb_prop_bounds.h twin).
    float3 up = mul(float4(0.0, 1.0, 0.0, 0.0), transpose(inst.modelMatrix)).xyz;
    if ((inst.flags & 4u) != 0u && dot(up, up) < 0.16)
        swayPad += 13.5 * length(up) * (abs(params.worldToClip[0]) + abs(params.worldToClip[1]) + abs(params.worldToClip[2]));
    for (int corner = 0; corner < 8; ++corner) {
        float4 p = float4((corner & 1) != 0 ? local.hi.x : local.lo.x,
                          (corner & 2) != 0 ? local.hi.y : local.lo.y,
                          (corner & 4) != 0 ? local.hi.z : local.lo.z, 1);
        precise float3 stuff = float3(0);
        for (int a = 0; a < 3; ++a)
            for (int k = 0; k < 4; ++k) stuff[a] = accumulatePrecise(stuff[a], p[k], inst.modelMatrix[a][k]);
        float4 world = float4(mc2ToRender(stuff), 1);
        precise float4 clip = float4(0);
        for (int a = 0; a < 4; ++a)
            for (int k = 0; k < 4; ++k) clip[a] = accumulatePrecise(clip[a], params.worldToClip[k][a], world[k]);
        if (any(isnan(clip)) || any(isinf(clip))) return false;
        float biasedZ = clip.z * (1.0 + params.viewportDepth.z);
        float padZ = swayPad.z * (1.0 + abs(params.viewportDepth.z));
        maxClip = max(maxClip, float3(clip.w + swayPad.w, biasedZ + padZ, clip.w - biasedZ + swayPad.w + padZ));
        {   // Side planes run before the near-plane keep: a box with every corner outside ONE side plane cannot rasterize, even when
            // a corner is behind the eye (a near-straddling ground-level box under the camera). Pad by leaf sway and 4 px.
            float pw = abs(clip.w) + swayPad.w;
            float2 pad = swayPad.xy + pw * 4.0 / params.viewportDepth.xy;
            maxSide = max(maxSide, float4(clip.w + clip.x + pad.x + swayPad.w, clip.w - clip.x + pad.x + swayPad.w,
                                          clip.w + clip.y + pad.y + swayPad.w, clip.w - clip.y + pad.y + swayPad.w));
        }
        if (!(clip.w > 1e-5)) { projectable = false; continue; }
        float3 ndc = clip.xyz / clip.w;
        ndc.z *= 1.0 + params.viewportDepth.z;
        if (any(isnan(ndc)) || any(isinf(ndc)) || ndc.z < 0 || ndc.z >= 1) { projectable = false; continue; }
        if (clip.w > swayPad.w + 1e-5) {
            float2 margin = (swayPad.xy + abs(ndc.xy) * swayPad.w) / (clip.w - swayPad.w) + 4.0 / params.viewportDepth.xy;
            viewLo = min(viewLo, ndc.xy - margin); viewHi = max(viewHi, ndc.xy + margin);
        } else { viewLo = float2(-3.402823466e+38); viewHi = -viewLo; }
        if (any(ndc.xy <= float2(-1.0)) || any(ndc.xy >= float2(1.0))) occlusionSafe = false;
        float2 pixels = (ndc.xy + 1) * 0.5 * params.viewportDepth.xy;
        float2 swayPx = float2(0.0);
        float swayNear = ndc.z;
        if (swayPad.w > 0.0 || any(swayPad.xyz > 0.0)) {
            // Leaf sway moves the drawn geometry by up to swayPad in clip space: grow the HZB rectangle and the nearest depth by that
            // envelope. A corner whose swayed w reaches the eye (or whose swayed depth reaches the near plane) cannot be bounded: keep.
            float swayW = clip.w - swayPad.w;
            if (!(swayW > 1e-5)) { projectable = false; continue; }
            swayPx = (swayPad.xy + abs(ndc.xy) * swayPad.w) / swayW * 0.5 * params.viewportDepth.xy;
            swayNear = max(ndc.z, (biasedZ + padZ) / swayW);
            if (swayNear >= 1.0) { projectable = false; continue; }
        }
        lo = min(lo, pixels - swayPx); hi = max(hi, pixels + swayPx);
        nearest = max(nearest, swayNear);
    }
    if (any(maxClip < float3(-1e-5)) || any(maxSide < float4(-1e-5))) return true;
    if (!projectable) return false;
    if (any(viewHi < float2(-1.0)) || any(viewLo > float2(1.0))) return true;
    if (!occlusionSafe) return false;
    if (tinyBox(lo, hi)) return true;
    // The pyramid was built from depth drawn with the frame's sub-pixel TAA jitter (<= 0.5 px) while this
    // projection is unjittered: widen the box by that jitter plus the one texel of conservatism.
    float4 box = float4(max(float2(0.0), floor(lo - 0.5) - 1.0), min(params.viewportDepth.xy - 1.0, ceil(hi + 0.5) + 1.0));
    float extent = max(box.z - box.x, box.w - box.y);
    // Level 0 (a 1:1 copy of scene depth) is not built: start at 1; a coarser level only keeps more props.
    uint lod = min(1u, params.levels - 1);
    while (lod + 1 < params.levels && float(1u << lod) < extent) ++lod;
    return nearest < farthestAtLod(box, lod) - 0.00002;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    uint id = tid.x;
    // No early return: out-of-range lanes must still reach the subgroup op.
    bool inRange = id < params.count;
    bool hidden = inRange && propHidden(id);
    if (inRange) uVisibility[1u + id] = hidden ? 0u : 1u;
    uint flag = hidden ? 1u : 0u;
    uint n = WaveActiveSum(flag);
    if (WaveIsFirstLane() && n != 0u) { uint old; InterlockedAdd(uVisibility[0], n, old); }
}

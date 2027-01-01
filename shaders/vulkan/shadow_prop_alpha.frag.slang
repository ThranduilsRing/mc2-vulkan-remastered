// Static-prop shadows use the colour core pass's LOD-aware alpha cutout.
// Minified partial coverage belongs to the blended fringe and must not cast solid card shadows.
// The array, layer and UV sub-region match the colour pass.
// Native Slang port of shadow_prop_alpha.frag -- interface preserved exactly (locations
// 0..2 in, no outputs, set 1 binding 0 sampler2DArray[4], 16-byte push constant
// carrying the AlphaRow device address, NonUniform array indexing) -- see SLANG-CONVERT batch 05.

#include "include/prop_array_bucket.slang"

// PROP-ARRAY-BUCKETS: the alpha-ON group's size-bucket arrays; row.layer carries the bucket.
[[vk::binding(0, 1)]]
Sampler2DArray<float4> uAlbedo[PROP_ALPHA_ON_BUCKETS];

// Per-draw rows (16 B, std430) read through buffer device address; the row is packetBase + DrawIndex (from the vertex stage).
struct AlphaRow { float2 uvScale; int layer; int _pad; };

// The GLSL buffer_reference push member ports as the native Slang physical-storage
// pointer (same 8-byte slot at offset 0, packetBase at 8, size 16; the vertex stage
// of the shared layout spells the same bytes uint2 rowsAddr). spirv-cross reflects
// the member nesting differently (runtime-array wrapper vs direct pointer member,
// array_stride placement); offsets, stride 16 and the capability are identical.
struct DrawPush {
    AlphaRow* rows;
    uint      packetBase;
    uint      _pad;
};

[[vk::push_constant]]
DrawPush pc;

[shader("fragment")]
void main([[vk::location(0)]] float2 v_uv,
          [[vk::location(1)]] nointerpolation uint v_row,
          [[vk::location(2)]] nointerpolation uint v_foliage)
{
    AlphaRow row = *(AlphaRow*)((uint64_t)pc.rows + uint64_t(v_row) * sizeof(AlphaRow));   // not rows[v_row]: see currentPatch() in include/terrain_patch.slang
    const int bucket = propBucketOf(row.layer);
    float2 continuousUv = v_uv * row.uvScale;
    float2 uv = frac(v_uv) * row.uvScale;
    // The element is bound to a local first: slangc lowers the size query + sample on the
    // nonuniform-indexed element through it (a direct indexed GetDimensions hits a slangc
    // internal error); the emitted chain keeps its NonUniform decorations.
    Sampler2DArray<float4> albedo = uAlbedo[NonUniformResourceIndex(uint(bucket))];
    uint texW = 0, texH = 0, texElems = 0;
    albedo.GetDimensions(texW, texH, texElems);
    float2 size = float2(texW, texH);
    float2 dx = ddx(continuousUv) * size;
    float2 dy = ddy(continuousUv) * size;
    float lod = max(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-12)), 0.0);
    float4 texel = albedo.SampleLevel(float3(uv, float(propBucketLayer(row.layer))), lod);
    // Forest cards include their visible fringe in the occluder; keep fences unchanged.
    float cut = v_foliage == 2u ? 0.15 : v_foliage != 0u ? 0.5 : lerp(0.5, 0.9, clamp(lod * 0.5, 0.0, 1.0));
    if (texel.a < cut) discard;
}

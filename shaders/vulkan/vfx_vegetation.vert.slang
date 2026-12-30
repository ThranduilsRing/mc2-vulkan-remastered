// Vegetation crossed-card vertex shader fed by the GPU cull (vegetation_cull/scan/compact.comp).
// Draw: two indirect strips of eight vertices (first vertex 0 and 8), one instance per survivor. gl_InstanceIndex indexes the dense survivor
// list, which names a persistent population record. The per-frame values the CPU used to bake into a 64 B vertex per survivor (distance, wind
// fade, light z, time) come from the cull parameters; its own fragment stage writes opaque cutout depth and normals.
// Native Slang port of vfx_vegetation.vert -- interface preserved exactly (locations 0..9,
// set 0 binding 0, set 2 bindings 0..3) -- see SLANG-CONVERT batch 07. The GLSL
// `invariant gl_Position` decoration for depth/shade equality is restored by slang_compile.
// Early-out slots (unfilled/fringe) zero-init the other outputs (GLSL leaves them
// unwritten; the position is off-clip so no fragment reads them).
struct VfxVsParams {
    row_major float4x4 worldToClipGL;   // SAME 16 raw floats as GL GL_FALSE upload
    float4 camRight;
    float4 camUp;
};
[[vk::binding(0, 0)]] ConstantBuffer<VfxVsParams> U;

#include "include/vegetation_structs.slang"
[[vk::binding(0, 2)]] StructuredBuffer<PackedVegInstance> inst;
[[vk::binding(1, 2)]] StructuredBuffer<uint> dense;
struct VegDrawParams { VegParamsData D; };
[[vk::binding(2, 2)]] ConstantBuffer<VegDrawParams> vegDrawParams;
#define D vegDrawParams.D
[[vk::binding(3, 2)]] StructuredBuffer<uint> footprintWords;

struct VSOut {
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv;
    [[vk::location(1)]] float4 color;
    [[vk::location(2)]] nointerpolation uint flags;
    [[vk::location(3)]] float4 vegData;
    [[vk::location(4)]] float2 vegAux;
    [[vk::location(5)]] float3 cardNormal;
    [[vk::location(6)]] float3 worldPos;
    [[vk::location(7)]] nointerpolation float3 rootPos;
    [[vk::location(8)]] nointerpolation uint atlasLayer;
    [[vk::location(9)]] float3 shadowWorld;
};
#include "include/vegetation_vk.slang"

[shader("vertex")]
VSOut main(uint vertexID : SV_VulkanVertexID, uint instanceID : SV_VulkanInstanceID)
{
    VSOut o;
    o.position = float4(0.0);
    o.uv = float2(0.0);
    o.color = float4(0.0);
    o.flags = 0u;
    o.vegData = float4(0.0);
    o.vegAux = float2(0.0);
    o.cardNormal = float3(0.0);
    o.worldPos = float3(0.0);
    o.rootPos = float3(0.0);
    o.atlasLayer = 0u;
    o.shadowWorld = float3(0.0);
    uint denseId = dense[instanceID];
    if (denseId == 0x7fffffffu) { o.position = float4(2.0, 2.0, 2.0, 1.0); return o; }   // unfilled thinned slot: no geometry
    VegInstance i = unpackVegetation(inst[denseId & 0x7fffffffu]);
    if (vegIsTuft(i, D)) { o.position = float4(2.0, 2.0, 2.0, 1.0); return o; }   // ground grass: grass_tuft.vert draws it
    // Keep rejected fringe slots in the capped list, but emit no geometry.
    if ((i.atlasFrame & 56u) == 40u) {
        o.position = float4(2.0, 2.0, 2.0, 1.0);
        return o;
    }
    float windFade = 1.0;
    float shrink = vegLodScale(i, D);
    uint frame = i.atlasFrame;
    float widthScale = (frame & 8u) != 0u ? 1.6 : 1.0;
    o.color = float4(0.0);
    // Woody cards retain their silhouette while the fragment stage fades coverage.
    bool woody = (frame & 8u) == 0u && (frame & 15u) >= 4u;
    mc2VegetationVertex(o, vertexID, i.pos, i.yaw, i.scale * (woody ? 1.0 : shrink), i.seed, frame, shrink, windFade, D.misc.z, D.misc.w, widthScale, (denseId & 0x80000000u) != 0u, vegPixels(i, D) < 1.5);
    return o;
}

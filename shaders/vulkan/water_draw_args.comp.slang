// water_draw_args.comp.slang -- native Vulkan port of shaders/gpu_driven_cmd_patch.comp for the water draw (step 3.4P).
//
// One workgroup: turns the cull's atomic visibleCount (header[0]) into a VkDrawIndirectCommand
// { vertexCount = min(visibleCount, maxThin) * 6, instanceCount = 1, firstVertex = 0, firstInstance = 0 },
// so the water draw consumes the GPU-produced count without a CPU readback.
// Offshore split (P.v.z != 0): two commands. [0] the coastal records (header[0]) with kTagCoastal on firstVertex, 384 verts each;
// [1] the offshore records (header[1], packed at the back of the thin buffer) with kTagOffshore, 6 verts each. The vertex shader
// reads the tag from the top two bits of its vertex index.
//
// Set 0:
//   b0  StructuredBuffer<uint>      header; [0] = visibleCount
//   b1  RWStructuredBuffer<uint>    draw (words 0..3)
//   b2  ConstantBuffer<DrawArgsParams>

struct DrawArgsParams {
    int4 v;   // maxThinRecords, vertsPerRecord (coastal), split (0/1), unused
};


[[vk::binding(0, 0)]] StructuredBuffer<uint> header;
[[vk::binding(1, 0)]] RWStructuredBuffer<uint> drawArgs;
[[vk::binding(2, 0)]] ConstantBuffer<DrawArgsParams> P;

[shader("compute")]
[numthreads(1, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    uint maxThin = uint(P.v.x);
    uint count = min(header[0], maxThin);
    if (P.v.z != 0)
    {
        uint off = min(header[1], maxThin);
        drawArgs[0] = count * uint(P.v.y);
        drawArgs[1] = 1u;
        drawArgs[2] = 0x40000000u;                          // kTagCoastal << 30
        drawArgs[3] = 0u;
        drawArgs[4] = off * 6u;
        drawArgs[5] = 1u;
        drawArgs[6] = 0x80000000u | ((maxThin - off) * 6u); // kTagOffshore << 30, first record of the back run
        drawArgs[7] = 0u;
        return;
    }
    drawArgs[0] = count * uint(P.v.y);
    drawArgs[1] = 1u;
    drawArgs[2] = 0u;
    drawArgs[3] = 0u;
    drawArgs[4] = 0u; drawArgs[5] = 0u; drawArgs[6] = 0u; drawArgs[7] = 0u;
}

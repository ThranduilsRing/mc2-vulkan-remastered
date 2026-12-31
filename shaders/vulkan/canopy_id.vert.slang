#include "include/color_frame_ubo_vk.slang"
#include "../include/axis.slang"
#include "include/canopy_geometry.slang"
#include "include/prop_packet_vk.slang"
[[vk::binding(17,0)]] StructuredBuffer<uint> compact;
struct Output {
    [[vk::location(0)]] centroid float2 uv;
    [[vk::location(1)]] nointerpolation uint scan;
    [[vk::location(2)]] nointerpolation uint slot;
};
[shader("vertex")]
Output main(out float4 position:SV_Position) {
    uint i=spirv_asm { result : $$uint = OpLoad builtin(InstanceIndex:uint) };
    uint index=spirv_asm { result : $$uint = OpLoad builtin(VertexIndex:uint) };
    Output o;
    o.slot=uPacketBase.directIndex!=0 ? i : compact[i];
    CanopyVertex p=projectTree(index,slots[o.slot],trees[o.slot]);
    position=p.clip;
    o.uv=p.uv;
    o.scan=p.tag&95u;
    if (slots[o.slot].mode==6) o.scan|=128u|(uint(p.open*255.+.5)<<8);
    return o;
}

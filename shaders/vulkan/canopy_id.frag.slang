#include "../include/canopy_math.hglsl"
[[vk::binding(5,3)]] Sampler2DArray<float4> pictures;
[[vk::constant_id(0)]] const int masked=0;
struct Input {
    [[vk::location(0)]] float2 uv;
    [[vk::location(1)]] nointerpolation uint scan;
    [[vk::location(2)]] nointerpolation uint slot;
};
[shader("fragment")]
uint main(Input i,uint prim:SV_PrimitiveID,bool front:SV_IsFrontFace):SV_Target0 {
    if(masked!=0 && pictures.Sample(float3(i.uv,float(i.scan))).a < .5) discard;
    return canopyId(i.slot,prim,front);
}

#include "../include/canopy_math.hglsl"
[[vk::binding(5,3)]] Sampler2DArray<float4> pictures;
[[vk::constant_id(0)]] const int masked=0;
struct Input {
    [[vk::location(0)]] centroid float2 uv;
    [[vk::location(1)]] nointerpolation uint scan;
    [[vk::location(2)]] nointerpolation uint slot;
};
[shader("fragment")]
uint main(Input i,uint prim:SV_PrimitiveID):SV_Target0 {
    if(masked!=0) {
        bool spray=(i.scan&128u)!=0;
        float covered=pictures.Sample(float3(i.uv,float(i.scan&95u))).a;
        if(spray ? !canopySpray(abs(i.uv.x-.5)*2.,i.uv.y,i.uv.x<.5?1u:0u,float(i.scan>>8)/255.) : covered<.5) discard;
    }
    return canopyId(i.slot,prim);
}

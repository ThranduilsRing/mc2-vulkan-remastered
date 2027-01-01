// Puts the leaves drawn by canopy_leaf.comp under the ordinary depth test, one look per draw (the pipeline's sample mask).
#define CANOPY_READS_WINNERS 1
#include "include/canopy_leaf_set.slang"
struct MergePush { uint2 unused; uint width, look; };
[[vk::push_constant]] MergePush P;
[[vk::constant_id(0)]] const int looks=2;
struct Output { uint id:SV_Target0; float depth:SV_Depth; };
[shader("fragment")]
Output main(float4 pixel:SV_Position) {
    uint2 at=uint2(pixel.xy);
    uint64_t k=winners[(at.y*P.width+at.x)*uint(looks)+P.look];
    if (k==0) discard;
    Output o;
    o.id=uint(k&0xffffffffu); o.depth=asfloat(uint(k>>32));
    return o;
}

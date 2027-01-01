#define MC2_RT_SUN_SHADOWS 1
#define CANOPY_RESOLVE 1
#include "color_prop_tier1.frag.slang"
#include "include/canopy_geometry.slang"
#include "include/canopy_light.slang"
[[vk::binding(15,1)]] Sampler2D<float4> u_materialWeights;   // the ground's own, for its snow cover
#include "include/snow_cover.slang"
#include "include/canopy_snow.slang"

// One pixel per tree, 128 to a line: the snow around its foot and the sun's place around its trunk. Every leaf of the tree reads them.
[shader("fragment")]
float2 main(float4 pixel:SV_Position):SV_Target0 {
    uint slot=uint(pixel.y)*128u+uint(pixel.x), count, stride;
    trees.GetDimensions(count,stride);
    if (slot>=count) return float2(0);
    GpuStaticPropInstance inst=trees[slot];
    return float2(groundSnow(mc2ToRender(mul(float4(0,0,0,1),transpose(inst.modelMatrix)).xyz).xy),canopyPhase(inst));
}

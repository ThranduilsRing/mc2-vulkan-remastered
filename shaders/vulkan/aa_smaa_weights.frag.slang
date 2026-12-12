// SMAA 1x blending-weight pass (Slang port of aa_smaa_weights.frag): edge
// searches plus area/search lookups into RGBA weights. Interface preserved
// exactly (set 0 bindings 0/1/2 sampler2D, location 0 in/out, 16-byte push
// constant via spatial_smaa.slang) -- SLANG-CONVERT batch 02.
#include "include/spatial_smaa.slang"

[[vk::binding(0, 0)]] Sampler2D<float4> edgesTex;
[[vk::binding(1, 0)]] Sampler2D<float4> areaTex;
[[vk::binding(2, 0)]] Sampler2D<float4> searchTex;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0
{
    float4 offsets[3];
    float2 pixcoord;
    SMAABlendingWeightCalculationVS(TexCoord, pixcoord, offsets);
    return SMAABlendingWeightCalculationPS(TexCoord, pixcoord, offsets, edgesTex, areaTex, searchTex, float4(0.0));
}

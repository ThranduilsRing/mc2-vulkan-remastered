// SMAA 1x edge-detection pass (Slang port of aa_smaa_edges.frag): luma edges
// into RG. Interface preserved exactly (set 0 binding 0 sampler2D, location 0
// in/out, 16-byte push constant via spatial_smaa.slang) -- SLANG-CONVERT batch 02.
#include "include/spatial_smaa.slang"

[[vk::binding(0, 0)]] Sampler2D<float4> colorTex;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0
{
    float4 offsets[3];
    SMAAEdgeDetectionVS(TexCoord, offsets);
    return float4(SMAALumaEdgeDetectionPS(TexCoord, offsets, colorTex), 0.0, 0.0);
}

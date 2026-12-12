// SMAA 1x neighborhood-blending pass (Slang port of aa_smaa_blend.frag):
// weights-driven neighbor blend, then linear->sRGB re-encode for the UNORM
// present attachment. Interface preserved exactly (set 0 bindings 0/1
// sampler2D, location 0 in/out, 16-byte push constant via
// spatial_smaa.slang) -- SLANG-CONVERT batch 02.
#include "include/spatial_smaa.slang"

[[vk::binding(0, 0)]] Sampler2D<float4> colorTex;
[[vk::binding(1, 0)]] Sampler2D<float4> weightsTex;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0
{
    float4 offset;
    SMAANeighborhoodBlendingVS(TexCoord, offset);
    float4 outColor = SMAANeighborhoodBlendingPS(TexCoord, offset, colorTex, weightsTex);
    // colorTex is an sRGB view. Re-encode the linear blend for the UNORM present attachment.
    // (GLSL mix(hi, lo, lessThanEqual(...)) spelled with per-component selects.)
    float3 linearColor = max(outColor.rgb, float3(0.0));
    float3 encodedHi = 1.055 * pow(linearColor, float3(1.0 / 2.4)) - 0.055;
    float3 encodedLo = 12.92 * linearColor;
    bool3 useLo = linearColor <= float3(0.0031308);
    outColor.rgb = float3(useLo.x ? encodedLo.x : encodedHi.x,
                          useLo.y ? encodedLo.y : encodedHi.y,
                          useLo.z ? encodedLo.z : encodedHi.z);
    outColor.a = 1.0;
    return outColor;
}

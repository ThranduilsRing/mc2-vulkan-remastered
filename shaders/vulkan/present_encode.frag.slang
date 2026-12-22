// HDR10/scRGB present encoding (Slang port of present_encode.frag): composite
// the encoded UI over the scene in the encoded domain, scale to paper nits,
// then either emit scRGB (nits/80) or linear-BT.2020 PQ. Interface preserved
// exactly (set 0 bindings 0/1 sampler2D, location 0 in/out, 8-byte push
// constant) -- see SLANG-CONVERT batch 02.
#include "hdr_transfer.slang"

[[vk::binding(0, 0)]] Sampler2D<float4> sceneTex;
[[vk::binding(1, 0)]] Sampler2D<float4> uiTex;

struct EncodeParams
{
    float paperNits;
    float scRgb;
};

[[vk::push_constant]]
EncodeParams u;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0
{
    float2 uv = float2(TexCoord.x, 1.0 - TexCoord.y);
    float3 scene = sceneTex.Sample(uv).rgb;
    float4 ui = uiTex.Sample(uv);
    float3 nits = float3(hdrUiComposite(scene.r, ui.r, ui.a),
                         hdrUiComposite(scene.g, ui.g, ui.a),
                         hdrUiComposite(scene.b, ui.b, ui.a)) * u.paperNits;
    if (u.scRgb != 0.0)
    {
        return float4(nits / 80.0, 1.0);
    }
    // GLSL mat3(...) args fill columns; Slang's float3x3 constructor fills
    // rows, so the scalar order is transposed to keep the same matrix.
    float3x3 bt2020 = float3x3(0.627404, 0.329283, 0.043313,
                               0.069097, 0.919540, 0.011362,
                               0.016391, 0.088013, 0.895595);
    float3 rgb = mul(bt2020, nits);
    return float4(hdrPq(rgb.r), hdrPq(rgb.g), hdrPq(rgb.b), 1.0);
}

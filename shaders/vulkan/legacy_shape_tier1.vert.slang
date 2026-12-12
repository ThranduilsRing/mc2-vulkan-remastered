// VK-PARITY-F1 LEGACY SHAPE TIER-1 -- VS.
// =============================================================================
// Port of shaders/gos_tex_vertex.vert: the basic gos_VERTEX material that
// gosRenderer::drawIndexedTris uses for the legacy MLR solid-object loop (ground
// vehicles, every TG_Shape whose triangles are CPU-transformed + CPU-lit into
// gos_VERTEX arrays). The vertices are PRE-TRANSFORMED screen-space:
//   a_pos = (x_px, y_px, z, rhw)
//   clip  = (proj * vec4(xyz,1)) / rhw     (=> NDC (ndcx, ndcy, z) after the
//                                              hardware divide, perspective-correct uv)
// where proj is gosRenderer::projection_ (row-major screen->NDC, uploaded by GL with
// transpose=GL_TRUE -- hence the transpose() below to reproduce the exact GLSL matrix).
// Slang port of legacy_shape_tier1.vert -- interface preserved exactly
// (locations 0..3 in, 0..2 out, set 0 binding 0) -- see SLANG-CONVERT batch 04.
// The frame matrix is `row_major` in the generated mirror, so the GLSL
// transpose(uFrame.proj) * v is plain mul(uFrame.proj, v) here (the Slang
// HLSL value already is the GLSL transpose; docs/shaders-slang.md).
#include "include/legacy_frame_ubo_vk.slang"

struct VSOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] float4 vColor;    // already .bgra-swizzled to (R,G,B,A)
    [[vk::location(1)]] float vFogValue;
    [[vk::location(2)]] float2 vUv;
};

[shader("vertex")]
VSOut main([[vk::location(0)]] float4 a_pos,        // x, y, z, rhw
           [[vk::location(1)]] float4 a_color,      // R8G8B8A8_UNORM of the DWORD argb: x=B y=G z=R w=A (GL attrib order)
           [[vk::location(2)]] float4 a_fog,        // R8G8B8A8_UNORM of the DWORD frgb: .w = fog value
           [[vk::location(3)]] float2 a_uv)
{
    VSOut output;
    // The 16 floats are 4 row-major rows; the column-major load holds their transpose.
    float4 p = mul(uFrame.proj, float4(a_pos.xyz, 1.0));
    output.position = p / a_pos.w;
    output.vColor = a_color.zyxw;               // Color.bgra
    output.vFogValue = a_fog.w;
    output.vUv = a_uv;
    return output;
}

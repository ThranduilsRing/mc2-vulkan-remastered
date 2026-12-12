// VULKAN-EDGE-FOG-ISLAND-2a -- Vulkan port of shaders/edge_fog.frag.
//
// Fog policy scales distances and suppresses steep-view range whiteout.
// The map-boundary concealment retains its outside-fill semantics.
// Uniform/sampler plumbing uses explicit Vulkan set/binding layouts:
//   set=0,binding=0  depthTex        -> sampler2D (the scene depth, uploaded to a
//                                       D32_SFLOAT image; sampling returns depth in .r,
//                                       same as sampling a GL depth texture's .r)
//   set=0,binding=1  EdgeFogParams   -> std140 UBO mirroring the GL uniforms. The
//                                       CPU packs invViewProj as the SAME 16 floats
//                                       the GL path uploads (row-major direct upload,
//                                       GL_FALSE) so the unprojection matches GL.
//
// invViewProj depth convention: reverse-Z [0,1]. wNear uses ndc-depth 1.0 (near),
// wFar uses ndc-depth 0.0 (far) -- identical to the GL shader. No Y-flip is applied
// because the pass reads TexCoord (interpolated [0,1] UV), not gl_FragCoord, and the
// island uploads the depth image so texel (u,v) maps the same way as the GL sample.
// Slang port of edge_fog.frag -- interface preserved exactly (location 0 in/out,
// set 0 bindings 0/1) -- see SLANG-CONVERT batch 04. The invViewProj matrix is
// `row_major` in include/fog_policy.slang, so the GLSL `invViewProj * v` below
// is mul(transpose(edgeFog.invViewProj), v) (docs/shaders-slang.md).
#include "include/fog_policy.slang"

[[vk::binding(0, 0)]] Sampler2D<float4> depthTex;

// std140. Offsets (bytes) chosen to match the CPU-side POD in
// vulkan_edge_fog_island.cpp: see include/fog_policy.slang. The matrix keeps
// the GLSL column_major storage (row_major spelling above); do NOT drop it.
[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0
{
    float rawDepth = depthTex.Sample(TexCoord).r;
    if (rawDepth <= 0.0) { discard; }
    float2 ndc = TexCoord * 2.0 - 1.0;
    float4 wp = mul(transpose(edgeFog.invViewProj), float4(ndc, rawDepth, 1.0));
    return mc2WorldFog(wp.xyz / wp.w, ndc);
}

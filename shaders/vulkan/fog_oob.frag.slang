// VULKAN-OOB-FOG-ISLAND-1 -- Vulkan port of shaders/fog_oob.frag (OOB-FOG-7
// sea-of-clouds at the map horizon).
//
// Smooth haze fills the out-of-bounds void below the horizon. The uniform and
// sampler layout retains the existing fog controls:
//   set=0,binding=0  depthTex        -> sampler2D (the scene depth, uploaded to a
//                                       D32_SFLOAT image; sampling returns depth in
//                                       .r, same as sampling a GL depth texture's .r)
//   set=0,binding=1  FogOobParams    -> std140 UBO mirroring the GL uniforms.
//                                       (invViewProj packing convention is documented
//                                       at the layout declaration below -- column_major,
//                                       do NOT qualify row_major.)
//
// invViewProj depth convention: reverse-Z [0,1]. pNear uses ndc-depth 1.0 (near),
// pFar uses ndc-depth 0.0 (far) -- identical to the GL shader. No Y-flip is applied
// because the pass reads TexCoord (interpolated [0,1] UV), not gl_FragCoord, and the
// island uploads the depth image so texel (u,v) maps the same way as the GL sample.
// Slang port of fog_oob.frag -- interface preserved exactly (location 0 in/out,
// set 0 bindings 0/1) -- see SLANG-CONVERT batch 04. The `row_major` spelling
// below emits the same ColMajor SPIR-V storage as GLSL's default mat4; Slang
// then reads the matrix as the GLSL transpose, so the uses are
// mul(transpose(u.invViewProj), v) (docs/shaders-slang.md).

[[vk::binding(0, 0)]] Sampler2D<float4> depthTex;

// std140. Offsets (bytes) match the CPU-side POD in vulkan_oob_fog_island.cpp:
//   invViewProj  @  0  (mat4, 64B)
//   u_fogColor   @ 64  (vec3, 12B)
//   u_fogOpacity @ 76  (float; packs into the vec3's trailing slot in std140)
//   u_time       @ 80  (float)
// column_major (std140 default): the subgraph/island packs invViewProj as RAW
// inverseViewProj_ (column-major CPU bytes, index=col*4+row) -- the same bytes the GL
// net upload yields. GLSL reading them column-major = mul_colmajor is the correct
// unprojection; row_major reads transpose(M) and breaks it (L6.5 transpose regression).
// Same convention as edge_fog.frag / ssao.frag (N0). (Slang spells this storage
// `row_major` -- see the port note at the top of this file.)
struct FogOobParams {
    row_major float4x4 invViewProj;
    float3  u_fogColor;
    float u_fogOpacity;
    float u_time;
    // VK-PARITY-F3: FOG-HORIZON-CLAMP-1 (default ON in GL). @84/88/92.
    int   u_horizonClampEnabled;
    float u_horizonFadeStartSin;
    float u_horizonFadeEndSin;
};

[[vk::binding(1, 0)]]
ConstantBuffer<FogOobParams> u;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0
{
    float rawDepth = depthTex.Sample(TexCoord).r;
    if (rawDepth > 0.0) { discard; }

    float2 ndc = TexCoord * 2.0 - 1.0;
    float4 pNear = mul(transpose(u.invViewProj), float4(ndc, 1.0, 1.0));
    float4 pFar = mul(transpose(u.invViewProj), float4(ndc, 0.0, 1.0));
    float3 worldDir = normalize(pFar.xyz / pFar.w - pNear.xyz / pNear.w);

    // VK-PARITY-F3: FOG-HORIZON-CLAMP-1 (verbatim from shaders/fog_oob.frag).
    float skyFade;
    if (u.u_horizonClampEnabled != 0) {
        float elevSin = -worldDir.z;
        if (elevSin >= u.u_horizonFadeEndSin) { discard; }
        skyFade = 1.0 - smoothstep(u.u_horizonFadeStartSin, u.u_horizonFadeEndSin, elevSin);
        // Power-1.5 tail: dense below the horizon, a haze skirt just above it that thins out, so the sky reads to the horizon.
        skyFade *= sqrt(skyFade);
    } else {
        // Legacy: worldDir.z < 0 = sky. Fade in from just-above-horizon.
        if (worldDir.z < -0.22) { discard; }
        skyFade = smoothstep(-0.22, -0.01, worldDir.z);
    }

    // Smooth atmosphere at the map horizon. Procedural cloud cells here were
    // magnified into rectangular patches by ground-level camera rays.
    return float4(clamp(u.u_fogColor, 0.0, 1.0), clamp(skyFade * u.u_fogOpacity, 0.0, 1.0));
}

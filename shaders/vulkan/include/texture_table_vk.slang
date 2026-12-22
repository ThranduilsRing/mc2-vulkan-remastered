#ifndef MC2_TEXTURE_TABLE_VK_SLANG
#define MC2_TEXTURE_TABLE_VK_SLANG
// Mech set 2 uses separate images and samplers. Only gTex is runtime-indexed.
[[vk::binding(0, 2)]] Texture2D<float4> gTex[];
[[vk::binding(1, 2)]] SamplerState gSamp[16];
// glslang reflects the GLSL unsized texture2DArray gTexArr[] with array
// length 1 (unlike gTex, which reflects 0/runtime); spelling [1] here keeps
// the reflected interface identical. No current consumer indexes it.
[[vk::binding(2, 2)]] Texture2DArray<float4> gTexArr[1];
#define MC2_SAMP_MECH_MATERIAL 6
Texture2D<float4> mechTexture(uint index)
{
    Texture2D<float4> tex = gTex[NonUniformResourceIndex(index)];
    // slangc decorates the index and pointer only. Keep NonUniform on the
    // image operand consumed by OpSampledImage, including after spirv-opt.
    return spirv_asm {
        OpCapability SampledImageArrayNonUniformIndexing;
        %image : $$Texture2D<float4> = OpCopyObject $tex;
        OpDecorate %image NonUniform;
        result : $$Texture2D<float4> = OpCopyObject %image;
    };
}
#define MC2_TEX_SAMPLE(i, s, uv) mechTexture(i).Sample(gSamp[s], uv)
#define MC2_TEX_SAMPLE_LOD0(i, s, uv) mechTexture(i).SampleLevel(gSamp[s], uv, 0.0)
#endif

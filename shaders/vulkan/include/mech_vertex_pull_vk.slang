// SHADERIZE-03 (gate MC2_MECH_VERTEX_PULL, default off): per-instance vertex pulling from the once-per-frame pre-skinned buffer
// (shaders/vulkan/mech_skin.comp.slang), so a run of identical mechs is ONE instanced draw instead of one draw per instance.
//
// The pull pipelines keep the bind-pose vertex input (binding 0 = mech VBO, draw baseVertex = run.baseVertex), so
// SV_VulkanVertexID is a bind-pose vertex. A PRESKINNED instance replaces only the three attributes mech_skin.comp rewrites
// (position, normal, tangent); uv, bone indices/weights and colour pass through the compute unchanged, so the bind-pose fetch
// already holds them. Unflagged instances keep the bone blend on the bind-pose attributes exactly as today.
//
// Exactness: position is three raw float words. Normal and tangent are read through a VK_FORMAT_R16G16_SNORM texel view of
// the skinned buffer: the same typed buffer load the vertex fetch uses for R16G16_SNORM, not ALU maths (to be proven on the
// XTX by the implementing lane: decode parity over all 65536 snorm16 values).
// Set 3 is appended after the island's sets 0..2 (identical layouts + push constants) so the bound sets stay compatible.
#ifndef MECH_VERTEX_PULL_VK_SLANG
#define MECH_VERTEX_PULL_VK_SLANG

[[vk::binding(0, 3)]] StructuredBuffer<uint> uSkinWords;   // this frame slot's skinned buffer, 10 words per GpuMechVertex
[[vk::binding(1, 3)]] Buffer<float4> uSkinSnorm16;         // R16G16_SNORM texel view of the same buffer: texel 4 B, so word w = texel w
[[vk::binding(2, 3)]] StructuredBuffer<int> uSkinDelta;    // per instance record: skinned vertex = SV_VulkanVertexID + delta (PRESKINNED only)

static const uint kMechPullWords = 10u;   // 40 B GpuMechVertex: pos 0, normalOct 12, uv 16, bones 24, weights 28, tangentOct 32, colour 36

uint mechPullVertex(uint vertexID, uint instanceID) { return uint(int(vertexID) + uSkinDelta[instanceID]); }

float3 mechPullPosition(uint v) {
    const uint w = v * kMechPullWords;
    return float3(asfloat(uSkinWords[w]), asfloat(uSkinWords[w + 1u]), asfloat(uSkinWords[w + 2u]));
}
float2 mechPullNormalOct(uint v) { return uSkinSnorm16.Load(int(v * kMechPullWords + 3u)).xy; }
float2 mechPullTangentOct(uint v) { return uSkinSnorm16.Load(int(v * kMechPullWords + 8u)).xy; }

#endif

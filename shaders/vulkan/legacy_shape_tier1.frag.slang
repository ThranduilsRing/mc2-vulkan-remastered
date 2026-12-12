// VK-PARITY-F1 LEGACY SHAPE TIER-1 -- FS.
// Port of shaders/gos_tex_vertex.frag (default, non-water -- the
// legacy loops): c = vertexColor(.bgra) * texture, optional ALPHA_TEST discard, then the
// vertex-fog mix when the renderer fog colour is set (off for the additive pass, whose
// loops set gos_State_Fog 0). GBuffer1 = flat-up, screen-shadow-eligible
// (rc_gbuffer1_screenShadowEligible(vec3(0,0,1))); blended passes mask MRT1 off.
// Slang port of legacy_shape_tier1.frag -- interface preserved exactly
// (locations 0..2 in, MRT 0/1 out, set 0 bindings 0/1, 4-byte push constant)
// -- see SLANG-CONVERT batch 04.
#include "include/legacy_frame_ubo_vk.slang"

[[vk::binding(1, 0)]] Sampler2D<float4> uAlbedo;

struct LegacyPassPC {
    uint flags;   // bit0 = ALPHA_TEST (discard a < 0.5), bit1 = fog off, bit2 = opaque (write alpha 1)
};

[[vk::push_constant]]
LegacyPassPC pc;

struct FSOut
{
    float4 oColor : SV_Target0;     // MRT0
    float4 oGBuffer1 : SV_Target1;  // MRT1
};

[shader("fragment")]
FSOut main([[vk::location(0)]] float4 vColor,
           [[vk::location(1)]] float vFogValue,
           [[vk::location(2)]] float2 vUv)
{
    FSOut output;
    float4 tex = uAlbedo.Sample(vUv);
    if ((pc.flags & 1u) != 0u && tex.a < 0.5) discard;        // ALPHA_TEST variant
    float4 c = vColor * tex;
    // QueueBeaconGlow reserves this UV range for an untextured additive disc.
    // Evaluate the circular rim and falloff per pixel, independent of tessellation.
    if ((pc.flags & 2u) != 0u && vUv.x >= -102.0 && vUv.x <= -100.0) {
        float r = length(float2(vUv.x + 101.0, vUv.y));
        if (r >= 1.0) discard;
        c = vColor * ((1.0 - r) * (1.0 - r));
    }
    // Opaque screen fog owns distance/height attenuation.
    // Slang would prune the unused LegacyFrameUBO descriptor (binding 0; the
    // vertex stage binds proj) that glslang retains in raw and optimized
    // SPIR-V alike. Name it through an exact identity -- (x < x) is false for
    // every float including NaN, so keep is always 1.0 and c *= keep cannot
    // change a pixel -- to keep the module interface identical to the GLSL
    // baseline. (The unused vFogValue input needs no such retention: the
    // shipping spirv-opt step drops it from the GLSL baseline too.)
    float keep = (uFrame.fogColor.x < uFrame.fogColor.x || uFrame.fogColor.y < uFrame.fogColor.y) ? 0.0 : 1.0;
    c *= keep;

    output.oColor = float4(c.rgb, ((pc.flags & 4u) != 0u) ? 1.0 : c.a);
    output.oGBuffer1 = float4(0.5, 0.5, 1.0, 0.0);
    return output;
}

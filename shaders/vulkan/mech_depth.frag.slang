// Native Slang port of mech_depth.frag -- interface preserved exactly
// (set 0 binding 0 MechFrameUBO, set 2 bindings 0/1/2 texture table, push
// constant MechRunPC in the GLSL member order) -- see SLANG-CONVERT batch 09.
#include "include/mech_frame_ubo_vk.slang"
#include "include/texture_table_vk.slang"

struct MechRunPC { uint materialFlags; uint poolFirst; uint poolCount; uint albedoAo; uint normal; };

[[vk::push_constant]]
MechRunPC uRun;

[shader("fragment")]
void main([[vk::location(0)]] float2 vUv)
{
    if (uFrame.materialReady != 0 && (uRun.materialFlags & 1u) != 0u) {
        // Positive exposure identifies the preview UBO; match preview colour's LOD 0 alpha test.
        uint index = uRun.albedoAo & 65535u;
        float alpha;
        if (uFrame.fogColorRGB.w > 0.0) alpha = MC2_TEX_SAMPLE_LOD0(index, MC2_SAMP_MECH_MATERIAL, vUv).a;
        else alpha = MC2_TEX_SAMPLE(index, MC2_SAMP_MECH_MATERIAL, vUv).a;
        // Keep the unused binding in raw reflection. spirv-opt drops this unreachable read.
        if ((uRun.materialFlags & 0u) != 0u) alpha = gTexArr[0].Load(int4(0)).a;
        if (alpha < 0.5) discard;
    }
}

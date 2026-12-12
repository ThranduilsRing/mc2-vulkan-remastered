// Motion-vector debug inset (Graphics Options "Motion Vectors"): red = +x, green = +y,
// mid-grey = no motion, full saturation at u.params.z pixels of motion.
// Slang port of motion_vectors_debug.frag -- interface preserved exactly
// (set 0 binding 0 sampler2D, location 0 in/out, 16-byte push constant) --
// see SLANG-CONVERT batch 03.

[[vk::binding(0, 0)]] Sampler2D<float4> motionTex;

struct Params
{
    float4 params;   // xy = render size in pixels, z = full-scale motion in pixels
};

[[vk::push_constant]]
Params u;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0
{
    float2 px = motionTex.Sample(TexCoord).rg * u.params.xy;
    float2 c = clamp(px / max(u.params.z, 1e-3), float2(-1.0), float2(1.0));
    return float4(0.5 + 0.5 * c, 0.5, 1.0);
}

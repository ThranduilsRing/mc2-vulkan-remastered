// Mech-lab panel backdrop: the hall picture (data/art/mech_bay_hall.ktx2, own vignette baked in), cover-fitted with its 85 %
// line on the mech's feet line; without it a drawn mech-bay interior (bulkhead wall, light strip, floor grid, hazard line,
// vignette). Both get the soft contact shadow under the feet.
// fogColorRGB.x = the picture's texture table slot (0 = none), .y = panel w/h, .z = feet row (uv, y down).
// Parameters ride the preview frame UBO (unused by the preview colour pass): poolF = (feetX, feetY, feetRx, feetRy)
// in viewport uv, y down; poolF is zero-radius when there is no contact shadow.
// Slang port of mech_backdrop.frag -- interface preserved exactly (set 0
// binding 0 MechFrameUBO, locations 0/1 vec4 out) -- see SLANG-CONVERT batch 03.
#include "include/mech_frame_ubo_vk.slang"
#include "include/texture_table_vk.slang"
#define SAMP_CLAMP 1   // TexSampler::ClampBiased

float band(float x, float w) { return 1.0 - smoothstep(0.0, w, abs(x)); }

struct FSOut
{
    float4 oColor : SV_Target0;
    float4 oGBuffer1 : SV_Target1;
};

[shader("fragment")]
FSOut main([[vk::location(0)]] float2 vUv)
{
    FSOut output;
    float2 p = float2(vUv.x, 1.0 - vUv.y);                       // panel space, y down
    float2 c = p - float2(0.5, 0.58);
    float vig = 1.0 - smoothstep(0.15, 0.95, length(c * float2(1.0, 1.15)));
    float3 col;
    float2 g = (p - uFrame.poolF.xy);
    uint hall = uint(uFrame.fogColorRGB.x);
    if (hall != 0) {
        // Square picture: kv = picture heights per panel height, at most cover size. Zoom in (to 80 % at most) so the picture's
        // feet line (0.85) can sit on the mech's; the top is cropped first.
        float aspect = uFrame.fogColorRGB.y, feet = uFrame.fogColorRGB.z;
        float cover = min(1.0, 1.0 / aspect);
        float kv = min(cover, max(0.8 * cover, min(0.85 / feet, 0.15 / (1.0 - feet))));
        float top = clamp(0.85 - feet * kv, 0.0, 1.0 - kv);
        col = MC2_TEX_SAMPLE(hall, SAMP_CLAMP, float2(0.5 + (p.x - 0.5) * aspect * kv, top + p.y * kv)).rgb;
    } else {
        float hy = uFrame.shadeC.z > 0.0 ? uFrame.shadeC.z : 0.86;   // wall/floor line: predicted during the fit, latched at the reveal (cpu side)
        if (p.y < hy) {
            float t = p.y / hy;
            col = lerp(float3(0.16, 0.19, 0.24), float3(0.30, 0.34, 0.40), t);
            float pan = abs(frac(p.x * 3.0 + 0.5) - 0.5);                               // 3 bulkhead panels, recessed centres
            col *= 0.80 + 0.30 * smoothstep(0.0, 0.18, pan);
            col *= 1.0 - 0.60 * band(pan, 0.010);                                         // tall panel seams
            col += float3(0.10, 0.11, 0.13) * (band(t - 0.34, 0.012) + band(t - 0.68, 0.012));   // horizontal seam bands
            col += float3(1.0, 0.97, 0.88) * band(p.y - 0.045, 0.030) * smoothstep(0.0, 0.35, 0.7 - abs(p.x - 0.5));   // light strip
            col += float3(0.16, 0.17, 0.19) * (1.0 - smoothstep(0.0, 0.35, p.y));                  // light spill down the wall
        } else {
            float d = (p.y - hy) / max(1.0 - hy, 0.001);         // 0 at the wall, 1 at the panel bottom
            float depth = 1.0 / (0.12 + d);                      // large far away
            float line = max(0.35 * band(frac((p.x - 0.5) * depth * 0.55 + 0.5) - 0.5, 0.035 * (0.3 + d)),band(frac(depth * 0.9) - 0.5, 0.05));
            col = lerp(float3(0.16, 0.17, 0.20), float3(0.07, 0.08, 0.10), d);
            col += float3(0.16, 0.18, 0.22) * line * (1.0 - d * 0.6) * smoothstep(0.0, 0.25, d);   // grid fades into the wall line (no bright cone at the far centre)
            float haz = 1.0 - smoothstep(0.0, 0.012, p.y - hy);   // hazard line where the wall meets the floor
            float stripe = step(0.5, frac((p.x + (p.y - hy) * 6.0) * 24.0));
            col = lerp(col, lerp(float3(0.07, 0.055, 0.02), float3(0.45, 0.32, 0.05), stripe), haz);
        }
        // Soft key-light pool on the floor under the mech.
        float pool = exp(-dot(g * float2(1.0, 2.6), g * float2(1.0, 2.6)) * 9.0);
        col += float3(0.16, 0.17, 0.19) * pool * step(0.0001, uFrame.poolF.w);
        col *= lerp(0.55, 1.0, vig);
    }
    // Contact shadow: elliptical gaussian at the feet.
    float sh = 0.0;
    if (uFrame.poolF.z > 0.0001 && uFrame.poolF.w > 0.0001) {
        // On the picture's floor the shadow reaches from the front soles back to the rear foot (a shut-down mech crouches with one leg back).
        float2 e = (g + float2(0.0, hall != 0 ? 0.055 : 0.0)) / (uFrame.poolF.zw * (hall != 0 ? float2(1.25, 1.9) : 1.0));
        sh = exp(-dot(e, e) * 2.2);
    }
    col = lerp(col, float3(0.0), sh * 0.85);
    float a = lerp(0.90, 0.98, vig);
    a = max(a, sh * 0.85);
    output.oColor = float4(col, a);
    output.oGBuffer1 = float4(0.0);
    return output;
}

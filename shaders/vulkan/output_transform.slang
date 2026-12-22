// Display-domain seam. Mode 0 is the frozen SDR path.
// Slang port of output_transform.glsl (postprocess_visual.frag.slang only):
// the consuming entry passes its fragment coordinate in (GLSL read
// gl_FragCoord directly); u, applyTonemap and ignTriangle come from the
// includer, exactly as in the GLSL include order -- SLANG-CONVERT batch 02.
#include "hdr_transfer.slang"

[[vk::constant_id(0)]] const int OUTPUT_MODE = 0;
[[vk::constant_id(1)]] const bool OUTPUT_DITHER = true;

// ScreenGamma option: display-encoded scene colour ^ (1/gamma); p6.w == 1 (the default) skips the pow so default pixels are untouched.
float3 screenGamma(float3 c) { return u.p6.w != 1.0 ? pow(max(c, float3(0.0)), float3(u.p6.w)) : c; }

float3 outputTransform(float3 color, bool reconstructed, float4 fragCoord)
{
    if (OUTPUT_MODE == 0)
    {
        if (reconstructed) return clamp(color, 0.0, 1.0);
        color = applyTonemap(color);
        color = screenGamma(color);
        if (OUTPUT_DITHER) color = clamp(color + ignTriangle(floor(fragCoord.xy)) / 255.0, 0.0, 1.0);
        else color = clamp(color, 0.0, 1.0);
    }
    if (OUTPUT_MODE == 1 && !reconstructed)
    {
        color = screenGamma(color);
        color = float3(hdrDecode(max(color.r, 0.0)), hdrDecode(max(color.g, 0.0)), hdrDecode(max(color.b, 0.0)));
        float y = dot(color, float3(0.2126, 0.7152, 0.0722));
        if (y > 0.0) color *= hdrEetf(y, u.p1.y, u.p1.z) / y;
    }
    return color;
}

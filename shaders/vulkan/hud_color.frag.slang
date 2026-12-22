// HUD flat-color fragment shader (Slang port of hud_color.frag): passes the
// vertex color through; HDR_OPAQUE pins alpha to 1 in the non-blended HDR UI
// pipelines. Interface preserved exactly (location 0 in/out, spec constant
// id 0 bool) -- see SLANG-CONVERT batch 01.

[[vk::constant_id(0)]] const bool HDR_OPAQUE = false;

[shader("fragment")]
float4 main([[vk::location(0)]] float4 vColor) : SV_Target0
{
    float4 outColor = vColor;
    if (HDR_OPAQUE) outColor.a = 1.0;
    return outColor;
}

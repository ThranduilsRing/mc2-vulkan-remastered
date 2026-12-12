// WorldOverlayVert stores BGRA bytes. Only the view-projection prefix of the
// terrain frame is visible to this stage.
#define MC2_DEPTH_CONST static const
#include "../../include/terrain_depth_bias.hglsl"
#include "terrain_overlay_pc.slang"

struct OverlayFrame {
    row_major float4x4 worldToClipGL;
};
[[vk::binding(0, 0)]] ConstantBuffer<OverlayFrame> uT;

struct OverlayVertex {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 WorldPos;
    [[vk::location(1)]] float2 Texcoord;
    [[vk::location(2)]] float FogValue;
    [[vk::location(3)]] float4 Color;
};

[shader("vertex")]
OverlayVertex main([[vk::location(0)]] float3 a_worldPos,
                   [[vk::location(1)]] float2 a_uv,
                   [[vk::location(2)]] float a_fog,
                   [[vk::location(3)]] float4 a_color) {
    OverlayVertex result;
    result.WorldPos = a_worldPos;
    result.Texcoord = a_uv;
    result.FogValue = a_fog;
    result.Color = a_color.bgra;

    float4 clip4 = mul(transpose(uT.worldToClipGL), float4(a_worldPos, 1.0));
    if (pc._pad0 != 2) { // Mines have true terrain depth.
        clip4.z += OVERLAY_DEPTH_BIAS_REL * clip4.z;
        if (!(clip4.w > 0.0 && clip4.z >= 0.0 && clip4.z <= clip4.w))
            clip4 = float4(0.0, 0.0, -2.0, 1.0);
    }
    result.position = clip4;
    return result;
}

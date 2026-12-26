// Eye metres. The shared present image is bottom-up until the final blit.
struct CockpitPush {
    float4 lens;  // horizontal focal, vertical focal, near, far
    float4 toSun;
    float4 sun;
    float4 sky;
    float4 base;
    float4 emission;
};
[[vk::push_constant]] CockpitPush pc;

struct VSOut {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal;
    [[vk::location(1)]] float2 uv;
};

[shader("vertex")]
VSOut main([[vk::location(0)]] float3 pos, [[vk::location(1)]] float3 n, [[vk::location(2)]] float2 uv) {
    VSOut result;
    float nearZ = pc.lens.z, farZ = pc.lens.w;
    result.position = float4(-pos.x * pc.lens.x, pos.y * pc.lens.y,
                             (pos.z - nearZ) * farZ / (farZ - nearZ), pos.z);
    result.normal = n;
    result.uv = uv;
    return result;
}

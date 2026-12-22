// VK-PARITY-F3: Vulkan port of shaders/hdri_skybox.frag, frameFix==0 (the default
// matrix path the game uses: gamecam.cpp -> renderHdriSkybox(view, proj)).
// Math is verbatim: NDC -> view dir (invProj) -> world dir (invViewRot) -> optional
// sun-sync yaw about +Y -> Y-up equirect lookup. uvDebug / frameFix 1,2 are
// debug-only GL paths and are not ported.
// Slang port of hdri_sky.frag -- interface preserved exactly (set 0 binding 0
// sampler2D, location 0 in/out, 116-byte push constant) -- see SLANG-CONVERT
// batch 03.

[[vk::binding(0, 0)]] Sampler2D<float4> u_hdri;

// 116 bytes (<= 128 guaranteed push-constant budget). LOCKSTEP with
// vulkan_sky_island.cpp SkyPC.
struct SkyPC
{
    // `row_major` (Slang spelling) emits SPIR-V ColMajor storage here, matching
    // the GLSL mat4 layout; Slang reads the HLSL value as the transpose of the
    // GLSL matrix, so the GLSL transpose(M) * clip below is plain mul(M, clip)
    // (see motion_vectors.frag.slang).
    row_major float4x4 invProj;     // native row-vector matrix, column-major bytes
    float4  rotC0;       // inverse view rotation row 0 (xyz), red radiance scale (w)
    float4  rotC1;
    float4  rotC2;
    float skyYaw;
    float encode;   // ColourGrade day weight: 0 = linear light as before, 1 = sRGB encoded
};

[[vk::push_constant]]
SkyPC pc;

static const float PI = 3.14159265358979323846;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vNdc) : SV_Target0
{
    float4 clip = float4(vNdc, 1.0, 1.0);
    // Native camera matrices compose row vectors; GLSL multiplies columns.
    // GLSL transpose(pc.invProj) * clip: under the ColMajor storage above the
    // Slang value is already that transpose, so no transpose() call remains.
    float3 viewDir = mul(pc.invProj, clip).xyz;
    // GLSL: transpose(mat3(rotC0.xyz, rotC1.xyz, rotC2.xyz)) -- the mat3
    // constructor fills columns, then transpose() swaps them. Slang's
    // float3x3 constructor fills rows, so the same abstract matrix is the
    // plain row-fill of the rotC vectors (the transpose cancels the
    // constructor difference; no transpose() call remains).
    float3x3 invViewRot = float3x3(pc.rotC0.x, pc.rotC0.y, pc.rotC0.z,
                                   pc.rotC1.x, pc.rotC1.y, pc.rotC1.z,
                                   pc.rotC2.x, pc.rotC2.y, pc.rotC2.z);
    float3 worldDir = normalize(mul(invViewRot, viewDir));

    if (pc.skyYaw != 0.0) {
        float s = sin(pc.skyYaw);
        float c = cos(pc.skyYaw);
        worldDir = float3(worldDir.x * c - worldDir.z * s,
                          worldDir.y,
                          worldDir.x * s + worldDir.z * c);
    }

    float2 uv = float2(
        atan2(worldDir.z, worldDir.x) / (2.0 * PI) + 0.5,
        1.0 - (asin(clamp(worldDir.y, -1.0, 1.0)) / PI + 0.5)
    );
    // SH and visible sky share mission/night/ambient-key radiance. Scene exposure
    // belongs to the common composite, after sky and world have been combined.
    float3 radiance = float3(pc.rotC0.w, pc.rotC1.w, pc.rotC2.w);
    // atan() wraps at the +-PI seam, which would make the implicit derivative huge for one pixel column and pick the 1x1 mip there. Take the
    // u gradient from the shifted (continuous) copy of u when it is the smaller one.
    float2 gx = ddx(uv), gy = ddy(uv);
    float uShift = frac(uv.x + 0.5);
    if (abs(ddx(uShift)) < abs(gx.x)) gx.x = ddx(uShift);
    if (abs(ddy(uShift)) < abs(gy.x)) gy.x = ddy(uShift);
    float3 sky = u_hdri.SampleGrad(uv, gx, gy).rgb * radiance;
    if (pc.encode > 0.0) {
        // sRGB encode of the linear sky; no clamp and no shoulder (1.0 maps to 1.0, HDR output keeps its range).
        float3 a = max(sky, 0.0);
        float3 enc = (a <= 0.0031308) ? a * 12.92 : 1.055 * pow(a, 1.0 / 2.4) - 0.055;
        sky = lerp(sky, enc, pc.encode);
    }
    return float4(sky, 1.0);
}

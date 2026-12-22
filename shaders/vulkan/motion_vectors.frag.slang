// Camera motion by depth reprojection (docs/plans/2026-11-06-temporal-aa.md).
// Output 0: previousUV - currentUV in UV units on the unjittered grid; sky (reverse-Z
// depth 0) reprojects by view rotation only; zero on history reset (identity reprojection). The scene depth was drawn with the
// frame's render jitter jitterClip, so it is removed before reprojecting (plan: depth algebra).
// Output 1: reactive/transparency mask for the temporal consumer. Water is marked from the shared GBuffer1 alpha class
// (water_geom writes 0.875, terrain 1.0). Mechs/vehicles reject history via their object-vector coverage.
// Slang port of motion_vectors.frag -- interface preserved exactly (set 0
// bindings 0/1/2 sampler2D, locations 0 vec2 / 1 float out, 124-byte push
// constant) -- see SLANG-CONVERT batch 03.

[[vk::binding(0, 0)]] Sampler2D<float4> depthTex;
[[vk::binding(1, 0)]] Sampler2D<float4> objectMv;   // per-object vectors (mech island); (1e4, 1e4) = none
[[vk::binding(2, 0)]] Sampler2D<float4> sceneNormal;  // shared GBuffer1; .a = surface class

struct Params
{
    // Slang's HLSL `row_major` modifier on a buffer matrix emits SPIR-V
    // ColMajor storage -- the GLSL mat4 layout (verified against glslang on
    // this push block). Slang then reads the HLSL matrix value as the
    // transpose of the GLSL matrix, so the use below transposes it back.
    row_major float4x4 previousFromCurrentClip;
    float4 skyRowX;   // rotation-only reprojection rows (x, y, w) for depth-0 pixels
    float4 skyRowY;
    float4 skyRowW;
    float2 jitterClip;
    uint objectValid;   // bit 0 = objectMv was written this frame, bit 1 = sceneNormal is readable
};

[[vk::push_constant]]
Params u;

struct FSOut
{
    float2 Motion : SV_Target0;
    float Reactive : SV_Target1;
};

[shader("fragment")]
FSOut main([[vk::location(0)]] float2 TexCoord, float4 fragCoord : SV_Position)
{
    FSOut output;
    float depth = depthTex.Sample(TexCoord).r;
    float2 ndcU = TexCoord * 2.0 - 1.0 - u.jitterClip;
    float4 oldClip = mul(transpose(u.previousFromCurrentClip), float4(ndcU, depth, 1.0));
    float2 motion = oldClip.w > 0.0 ? 0.5 * oldClip.xy / oldClip.w + 0.5 - (TexCoord - 0.5 * u.jitterClip) : float2(0.0);
    if (depth == 0.0) {
        // Sky: a direction at infinity; only the view rotation moves it. skyRow* map (ndc, 0.5, 1) to
        // previous clip of the world direction through this pixel (translation dropped on the CPU).
        float4 v = float4(ndcU, 0.5, 1.0);
        float w = dot(u.skyRowW, v);
        motion = w > 0.0 ? 0.5 * float2(dot(u.skyRowX, v), dot(u.skyRowY, v)) / w + 0.5 - (TexCoord - 0.5 * u.jitterClip) : float2(0.0);
    }
    // GLSL mat4(1.0) equality is exact component equality (history reset).
    float4x4 m = u.previousFromCurrentClip;
    if (m._m00 == 1.0 && m._m01 == 0.0 && m._m02 == 0.0 && m._m03 == 0.0 &&
        m._m10 == 0.0 && m._m11 == 1.0 && m._m12 == 0.0 && m._m13 == 0.0 &&
        m._m20 == 0.0 && m._m21 == 0.0 && m._m22 == 1.0 && m._m23 == 0.0 &&
        m._m30 == 0.0 && m._m31 == 0.0 && m._m32 == 0.0 && m._m33 == 1.0) motion = float2(0.0);
    float reactive = 0.0;
    if ((u.objectValid & 1u) != 0u) {
        // Mechs and vehicles co-wrote their own vector under the same depth test; the sentinel marks every other pixel.
        float2 objectMotion = objectMv.Load(int3(int2(fragCoord.xy), 0)).xy;
        if (objectMotion.x < 1000.0) {
            motion = objectMotion;
            reactive = 1.0;   // moving units must not accumulate history
        } else {
            // Halo: the unit's cast shadow lands on static terrain that the camera vector calls unchanged, so history would
            // trail it. Taps mirror RenderCore::temporal::moverHaloTap (3 rings x 8 dirs, radii 8/20/40 render px).
            const float radii[3] = {8.0, 20.0, 40.0};
            uint tw, th;
            objectMv.GetDimensions(tw, th);
            int2 size = int2(tw, th);
            [unroll] for (int ring = 0; ring < 3; ++ring) {
                [unroll] for (int dir = 0; dir < 8; ++dir) {
                    float a = 6.2831853 * (float(dir) + ((ring & 1) != 0 ? 0.5 : 0.0)) / 8.0;
                    int2 p = clamp(int2(fragCoord.xy + radii[ring] * float2(cos(a), sin(a))), int2(0), size - 1);
                    if (objectMv.Load(int3(p, 0)).x < 1000.0) reactive = 0.7;
                }
            }
        }
    }
    if ((u.objectValid & 2u) != 0u) {
        float classA = sceneNormal.Load(int3(int2(fragCoord.xy), 0)).a;
        if (classA > 0.8 && classA < 0.95) reactive = max(reactive, 0.5);   // water
    }
    output.Motion = motion;
    output.Reactive = reactive;
    return output;
}

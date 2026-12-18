// VK-POST-SCREENFX-NATIVE-1 (rung 8.3) -- Vulkan port of shaders/cloud.frag
// (fullscreen procedural cloud-shadow pass, multiplicative DST_COLOR/ZERO onto
// the scene color).
//
// The shadow samples the same cloud coverage as the sky, projected from the
// visible surface onto the middle of the cloud layer toward the sun.
//   set=0,binding=0  sceneDepthTex -> sampler2D (SHARED full-res scene depth,
//                    depth-aspect view, NEAREST -- fog/ssao-native parity)
//   set=0,binding=1  CloudFxParams -> std140 UBO mirroring the GL uniforms.
//
// Matrix convention: inverseViewProj is uploaded by GL with a SINGLE
// glUniformMatrix4fv(GL_FALSE) of the column-major-stored CPU array (same
// upload as the SSAO path, gos_postprocess.cpp runCloudShadow) -> std140 mat4
// default column_major + raw memcpy on the CPU side reads the SAME bytes the
// GL shader reads. Do NOT qualify row_major (see ssao.frag N0 FIX note).
//
// Convention matches ssao.frag: reverse-Z, far=0 (sky ~0.0), TexCoord is the
// interpolated [0,1] screen UV from the fullscreen triangle (ssao.vert shape),
// no Y-flip needed (shared images are the very texels GL samples).
// Slang port of cloud_shadow.frag -- interface preserved exactly (location 0
// in/out, set 0 bindings 0/1) -- see SLANG-CONVERT batch 04. The `row_major`
// spelling on invViewProj emits the same ColMajor SPIR-V storage as GLSL's
// default mat4; Slang then reads the matrix as the GLSL transpose, so the
// reconstruction is mul(transpose(u.invViewProj), v) (docs/shaders-slang.md).
#include "include/cloud_field.slang"
#include "include/contact_shadow.slang"

[[vk::binding(0, 0)]] Sampler2D<float4> sceneDepthTex;

// std140 offsets (cross-checked offline by tools/check_ubo_layout.py label
// screenfx_cloud against the CPU POD in vulkan_post_screenfx_native.cpp):
//   invViewProj    @  0  (mat4, 64B, column-major raw bytes)
//   cloudScroll    @ 64  (vec2)
//   cloudThreshold @ 72  (vec2)
//   timeSec        @ 80
//   cloudScale     @ 84
//   cloudStrength  @ 88
//   cloudOctaves   @ 92  (int -- AMD uniform-uint crash trap, keep int)
//   cloudEnable    @ 96  (int)
//   cloudWaterElev @100  cloudWaterScale @104 (floats)
//   sunDirCloudH   @112  (vec4: xyz unit vector toward sun, Z-up; w cloud-base height wu)
//   fowParams      @128  fowCircles @144 (64 x vec4)
//   viewProj       @1168 (mat4, column-major raw bytes; LIGHTING-25 contact march)
//   contact        @1232 (vec4: x strength (0 = off), y ray length wu, z thickness wu, w unused)
struct CloudFxParams {
    row_major float4x4 invViewProj;
    float2  cloudScroll;
    float2  cloudThreshold;
    float timeSec;
    float cloudScale;
    float cloudStrength;
    int   cloudOctaves;
    int   cloudEnable;
    float cloudWaterElev;
    float cloudWaterScale;
    float4  sunDirCloudH;
    float4  fowParams;       // @128 x = circle count, y = strength, z = feather
    float4  fowCircles[64];  // @144 xy = world centre, z = radius (wu)
    row_major float4x4 viewProj;   // @1168 LIGHTING-25 contact shadows: projects the march back to the screen
    float4  contact;         // @1232 x = strength (0 = off, the shipped look), y = ray length wu, z = thickness wu
};

[[vk::binding(1, 0)]]
ConstantBuffer<CloudFxParams> u;

float3 reconstructWorldPos(float2 uv, float depth)
{
    float2 ndc_xy = uv * 2.0 - 1.0;
    // glClipControl(ZERO_TO_ONE): window depth and NDC z share [0,1]; pass through.
    float4 worldPos4 = mul(transpose(u.invViewProj), float4(ndc_xy, depth, 1.0));
    return worldPos4.xyz / worldPos4.w;
}

// Part-d contract: shafts call cloudCover(sunProject(p)) at marched points.
// sunProject: ground-plane position of the cloud-layer point on the ray from wp toward the sun.
float2 sunProject(float3 wp)
{
    float minSun = u.cloudEnable == 2 ? 0.03 : 0.2588;
    return wp.xy + u.sunDirCloudH.xy * ((cloudCenter - wp.z) / max(u.sunDirCloudH.z, minSun));
}

// 0 clear .. 1 covered. Reads only the UBO.
float cloudCover(float2 groundXY)
{
    float2 uv = groundXY * u.cloudScale + u.timeSec * u.cloudScroll;
    return cloudCoverage(uv, u.cloudThreshold, u.cloudOctaves);
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 TexCoord) : SV_Target0
{
    float depth = sceneDepthTex.Sample(TexCoord).r;
    // reverse-Z: far/cleared depth ~0.0 (sky/background). Leave it untouched.
    // The pass multiplies the scene color (DST_COLOR/ZERO): a factor of exactly 1.0 is the identity, so such a pixel is left unwritten.
    if (depth <= 0.0001) discard;

    float3 worldPos = reconstructWorldPos(TexCoord, depth);

    // Water pixels (depth-reconstructed z at the water plane) get the darkening scaled by cloudWaterScale.
    float factor = 1.0;
    if (u.cloudEnable != 0) {
        float k = worldPos.z < u.cloudWaterElev + 0.5 ? u.cloudWaterScale : 1.0;
        float sunWeight = u.cloudEnable == 2 ? smoothstep(0.02, 0.12, u.sunDirCloudH.z)
            * (1.0 - smoothstep(cloudCenter - cloudHalfHeight, cloudCenter + cloudHalfHeight, worldPos.z)) : 1.0;
        factor = 1.0 - k * u.cloudStrength * sunWeight * cloudCover(sunProject(worldPos));
    }
    // Fog of war: darken outside every home unit's visual range (sky skipped above).
    int fowN = int(u.fowParams.x);
    if (fowN >= 0 && u.fowParams.y > 0.0) {
        float cov = 0.0;
        for (int i = 0; i < fowN; ++i) {
            float4 c = u.fowCircles[i];
            cov = max(cov, 1.0 - smoothstep(c.z * (1.0 - u.fowParams.z), c.z, distance(worldPos.xy, c.xy)));
        }
        factor *= 1.0 - u.fowParams.y * (1.0 - cov);
    }
    // LIGHTING-25 contact shadows (default OFF: contact.x == 0). Only surfaces that face the sun lose light; the facet normal comes
    // from the depth derivatives (this pass reads no G-buffer normal). The darkening multiplies the lit pixel, like the cloud term.
    if (u.contact.x > 0.0) {
        float3 facet = cross(ddx(worldPos), ddy(worldPos));
        float facing = 1.0;
        if (dot(facet, facet) > 1e-12) {
            facet = normalize(facet);
            if (dot(facet, contactEye(u.invViewProj) - worldPos) < 0.0) facet = -facet;   // a visible surface faces the camera
            facing = saturate(dot(facet, u.sunDirCloudH.xyz) * 4.0);   // sun-away faces have no direct light to lose
        }
        uint depthW, depthH;
        sceneDepthTex.GetDimensions(depthW, depthH);
        float2 pixel = TexCoord * float2(float(depthW), float(depthH));
        float occ = contactShadowOcclusion(sceneDepthTex, u.viewProj, u.invViewProj, pixel, worldPos, u.sunDirCloudH.xyz,
                                           u.contact.y, u.contact.z);
        factor *= 1.0 - u.contact.x * facing * occ;
    }

    if (factor == 1.0) discard;
    return float4(float3(factor), 1.0);
}

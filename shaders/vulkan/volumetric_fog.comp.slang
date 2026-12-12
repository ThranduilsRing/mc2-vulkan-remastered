// The froxel grid holds the night fog's extinction only (A = one minus transmittance from the eye). The lamps'
// in-scatter is integrated per pixel in volumetric_fog.frag: a light term stored per froxel showed the grid's
// slices and columns as steps in the glow and the shafts.
// Native Slang port of volumetric_fog.comp -- interface preserved exactly (8x8 workgroup,
// set 0 binding 4 rgba16f storage image, set 1 terrain resources, set 0 froxel UBO) --
// see SLANG-CONVERT batch 06.
#define TERRAIN_OBJECT_RECEIVER 1
#include "include/terrain_frame_vk_set1.slang"
#include "include/fog_froxel.slang"
#include "include/fog_medium.slang"

[[vk::image_format("rgba16f")]]
[[vk::binding(4, 0)]]
RWTexture3D<float4> scattering;

// Retention: this pass reads only volume, uT, heights and scattering, but glslang keeps
// every terrain_frame_vk binding in the module (the C++ layout binds the same set-1
// terrain set for both fog passes). Name the rest through an exact identity -- (x < x)
// is false for every float including NaN, so keep is always 1.0 and opacity *= keep
// cannot change a texel (the batch-04/05 convention; docs/shaders-slang.md). Loads sit
// at texel/element 0 or read UBO fields / array lengths, in bounds for every resource.
float fogCompKeepUnused()
{
    float a = uEnv.sceneLight.x;
    float b = moverFrame.light.x;
    float c = moverShadowMap.Load(int3(0, 0, 0)).x;
    float d = u_colormap.Load(int3(0, 0, 0)).x;
    float e = u_cementArt.Load(int4(0, 0, 0, 0)).x;
    float f = float(uC_cementWordsF[0]);
    uint n1, s1, n2, s2, n3, s3;
    poolLights.GetDimensions(n1, s1);
    lightGridCells.GetDimensions(n2, s2);
    lightGridIndices.GetDimensions(n3, s3);
    float k = u_localShadowAtlas.Load(int3(0, 0, 0)).x;
    return (a < a || b < b || c < c || d < d || e < e || f < f || float(n1) < float(n1) ||
            float(n2) < float(n2) || float(n3) < float(n3) || k < k) ? 0.0 : 1.0;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 globalId : SV_DispatchThreadID)
{
    float keep = fogCompKeepUnused();
    int2 column = int2(globalId.xy);
    if (any(column >= volume.grid.xy)) return;
    float2 ndc = (float2(column) + 0.5) / float2(volume.grid.xy) * 2.0 - 1.0;
    float3 origin = fogWorldAt(ndc, 1.0);
    float3 ray = normalize(fogWorldAt(ndc, 0.5) - origin);
    float opacity = 0.0;
    scattering[uint3(uint2(column), 0u)] = float4(0.0);
    float previous = 0.0;
    for (int z = 1; z < volume.grid.z; ++z) {
        float fraction = float(z) / float(volume.grid.z - 1);
        float end = float(volume.grid.w) * fraction * fraction;
        float sigma = fogDensity(origin + ray * (0.5 * (previous + end)));
        opacity += (1.0 - opacity) * (1.0 - exp(-sigma * (end - previous)));
        scattering[uint3(uint2(column), uint(z))] = float4(0.0, 0.0, 0.0, opacity * keep);
        previous = end;
    }
}

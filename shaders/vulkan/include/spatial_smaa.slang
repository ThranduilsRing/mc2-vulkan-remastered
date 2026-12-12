// Reference SMAA 1x, medium preset. Display-encoded UNORM edges; no history, jitter or predication.
// Slang port of spatial_smaa.glsl: same push constant (16 bytes, metrics at offset 0),
// same presets, and the unchanged third-party SMAA.hlsl consumed through its
// SMAA_CUSTOM_SL porting layer (see SLANG-CONVERT batch 02).
struct AAParams
{
    float4 metrics;
};

[[vk::push_constant]]
AAParams aa;

#define SMAA_RT_METRICS aa.metrics
#define SMAA_PRESET_MEDIUM
#define SMAA_REPROJECTION 0
#define SMAA_PREDICATION 0
#define SMAA_CUSTOM_SL
#define SMAATexture2D(tex) Sampler2D<float4> tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(coord, 0.0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(coord, 0.0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(coord, 0.0, offset)
#define SMAASample(tex, coord) tex.Sample(coord)
#define SMAASamplePoint(tex, coord) tex.Sample(coord)
#define SMAASampleOffset(tex, coord, offset) tex.Sample(coord, offset)
#define SMAAGather(tex, coord) tex.Gather(coord, 0)
#define SMAA_FLATTEN
#define SMAA_BRANCH
#define mad(a, b, c) fma(a, b, c)
#include "../../../3rdparty/smaa/SMAA.hlsl"

// glsl_compat.slang -- the few GLSL semantics Slang spells differently, shared by the terrain Slang closure.
// WHY: the terrain shader family was ported from GLSL; these keep the ported arithmetic identical (mod() sign rule, texture size queries).
#ifndef MC2_GLSL_COMPAT_SLANG
#define MC2_GLSL_COMPAT_SLANG
#if defined(TERRAIN_COMPATIBILITY) || defined(MC2_TERRAIN_FRAME_VK_SET3_SLANG)
// Preserve GLSL mod at cell boundaries. A reciprocal multiply can cross a seam.
float glsl_mod(float x, float y) {
    return spirv_asm { result : $$float = OpFMod $x $y };
}
#else
float  glsl_mod(float x, float y) { return x - y * floor(x / y); }
#endif
float2 glsl_mod(float2 x, float y) { return x - y * floor(x / y); }
float2 glsl_mod(float2 x, float2 y) { return x - y * floor(x / y); }
float3 glsl_mod(float3 x, float y) { return x - y * floor(x / y); }
float3 glsl_mod(float3 x, float3 y) { return x - y * floor(x / y); }
float4 glsl_mod(float4 x, float y) { return x - y * floor(x / y); }
int2 texSize2D(Sampler2D<float4> s) { uint w, h; s.GetDimensions(w, h); return int2((int)w, (int)h); }
int3 texSize3D(Sampler2DArray<float4> s) { uint w, h, e; s.GetDimensions(w, h, e); return int3((int)w, (int)h, (int)e); }
int2 texSize2D(Sampler2DArray<float4> s) { return texSize3D(s).xy; }
int textureQueryLevels(Sampler2DArray<float4> s) { uint w, h, e, l; s.GetDimensions(0, w, h, e, l); return (int)l; }
int bufLength(StructuredBuffer<uint> b) { uint n, stride; b.GetDimensions(n, stride); return (int)n; }
// Plain component-zero gather, with no offset operand or ImageGatherExtended
// requirement on the compatibility path.
float4 terrainGatherRed(Sampler2D<float4> source, float2 uv) {
#if defined(TERRAIN_OVERLAY_RECEIVER) || defined(MC2_TERRAIN_FRAME_VK_SET1_SLANG) || defined(MC2_TERRAIN_FRAME_VK_SET3_SLANG)
    int component = 0;
    return spirv_asm { result : $$float4 = OpImageGather $source $uv $component };
#else
    return source.Gather(uv, 0);
#endif
}

// GLSL mat2/mat3 constructors fill column by column; Slang's fill row by row. Use mul(M, v) with these for GLSL's M * v.
float2x2 glsl_mat2(float a, float b, float c, float d) { return float2x2(a, c, b, d); }
float3x3 glsl_mat3(float a, float b, float c, float d, float e, float f, float g, float h, float i) { return float3x3(a, d, g, b, e, h, c, f, i); }
#endif

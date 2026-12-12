// VK mech pre-skin pass: skins every skinnable mech instance ONCE per frame so the depth, colour, shadow and preview vertex stages read finished
// positions instead of blending bones in each pass. One workgroup row (gl_WorkGroupID.y) is one job: a (node vertex range, bone base) pair; the
// x dimension chunks the range by 64 vertices. The output keeps the 40 B GpuMechVertex layout (pos 0, normalOct 12, uv 16, bone indices 24, weights 28,
// tangentOct 32, colour 36) so the consumers keep their vertex input state; the consumers skip the bone blend for an instance flagged PRESKINNED.
// mat4(row0..row3) is intentionally the transpose of the Stuff bone matrix (see mech_tier1.vert.slang): do NOT "fix" it. Output stays in Stuff space; the
// consumers apply the Stuff -> MC2 swizzle exactly as before.
// Native Slang port of mech_skin.comp -- interface preserved exactly (64x1x1
// workgroup, set 0 bindings 0..3, word layouts) -- see SLANG-CONVERT batch 09.
// The GLSL mat4(row0..row3) fills columns, so boneT here is
// transpose(float4x4(row0, row1, row2, row3)) (the HLSL constructor fills
// rows): mul(boneT, v) is the identical row-vector product, per component.
struct GpuMechBone { float4 row0, row1, row2, row3; };
struct SkinJob { uint srcFirst; uint count; uint dstFirst; uint boneBase; };

[[vk::binding(0, 0)]] StructuredBuffer<uint> uSrc;      // 10 words per vertex
[[vk::binding(1, 0)]] StructuredBuffer<GpuMechBone> uBones;
[[vk::binding(2, 0)]] StructuredBuffer<SkinJob> uJobs;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> uDst;

static const uint kWords = 10u;

float3 loadVec3(uint at) { return float3(asfloat(uSrc[at]), asfloat(uSrc[at + 1u]), asfloat(uSrc[at + 2u])); }
void storeVec3(uint at, float3 v) { uDst[at] = asuint(v.x); uDst[at + 1u] = asuint(v.y); uDst[at + 2u] = asuint(v.z); }

float2 unpackSnorm2x16(uint p)
{
    // GLSL.std.450 UnpackSnorm2x16, matching the original signed conversion.
    return spirv_asm { result : $$float2 = OpExtInst glsl450 60 $p };
}

float2 octEncode(float3 n) {
    n /= (abs(n.x) + abs(n.y) + abs(n.z));
    float2 e = n.xy;
    if (n.z < 0.0) e = (1.0 - abs(e.yx)) * float2(e.x >= 0.0 ? 1.0 : -1.0, e.y >= 0.0 ? 1.0 : -1.0);
    return e;
}

float4x4 boneMatrix(GpuMechBone bn) { return transpose(float4x4(bn.row0, bn.row1, bn.row2, bn.row3)); }

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 wgID : SV_GroupID, uint3 lid : SV_GroupThreadID) {
    spirv_asm { OpDecorate $uDst NonReadable };
    SkinJob job = uJobs[wgID.y];
    uint v = wgID.x * 64u + lid.x;
    if (v >= job.count) return;
    uint s = (job.srcFirst + v) * kWords;
    uint d = (job.dstFirst + v) * kWords;

    float3 pos = loadVec3(s);
    float2 ne = unpackSnorm2x16(uSrc[s + 3u]);   // octahedral normal, same decode as mech_tier1.vertex stage
    float3 nrm = float3(ne.xy, 1.0 - abs(ne.x) - abs(ne.y));
    if (nrm.z < 0.0) nrm.xy = (1.0 - abs(nrm.yx)) * float2(nrm.x >= 0.0 ? 1.0 : -1.0, nrm.y >= 0.0 ? 1.0 : -1.0);
    nrm = normalize(nrm);
    uint bi = uSrc[s + 6u];
    uint bw = uSrc[s + 7u];
    float4x4 boneT = float4x4(0.0);
    for (uint k = 0u; k < 4u; ++k) {
        float w = float((bw >> (8u * k)) & 255u) * (1.0 / 255.0);   // R8G8B8A8_UNORM
        if (w > 0.0) {
            GpuMechBone bn = uBones[((bi >> (8u * k)) & 255u) + job.boneBase];
            boneT += w * boneMatrix(bn);
        }
    }
    storeVec3(d, mul(boneT, float4(pos, 1.0)).xyz);
    float3 nr = mul((float3x3)boneT, nrm);
    float nl = length(nr);
    uDst[d + 3u] = (nl > 1e-6) ? packSnorm2x16(octEncode(nr / nl)) : uSrc[s + 3u];
    uDst[d + 4u] = uSrc[s + 4u];
    uDst[d + 5u] = uSrc[s + 5u];
    uDst[d + 6u] = uSrc[s + 6u];   // bone indices (byte 3 = tangent handedness) and weights pass through unchanged: the flagged consumers
    uDst[d + 7u] = uSrc[s + 7u];   // (mech_tier1/depth/shadow VS, RT mover) skip the blend; mech_tier1.vert re-blends them for the object motion vector
    // Tangent: the same octahedral decode the colour VS did, rotated by the blended bone, re-encoded.
    uint tw = uSrc[s + 8u];
    float2 te = unpackSnorm2x16(tw);
    float3 t = float3(te.xy, 1.0 - abs(te.x) - abs(te.y));
    if (t.z < 0.0) t.xy = (1.0 - abs(t.yx)) * float2(t.x >= 0.0 ? 1.0 : -1.0, t.y >= 0.0 ? 1.0 : -1.0);
    t = mul((float3x3)boneT, normalize(t));
    float tl = length(t);
    uDst[d + 8u] = (tl > 1e-6) ? packSnorm2x16(octEncode(t / tl)) : tw;
    uDst[d + 9u] = uSrc[s + 9u];
}

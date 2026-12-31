// Population records and the per-frame cull parameters, shared by the compute stages and the vegetation vertex shader.
// Native Slang twin of vegetation_structs.glsl -- see SLANG-CONVERT batch 07. Layouts identical:
// PackedVegInstance 16 B std430, VegRegion 32 B std430, VegParamsData 176 B std140 (CullParams).
// LOCKSTEP with mc2veg::GpuInstance / GpuRegion / CullParams in GameOS/gameos/vk_vegetation_state.h.
#ifndef MC2_VEGETATION_STRUCTS_SLANG
#define MC2_VEGETATION_STRUCTS_SLANG
struct PackedVegInstance { float2 xy; uint heightScale; uint appearance; }; // 16 B
struct VegInstance { float3 pos; float yaw; float scale; uint atlasFrame; float seed; };
// GLSL unpackHalf2x16 spelled with integer ops + one bitcast: slangc's f16tof32 would add
// Float16/Int16 capabilities the GLSL baseline does not carry (the warm gate fails closed on
// unlisted capabilities). Bit-exact for all 65536 half patterns (denormals/inf/NaN included;
// verified exhaustively offline -- see G:/mc2-proofs/slang-b07/results.txt).
uint vegHalfFloatBits(uint h) {
    uint sign = (h & 0x8000u) << 16u;
    uint exp = (h >> 10u) & 0x1fu;
    uint frac = h & 0x3ffu;
    if (exp == 0u) {
        if (frac == 0u) return sign;
        uint e = 0u;
        while ((frac & 0x400u) == 0u) { frac <<= 1u; e += 1u; }
        return sign | ((113u - e) << 23u) | ((frac & 0x3ffu) << 13u);
    }
    if (exp == 31u) return sign | (0xffu << 23u) | (frac << 13u);
    return sign | ((exp + 112u) << 23u) | (frac << 13u);
}
VegInstance unpackVegetation(PackedVegInstance p) {
    float2 hs = float2(asfloat(vegHalfFloatBits(p.heightScale & 0xffffu)), asfloat(vegHalfFloatBits(p.heightScale >> 16u)));
    return VegInstance(float3(p.xy, hs.x), float((p.appearance >> 16u) & 255u) * (6.28318530718 / 256.0),
                       hs.y, p.appearance >> 24u, asfloat(vegHalfFloatBits(p.appearance & 65535u)));
}
struct VegRegion { float4 sphere; uint first; uint last; uint pad0; uint pad1; };                    // 32 B
struct VegParamsData {
    float4 plane[4];    // clip-space frustum planes a,b,c,d (left,right,bottom,top), as the CPU loop built them
    float4 planeLen;    // |abc| per plane
    float4 clipRow;     // mvp[3], mvp[7], mvp[11], mvp[15]: clip w of a point
    float4 cam;         // camera chunk-space x,y,z ; MC2_VEG_MAX_DIST
    float4 misc;        // fadeStart, pixelScale, max(lightDirZ,0), time
    float4 grid;        // mapHalfWU, blockSideWU, 0, 0
    uint4 counts;       // regionCount, instanceCount, blockVisibilityCount, chunkSide
    uint4 flags;        // force-visible, unused, stock trim enabled, visible capacity
};

uint vegBlockIndex(VegInstance i, VegParamsData p) {
    int side = int(p.counts.w);
    if (side <= 0 || p.grid.y <= 0.0) return 0xffffffffu;
    int col = clamp(int((i.pos.x + p.grid.x) / p.grid.y), 0, side - 1);
    int row = clamp(int((-i.pos.y + p.grid.x) / p.grid.y), 0, side - 1);
    return uint(row * side + col);
}

// Projected card height in pixels (the cull's cover metric; the vertex stage widens sub-2 px field blades).
float vegPixels(VegInstance i, VegParamsData p) {
    // Field roles mark fringe draw outcomes, never population/LOD changes.
    uint role = (i.atlasFrame & 8u) != 0u ? 0u : (i.atlasFrame >> 4u) & 3u;
    float height = i.scale * (role == 3u ? 0.25 : role == 2u ? 0.6 : 1.0);
    float clipW = dot(p.clipRow, float4(i.pos, 1.0));
    return clipW <= 0.001 ? 0.0 : height * p.misc.y / clipW;
}

// One rank and one continuous scale, shared by the cull and draw. No alpha
// fade, frame-dependent noise or separate binary distance/population tests.
// Ground grass (MC2: flags.z = vertices per tuft, 0/1 = the card modes): tufts thin out with distance. Full to
// kGrassNearWU, then an inverse-square share survives (the draw widens those), gone at kGrassEndWU.
static const float kGrassNearWU = 1600.0, kGrassFadeWU = 3400.0, kGrassEndWU = 5200.0;
bool vegIsTuft(VegInstance i, VegParamsData p) { return p.flags.z > 1u && (i.atlasFrame & 192u) != 192u; }
float vegLodScale(VegInstance i, VegParamsData p) {
    // The cooked map-cell population is the world budget. Keep its full density;
    // the persistent seed supplies the rank, independent of the camera.
    const float density = 1.0;
    float rank = frac(i.seed * 17.371 + 0.137);
    if (vegIsTuft(i, p)) {
        float d = max(distance(i.pos, p.cam.xyz), 1.0);
        float share = min(1.0, (kGrassNearWU / d) * (kGrassNearWU / d)) * (1.0 - smoothstep(kGrassFadeWU, kGrassEndWU, d));
        // A tuft near the threshold is short, not switched: it shrinks to nothing as the camera leaves.
        // Every tuft starts from full height at kGrassNearWU, also one whose rank is close to 1.
        return saturate((share - rank) / min(0.3 * share + 0.0001, 1.0 - rank));
    }
    return rank < density ? 1.0 : 0.0;
}
#endif

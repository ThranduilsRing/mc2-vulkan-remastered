// TERRAIN-CLIFF-DISPLACE S1 (gate MC2_TERRAIN_CLIFF_DISPLACE, default on, amplitude 60): real vertex relief on impassable cliffs.
// LOD0 blocks near the camera that hold relief cells draw a dense mesh (visualMode 3, GameOS/gameos/terrain_cliff_dense_mesh.h): every fine
// cell of a quad with a relief cell is split D x D (D = 4: 8 wu a vertex; D = 2 past the UINT16 vertex limit). The vertex shader places each vertex
// on the block's own fine surface (stitched and geomorphed as the fine mesh is, the fine mesh's diagonal) and pushes it OUT along the macro normal by
// amp * w * h, h = the cliff scan height crApply shades (layer 2 alpha, hex-tiled triplanar), w = smoothstep(0, 24, foot distance) * corner mix *
// distance fade * crApply's rock slope weight. The foot distance (wu to the nearest cell without relief: walkable ground, road, cement, building, tree) rides in the vertex; the
// corner mix is the block's four 6-bit weights in the visualMode word (they fall to 0 with the block's own detail level and at a neighbour's).
// v_worldPos stays undisplaced, so shadows, fog and material lookups are unchanged; the vertex shader hands the used weight on (v_cliffShare) and the
// fragment shader scales the cliff POM depth by 1 - share so the relief is not counted twice. The amplitude rides in the frame UBO's unused
// _csmPad0 word (float bits; 0 = off). Shared by terrain_tier1.vert.slang (CLIFF_DISPLACE_VS: needs uT, hiresNearHeight, terrainMorphH, hiresSurfaceHeight,
// hiresFineAt, hexTileGrad, u_concreteDetail and TERRAIN_DEPTH_FUDGE declared first) and terrain_cliff_material.slang (both terrain fragment shaders,
// which also read crTerrainCliff and need u_macroGradient). Needs mc2ToRender.
#ifndef MC2_TERRAIN_CLIFF_DISPLACE_SLANG
#define MC2_TERRAIN_CLIFF_DISPLACE_SLANG
#include "terrain_cliff_math.slang"   // cliffRockWeight
#include "terrain_cliff_skin.slang"   // cliff skin (GroundRockLook bit 64)

#define CR_TS uT.normalCliffPeriod
static const float CLIFF_DISPLACE_R = 3500.0;      // LOCKSTEP-MIRROR: kCliffDisplaceRadius (GameOS/gameos/vulkan_terrain_island_run.cpp)
static const float CLIFF_DISPLACE_FADE = 600.0;    // distance fade band inside R

float cliffDisplaceAmp() { return max(asfloat(uT._csmPad0), 0.0); }

// Horizontal distance (the patch sort metric), 0 at R.
float cliffDisplaceDistFade(float2 xy) {
    float2 cam = mc2ToRender(uT.cameraPosMC2.xyz).xy;
    return 1.0 - smoothstep(CLIFF_DISPLACE_R - CLIFF_DISPLACE_FADE, CLIFF_DISPLACE_R, length(xy - cam));
}

#ifndef CLIFF_DISPLACE_VS
// Terrain-only MOVE rule (EditorData_save.cpp); object footprints never select rock. Fragment shaders only.
float crTerrainCliff(float2 xy) {
    float2 q = float2(xy.x + uT.halfMap, uT.halfMap - xy.y) / 128.0 - 0.5;
    q = clamp(q, 0.0, float(uT.mapSide - 2));
    float2 f = smoothstep(float2(0.0), float2(1.0), frac(q));
    // The gradient texture has a one-vertex border. Gather the four raw
    // flags so the transition retains its smoothstep weights.
    float4 cliff = u_macroGradient.GatherAlpha((floor(q) + 2.0) / float(uT.mapSide + 2));   // GLSL textureGather(.., 3): Slang's Gather(uv, 3) would be an offset on the RED channel
    return lerp(lerp(cliff.w, cliff.z, f.x), lerp(cliff.x, cliff.y, f.x), f.y);
}
#endif

#ifdef CLIFF_DISPLACE_VS
// Height of the block's own surface at block-local fine lattice point q: stitched to a coarser neighbour's edge and geomorphed as the fine mesh draws it.
float cliffBaseCorner(TerrainPatchRec uP, int2 q) {
    int fx, fy;
    return terrainMorphH(uP, hiresNearHeight(uP, q, true, fx, fy), q, true);
}

// Surface height at the dense lattice position lo (1/D fine units, block-local), with the fine mesh's diagonal (trbl = split TR-BL). A vertex on the
// fine lattice (every block-edge vertex is one) returns that one corner height unmixed, so it equals the neighbour's and the skirt's bit for bit.
float cliffDenseBaseH(TerrainPatchRec uP, int2 lo, int D, bool trbl) {
    if ((lo.x % D) == 0 && (lo.y % D) == 0) return cliffBaseCorner(uP, lo / D);
    int2 c = min(lo / D, int2(uP.quadCountX, uP.quadCountY) * 4 - 1);
    float2 uv = float2(lo - c * D) / float(D);
    float tl = cliffBaseCorner(uP, c), tr = cliffBaseCorner(uP, c + int2(1, 0));
    float bl = cliffBaseCorner(uP, c + int2(0, 1)), br = cliffBaseCorner(uP, c + int2(1, 1));
    if (trbl) return (uv.x + uv.y <= 1.0) ? tl + (tr - tl) * uv.x + (bl - tl) * uv.y
                                          : br + (bl - br) * (1.0 - uv.x) + (tr - br) * (1.0 - uv.y);
    return (uv.y >= uv.x) ? tl + (br - bl) * uv.x + (bl - tl) * uv.y : tl + (tr - tl) * uv.x + (br - tr) * uv.y;
}

// Macro normal: central differences of the fine heights (32 wu apart) at the cell corners, bilinear inside the cell. Fine y runs south (-Y).
float2 cliffFineGrad(int fx, int fy) {
    return float2(hiresFineAt(fx + 1, fy) - hiresFineAt(fx - 1, fy), hiresFineAt(fx, fy + 1) - hiresFineAt(fx, fy - 1)) / 64.0;
}
float3 cliffDisplaceNormal(int2 c, float2 uv) {
    float2 g = lerp(lerp(cliffFineGrad(c.x, c.y), cliffFineGrad(c.x + 1, c.y), uv.x),
                    lerp(cliffFineGrad(c.x, c.y + 1), cliffFineGrad(c.x + 1, c.y + 1), uv.x), uv.y);
    return normalize(float3(-g.x, g.y, 1.0));
}

// The cliff scan height crApply shades (layer 2 alpha, same planes and hex tiling), filtered to the vertex spacing (world units).
float cliffDisplaceHeight(float3 wp, float3 n, float spacing) {
    float3 w = abs(n); w *= w; w *= w; w /= (w.x + w.y + w.z + 1e-5);
    float2 g = float2(spacing / CR_TS, 0.0);
    float h = 0.0, used = 0.0;
    for (int i = 0; i < 3; ++i) {
        if (w[i] < 0.05) continue;
        float2 uv = (i == 0 ? float2(wp.y, -wp.z) : i == 1 ? float2(wp.x, -wp.z) : float2(wp.x, -wp.y)) / CR_TS;
        h += hexTileGrad(u_concreteDetail, 2.0, uv, g, g.yx, HEX_ROT_CLIFF, false, float4(0.5)).a * w[i];
        used += w[i];
    }
    return h / max(used, 1e-4);
}

// The block's relief fraction at uv (0..1 over the block): the bilinear mix of the four 6-bit corner weights of the visualMode word (NW, NE, SW, SE),
// mixed as 0-63 and divided by 63 last; the blend is exact at the ends, so both blocks of a shared edge get the same value along it.
float cliffCornerW(TerrainPatchRec uP, float2 uv) {
    float nw = float((uP.visualMode >> 8) & 63), ne = float((uP.visualMode >> 14) & 63);
    float sw = float((uP.visualMode >> 20) & 63), se = float((uP.visualMode >> 26) & 63);
    float top = nw * (1.0 - uv.x) + ne * uv.x, bottom = sw * (1.0 - uv.x) + se * uv.x;
    return (top * (1.0 - uv.y) + bottom * uv.y) / 63.0;
}

// Clip position of a visualMode-3 vertex. lo = 1/D fine units (x bit 14 = inside a fine cell split TR-BL; y bits 10-15 = foot distance in wu, 0-63).
// share = the weight the relief really used (for the parallax), scaled to the parallax depth the relief replaces.
#include "terrain_erosion_plane.slang"
float4 cliffDenseClip(TerrainPatchRec uP, int2 loRaw, out float3 worldPos, out float share) {
    int D = max((uP.visualMode >> 4) & 15, 1);
    bool trbl = (loRaw.x & 0x4000) != 0;
    int2 lo = int2(loRaw.x & 0x3FFF, loRaw.y & 1023);
    const float ramp = 126.0;   // LOCKSTEP-MIRROR: kCliffReliefRampWu (terrain_cliff_dense_mesh.h); the stored distance counts 2 wu a step
    float d = float((loRaw.y >> 10) & 63) * 2.0;
    float2 lf = float2(lo) / float(D);
    float2 ext = float2(uP.quadCountX, uP.quadCountY) * 4.0;
    int maxF = (uT.mapSide - 1) * 4;
    float2 p = clamp(float2(uP.blockOriginX, uP.blockOriginY) * 4.0 + lf, 0.0, float(maxF));
    int2 c = min(int2(floor(p)), int2(maxF - 1));
    float2 uv = p - float2(c);
    worldPos = float3(p.x * 32.0 - uT.halfMap, uT.halfMap - p.y * 32.0, cliffDenseBaseH(uP, lo, D, trbl));
    // TERRAIN-AMPLIFY-LAB: the stored 4 wu detail displaces the vertex AND its reported world position (the fragment's triangle normal and height read it);
    // same function on both sides of a block edge: no crack; every quad touching a non-zero delta is dense.
    // The stored value is a distance ALONG the surface normal (flat ground: straight up as before; a steep face: out of the face, so a height map is not asked
    // to hold a wall and the shapes do not smear down the fall line). The offline plan view was compressed along the fall line to match.
    {
        const float3 nn = cliffDisplaceNormal(c, uv);
        // Out of a steep face a vertex moves sideways by delta * |n.xy|: capped at 40 wu (a cliff sheet moves a face out by up to 37; was 8, two lattice steps) so neighbours never cross.
        const float lim = 40.0 / max(length(nn.xy), 0.001);
        if (eroVertical()) worldPos.z += clamp(eroDeltaBilinear(worldPos.xy) * cliffDisplaceDistFade(worldPos.xy), -400.0, 400.0);
        else worldPos += nn * clamp(eroDeltaBilinear(worldPos.xy) * cliffCornerW(uP, lf / ext) * cliffDisplaceDistFade(worldPos.xy), -lim, lim);
    }
    float3 pos = worldPos;
    share = 0.0;
    float amp = cliffDisplaceAmp();
    float w = smoothstep(0.0, ramp, d) * cliffCornerW(uP, lf / ext) * cliffDisplaceDistFade(worldPos.xy);
    if (amp > 0.0 && w > 0.0 && heightsFine[eroPlaneBase()] < 0.5) {   // the stored 4 wu detail replaces the rock scan push
        float3 n = cliffDisplaceNormal(c, uv);
        // A flagged quad (128 wu) also holds the flat ground at the cliff's foot and top. crApply paints rock by slope, so only what it paints as
        // rock is pushed; the flat part would rise straight up and stand before the cliff as sand-coloured peaks.
        w *= cliffRockWeight(n.z);
        bool onEdge = lf.x == 0.0 || lf.y == 0.0 || lf.x == ext.x || lf.y == ext.y;   // one height filter on both sides of a block edge, whatever D they use
        float push = amp * w * cliffDisplaceHeight(worldPos, n, onEdge ? 32.0 : 32.0 / float(D));
        // Never overhang past the middle of the nearest cell a unit can stand on (21 wu): the push moves a vertex sideways by push * |n.xy|.
        push = min(push, (d + 21.0) / max(length(n.xy), 0.001));
        pos += n * push;
        share = w * min(amp / 12.0, 1.0);   // 12 = MATV_CLIFF_POM_DEPTH
    }
    if (cliffSkinOn()) {   // CLIFF SKIN relief: 8 wu of the scan height along the macro normal, foot blend 20 wu; v_worldPos (the texture coordinates) stays put
        float3 n = cliffDisplaceNormal(c, uv);
        float sw = cliffSkinWeight(n.z) * cliffCornerW(uP, lf / ext) * cliffDisplaceDistFade(worldPos.xy) * smoothstep(0.0, 20.0, d);
        if (sw > 0.0) {
            float push = 8.0 * (cliffSkinHeight(worldPos, n.xy, 32.0 / float(D)) - 0.5) * sw;
            if (push > 0.0) push = min(push, (d + 21.0) / max(length(n.xy), 0.001));
            pos += n * push;
        }
    }
    float4 cl = mul(transpose(uT.worldToClipGL), float4(pos, 1.0));
    cl.z += 2.0 * TERRAIN_DEPTH_FUDGE * cl.w;   // FUDGE=0 -> no-op (lockstep with the coarse path)
    return cl;
}
#endif

#endif  // MC2_TERRAIN_CLIFF_DISPLACE_SLANG

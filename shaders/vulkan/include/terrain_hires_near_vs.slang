// TERRAIN-HIRES-NEAR-1: mode-1 (LOD0) terrain vertex at the 4x visual-height bake density.
// Shared by terrain_tier1.vert.slang and terrain_tier1_skirt.vert.slang. Needs, declared before the
// include: uT (frame UBO), sampleH(), heightsFine[], TERRAIN_DEPTH_FUDGE.
//
// Local offsets are in FINE units (the C++ side builds the patch mesh at 4*quadCount).
// Coarse vertices (fine coords divisible by 4) land on hiresCornerH(), the exact height a
// mode-2 (coarser band) vertex Z-swaps to, so LOD0 and the far bands share their corners.
// Edges stitched to a coarser neighbour (edgeStitch byte Sc, in coarse units) are linear
// between those corner heights, matching the neighbour's straight edge: no cracks.

#include "../terrain/terrain_cliff_surface.slang"
float hiresBlendW() { return clamp(uT.visualDisplaceFar, 0.0, 1.0); }
float hiresEdgeW(int fx, int fy) {
    int maxF = (uT.mapSide - 1) * 4;
    int d = min(min(fx, fy), min(maxF - fx, maxF - fy));
    return clamp(float(d) * 0.125, 0.0, 1.0);
}
float hiresFineAt(int fx, int fy) {
    // Fine vertices are clamped to [0, (mapSide-1)*4] = [0, visualSide-1].
    // Only cliffFineGrad steps beyond them, by one into the baked apron.
    // The fragment path can probe farther, but inlining its nine-tap
    // fallback here duplicated unreachable code at every corner and stitch.
    int side = uT.visualSide;
    return heightsFine[3 * side * side + (fy + 1) * (side + 2) + fx + 1];
}
float hiresCornerH(int cx, int cy) {
    cx = clamp(cx, 0, uT.mapSide - 1);
    cy = clamp(cy, 0, uT.mapSide - 1);
    return lerp(sampleH(cx, cy), hiresFineAt(cx * 4, cy * 4), hiresBlendW() * hiresEdgeW(cx * 4, cy * 4));
}
float hiresSurfaceHeight(int fx, int fy) {
    int cx = min(fx / 4, uT.mapSide - 2), cy = min(fy / 4, uT.mapSide - 2);
    float u = float(fx - cx * 4) * 0.25, v = float(fy - cy * 4) * 0.25;
    float h00 = sampleH(cx, cy), h10 = sampleH(cx + 1, cy);
    float h01 = sampleH(cx, cy + 1), h11 = sampleH(cx + 1, cy + 1);
    float hc = (v >= u) ? h00 + (h11 - h01) * u + (h01 - h00) * v
                        : h00 + (h10 - h00) * u + (h11 - h10) * v;
    return lerp(hc, hiresFineAt(fx, fy), hiresBlendW() * hiresEdgeW(fx, fy));
}

float hiresNearHeight(TerrainPatchRec uP, int2 lo, bool stitch, out int fx, out int fy) {
    int maxF = (uT.mapSide - 1) * 4;
    fx = clamp(uP.blockOriginX * 4 + lo.x, 0, maxF);
    fy = clamp(uP.blockOriginY * 4 + lo.y, 0, maxF);
    if (stitch && uP.edgeStitch != 0) {
        int qx = uP.quadCountX * 4, qy = uP.quadCountY * 4;
        int Sc = 0, along = 0;
        bool alongX = true;
        if      (lo.y == 0  && ((uP.edgeStitch)       & 0xFF) > 0) { Sc = (uP.edgeStitch)       & 0xFF; along = lo.x; alongX = true;  }
        else if (lo.y == qy && ((uP.edgeStitch >> 8)  & 0xFF) > 0) { Sc = (uP.edgeStitch >> 8)  & 0xFF; along = lo.x; alongX = true;  }
        else if (lo.x == 0  && ((uP.edgeStitch >> 16) & 0xFF) > 0) { Sc = (uP.edgeStitch >> 16) & 0xFF; along = lo.y; alongX = false; }
        else if (lo.x == qx && ((uP.edgeStitch >> 24) & 0xFF) > 0) { Sc = (uP.edgeStitch >> 24) & 0xFF; along = lo.y; alongX = false; }
        int ScF = Sc * 4;
        if (ScF > 0 && (along % ScF) != 0) {
            int   c0 = (along / ScF) * Sc;
            int   c1 = min(c0 + Sc, alongX ? uP.quadCountX : uP.quadCountY);   // partial edge: mc2lod::edgeHeight
            float t  = float(along - c0 * 4) / float((c1 - c0) * 4);
            if (alongX) {
                int cy = uP.blockOriginY + lo.y / 4;
                return lerp(hiresCornerH(uP.blockOriginX + c0, cy), hiresCornerH(uP.blockOriginX + c1, cy), t);
            }
            int cx = uP.blockOriginX + lo.x / 4;
            return lerp(hiresCornerH(cx, uP.blockOriginY + c0), hiresCornerH(cx, uP.blockOriginY + c1), t);
        }
    }
    return hiresSurfaceHeight(fx, fy);
}

// terrain-sse-lod-2 geomorph. uP.morph = 4x6-bit corner weights (NW bits 0-5, NE 6-11,
// SW 12-17, SE 18-23) + the next coarser level's stride in coarse cells (bits 24-31).
// Corners next to a stitched, skirted, off-map or differently-levelled block carry 0, so
// those edges never move; a shared same-level edge interpolates the same two corner
// weights from both sides.
float terrainMorphW(TerrainPatchRec uP, float2 uv) {
    float nw = float(uP.morph & 63), ne = float((uP.morph >> 6) & 63);
    float sw = float((uP.morph >> 12) & 63), se = float((uP.morph >> 18) & 63);
    return lerp(lerp(nw, ne, uv.x), lerp(sw, se, uv.x), uv.y) / 63.0;
}

// Coarse-vertex height the next coarser level draws: the Z-swapped corner when displaced
// (mode 1/2), else the coarse height field (mode 0).
float terrainParentCornerH(int cx, int cy, bool disp) {
    return disp ? hiresCornerH(cx, cy) : sampleH(cx, cy);
}

// Height of the stride-TF TL-BR parent surface at block-local fine position loF (block is
// qxF x qyF fine cells; fine = 4 per coarse cell; parent vertices are multiples of TF).
// Mirrors mc2lod::parentSurfaceHeight (terrain_lod_rules.h, doctested).
float terrainParentH(TerrainPatchRec uP, int2 loF, int qxF, int qyF, int TF, bool disp) {
    int x0 = (loF.x / TF) * TF, y0 = (loF.y / TF) * TF;
    if (x0 >= qxF) x0 = ((qxF - 1) / TF) * TF;
    if (y0 >= qyF) y0 = ((qyF - 1) / TF) * TF;
    int x1 = min(x0 + TF, qxF), y1 = min(y0 + TF, qyF);
    float u = float(loF.x - x0) / float(x1 - x0), v = float(loF.y - y0) / float(y1 - y0);
    int bx = uP.blockOriginX, by = uP.blockOriginY;
    float tl = terrainParentCornerH(bx + x0 / 4, by + y0 / 4, disp), tr = terrainParentCornerH(bx + x1 / 4, by + y0 / 4, disp);
    float bl = terrainParentCornerH(bx + x0 / 4, by + y1 / 4, disp), br = terrainParentCornerH(bx + x1 / 4, by + y1 / 4, disp);
    return (u >= v) ? tl + u * (tr - tl) + v * (br - tr) : tl + v * (bl - tl) + u * (br - bl);
}

// Geomorphed height of a vertex at block-local fine position loF.
float terrainMorphH(TerrainPatchRec uP, float h, int2 loF, bool disp) {
    int T = (uP.morph >> 24) & 0xFF;
    if (T <= 0) return h;
    int qxF = uP.quadCountX * 4, qyF = uP.quadCountY * 4;
    float w = terrainMorphW(uP, float2(loF) / float2(qxF, qyF));
    return w > 0.0 ? lerp(h, terrainParentH(uP, loF, qxF, qyF, T * 4, disp), w) : h;
}

// Clip position of a mode-1 vertex; `drop` pulls skirt bottoms below the surface.
float4 hiresNearClip(TerrainPatchRec uP, int2 lo, bool stitch, float drop, out float3 worldPos) {
    int fx, fy;
    float h = terrainMorphH(uP, hiresNearHeight(uP, lo, stitch, fx, fy), lo, true) - drop;
    worldPos = float3(float(fx) * 32.0 - uT.halfMap, uT.halfMap - float(fy) * 32.0, h);
    float4 c = mul(transpose(uT.worldToClipGL), float4(worldPos, 1.0));
    c.z += 2.0 * TERRAIN_DEPTH_FUDGE * c.w;   // FUDGE=0 -> no-op (lockstep with the coarse path)
    return c;
}

// Skirt bottoms use the coarse height even on displaced or stitched patches.
float coarseHeight(TerrainPatchRec uP, int2 localOffset, bool top, out int mapX, out int mapY) {
    mapX = clamp(uP.blockOriginX + localOffset.x, 0, uT.mapSide - 1);
    mapY = clamp(uP.blockOriginY + localOffset.y, 0, uT.mapSide - 1);
    float h  = sampleH(mapX, mapY);

    int Sc = 0, along = 0;
    bool alongX = true;
    bool stitched = false;
    int c0 = 0, c1 = 0;
    if (top && uP.edgeStitch != 0) {
        if      (localOffset.y == 0             && ((uP.edgeStitch)       & 0xFF) > 0) { Sc = (uP.edgeStitch)       & 0xFF; along = localOffset.x; alongX = true;  }
        else if (localOffset.y == uP.quadCountY && ((uP.edgeStitch >> 8)  & 0xFF) > 0) { Sc = (uP.edgeStitch >> 8)  & 0xFF; along = localOffset.x; alongX = true;  }
        else if (localOffset.x == 0             && ((uP.edgeStitch >> 16) & 0xFF) > 0) { Sc = (uP.edgeStitch >> 16) & 0xFF; along = localOffset.y; alongX = false; }
        else if (localOffset.x == uP.quadCountX && ((uP.edgeStitch >> 24) & 0xFF) > 0) { Sc = (uP.edgeStitch >> 24) & 0xFF; along = localOffset.y; alongX = false; }
        stitched = Sc > 0 && (along % Sc) != 0;
        if (stitched) {
            c0 = (along / Sc) * Sc;
            c1 = min(c0 + Sc, alongX ? uP.quadCountX : uP.quadCountY);   // partial edge: mc2lod::edgeHeight
            float t  = float(along - c0) / float(c1 - c0);
            float h0, h1;
            if (alongX) {
                int fy = uP.blockOriginY + localOffset.y;
                h0 = sampleH(uP.blockOriginX + c0, fy);
                h1 = sampleH(uP.blockOriginX + c1, fy);
            } else {
                int fx = uP.blockOriginX + localOffset.x;
                h0 = sampleH(fx, uP.blockOriginY + c0);
                h1 = sampleH(fx, uP.blockOriginY + c1);
            }
            h = lerp(h0, h1, t);
        }
    }

    // Far displacement follows the same stitched edge, including partial cells.
    if (top && uP.visualMode == 2) {
        int u_visualSide = uT.visualSide;
        float u_visualDisplaceFar = uT.visualDisplaceFar * hiresEdgeW(mapX * 4, mapY * 4);  // TERRAIN-HIRES-NEAR-1 map-border fade
        float hv;
        int fxV, fyV;
        if (stitched) {
            float t2 = float(along - c0) / float(c1 - c0);
            float hv0, hv1;
            if (alongX) {
                int fyC = uP.blockOriginY + localOffset.y;
                fxV = clamp((uP.blockOriginX + c0) * 4, 0, u_visualSide - 1);
                int fyVc = clamp(fyC * 4, 0, u_visualSide - 1);
                hv0 = hiresFineAt(fxV, fyVc);
                int fxV1 = clamp((uP.blockOriginX + c1) * 4, 0, u_visualSide - 1);
                hv1 = hiresFineAt(fxV1, fyVc);
            } else {
                int fxC = uP.blockOriginX + localOffset.x;
                int fxVc = clamp(fxC * 4, 0, u_visualSide - 1);
                int fyV0 = clamp((uP.blockOriginY + c0) * 4, 0, u_visualSide - 1);
                hv0 = hiresFineAt(fxVc, fyV0);
                int fyV1 = clamp((uP.blockOriginY + c1) * 4, 0, u_visualSide - 1);
                hv1 = hiresFineAt(fxVc, fyV1);
            }
            hv = lerp(hv0, hv1, t2);
        } else {
            //PORT-BEGIN:visualDisplaceFar
            fxV = clamp(mapX * 4, 0, u_visualSide - 1);
            fyV = clamp(mapY * 4, 0, u_visualSide - 1);
            hv = hiresFineAt(fxV, fyV);
        }
        h = lerp(h, hv, clamp(u_visualDisplaceFar, 0.0, 1.0));
        //PORT-END:visualDisplaceFar
    }
    return h;
}

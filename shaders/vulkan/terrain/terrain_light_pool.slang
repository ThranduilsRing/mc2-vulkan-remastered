#include "glsl_compat.slang"
#ifndef __TERRAIN_LIGHT_POOL_HGLSL__
#define __TERRAIN_LIGHT_POOL_HGLSL__

#include "light_pool_attenuation.slang"

// VK-PARITY-TERRAIN-2: the terrain night light-pool loop (NIGHT-LIGHT-POOLS-1..4,
// LIGHT-CLUSTER-PERF-1 grid, MOVER-CONTACT-SHADOW-1) without a cement-wide glow,
// shared VERBATIM by the GL LOD-chunk frag (shaders/terrain_lod_chunk.frag) and the
// VK terrain tier-1 frags (shaders/vulkan/terrain_tier1{,_skirt}.frag). One body,
// two backends: the math cannot drift.
//
// The INCLUDER must declare, before including this file:
//   struct PoolLight { ... }            (48B std430, lockstep with
//                                        gos_terrain_lighting.h GpuTerrainLight)
//   poolLights[]       (PoolLight)      GL binding 28 / VK set0 binding 11
//   lightGridCells[]   (uint2)          GL binding 29 / VK set0 binding 12
//   lightGridIndices[] (uint)           GL binding 30 / VK set0 binding 13
// All knobs arrive as parameters (GL passes its uniforms, VK its UBO fields), so the
// include itself declares no uniforms and no bindings.
//
// NOTE: bare float/vec types only — no PREC qualifier.
//
// CPU-side light SHAPE (LIGHT-REALISM-1 spill/core reshape, CONE-SPILL-POLICY-1,
// LIGHT-POOL-VIS-GATE-1, mover flag) is applied by the producer
// (gos_terrain_lighting.cpp PackAndDispatch) into the packed pool, so both
// backends consume the same reshaped lights.

// Returns the ADDITIVE pool term (already tone-compressed / clamped) for one
// fragment at world position wp (MC2 world frame). Caller guarantees
// numPoolLights > 0. moverContact is max-accumulated (MOVER-CONTACT-SHADOW-1).
static const float kConedLampGroundGain = 2.5;
float3 tlp_terrainPoolLight(float3 wp, int numPoolLights,
                          int gridDim, float2 gridMin, float2 gridInvCell,
                          int poolSoft, float moverDim, float moverScale,
                          int moverMaxBlend, int poolCompress,
                          float moverContactShadow, inout float moverContact,
                          float3 surfaceNormal, float3 macroNormal, bool resolveNormal, float normalLod)
{
    float3 pool      = float3(0.0);
    float3 poolMover = float3(0.0);   // NIGHT-LIGHT-POOLS-4: max-combined mover glows
    bool normalActive = any(((surfaceNormal) != (macroNormal)));
    // LIGHT-CLUSTER-PERF-1: narrow the iteration range to this fragment's grid
    // cell. Grid off (gridDim==0) -> [0, numPoolLights) with direct indexing,
    // i.e. the original linear loop, byte-for-byte. Fragment outside the grid
    // bbox -> empty range (it is outside every light's circle, so the linear
    // loop would have summed exactly zero anyway).
    int  lgLo = 0;
    int  lgHi = numPoolLights;
    bool lgIndexed = false;
    if (gridDim > 0) {
        int2 c = int2(floor((wp.xy - gridMin) * gridInvCell));
        if (c.x >= 0 && c.y >= 0 && c.x < gridDim && c.y < gridDim) {
            uint2 cell = lightGridCells[c.y * gridDim + c.x];
            lgLo = int(cell.x);
            lgHi = int(cell.x + cell.y);
        } else {
            lgLo = 0;
            lgHi = 0;
        }
        lgIndexed = true;
    }
    if (lgLo == lgHi) return float3(0.0);
    for (int k = lgLo; k < lgHi; ++k) {
        int i = lgIndexed ? int(lightGridIndices[k]) : k;
        if (i >= numPoolLights) continue;
        if (poolLights[i].lightType == 0u) continue;
        float3  vtl = wp - poolLights[i].position;
        bool  mover = poolLights[i]._plPad1 > 0.5;
        float nearD = poolLights[i].closeDistance;
        float len, falloff;
        if (!lpa_evaluate(wp, poolLights[i].position, poolLights[i].lightType, poolLights[i]._plPad1,
                          mover, moverScale, poolSoft, nearD, poolLights[i].farDistance,
                          poolLights[i].oneOverDistance, len, falloff)) continue;
        float3 plCol = poolLights[i].color * poolLights[i].intensity;
        // A searchlight / tower lamp lights the ground where its beam lands in proportion to the shaft that shows it (owner 12-05:
        // the beam was bright and the ground under it was not lit). Mech lamps keep their own tuned pool.
        if (!mover && (poolLights[i].lightType >> 24) != 0u) plCol *= kConedLampGroundGain;
#ifdef TLP_LAMP_NORMAL
        // Resolve once, only after a lamp can contribute. No second light walk.
        if (resolveNormal && falloff > 0.0 && any(((plCol) > (float3(0))))) {
            surfaceNormal = TLP_LAMP_NORMAL(wp, macroNormal, normalLod);
            resolveNormal = false;
            normalActive = any(((surfaceNormal) != (macroNormal)));
        }
#endif
        // Pools already encode flat-ground illumination. Apply only detail
        // relative to that receiver; night lamps must see material normals too.
        // Attenuation already computed the distance. Scale the floor by it
        // instead of normalizing the same light vector a second time.
        if (normalActive) {
            // Relief from the detail normal against a world-fixed tilted light axis, not the lamp vector: the lamp
            // vector's horizontal part grows with distance and always points at the lamp, which drew the normal map
            // as concentric swirls. A fixed frame keeps full relief and the same pattern under every lamp.
            const float3 reliefAxis = float3(0.4082483, 0.2041241, 0.8890);
            float macroLight = max(dot(macroNormal, reliefAxis), 0.2);
            plCol *= clamp(max(dot(surfaceNormal, reliefAxis), 0.2) / macroLight, 0.5, 1.5);
        }
        if (mover) {
            // Mover-attached light (producer pad flag): dim vs buildings.
            plCol *= moverDim;
            // MOVER-CONTACT-SHADOW-1: carve the bright center of this mover's
            // glow into a ring (the mech occludes its own down-spill) and
            // record a contact-AO darkening under the body. Contact radius
            // tracks the pool's close distance (its footprint). 0 => no-op.
            if (moverContactShadow > 0.0) {
                float cr   = max(nearD, 1.0);
                float ring = smoothstep(0.0, cr, len);   // 0 under body -> 1 at edge
                falloff     *= lerp(1.0, ring, moverContactShadow);
                // CONTACT-SHADOW-ALLTYPES-1: altitude fade (helicopters at
                // flight altitude keep only a soft faded blob at their ground
                // point; ground movers keep full strength).
                float altFade = 1.0 - 0.8 * smoothstep(20.0, 70.0, abs(vtl.z));
                moverContact = max(moverContact, (1.0 - ring) * moverContactShadow * altFade);
            }
            // NIGHT-LIGHT-POOLS-4: overlapping mover pools take the MAX
            // instead of stacking (5-mech union stays a set of glows).
            if (moverMaxBlend != 0) {
                poolMover = max(poolMover, plCol * falloff);
                continue;
            }
        }
        pool += plCol * falloff;
    }
    pool += poolMover;
    // NIGHT-LIGHT-POOLS-3: soft-compress the accumulated sum. Gate-off =
    // legacy hard clamp.
    if (poolCompress != 0)
        return lpa_dither(float3(1.0) - exp(-1.6 * pool), wp);
    else
        return lpa_dither(min(pool, float3(1.0)), wp);
}

#endif // __TERRAIN_LIGHT_POOL_HGLSL__

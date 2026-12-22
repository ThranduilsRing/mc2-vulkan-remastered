// VK-P9a WATER-INTEROP -- Vulkan port of the MC2 armed water fast-path vertex
// shader (shaders/gos_terrain_water_fast_mdi.vert), BASE LAYER ONLY.
//
// PARITY CONTRACT (bit-exact vs the GL water VS):
//   - Procedural, VERTEX-LESS: geometry is derived from gl_VertexIndex indexing
//     into the per-frame thin-record SSBO (6 verts/record = 2 triangles), each
//     thin record -> a WaterRecipe (mission-static SSBO). SAME expansion as the
//     GL VS (vid%6 -> triIdx/id, vid/6 -> thinIdx). VERIFIED against
//     gos_terrain_water_fast_mdi.vert:152-190.
//   - MVP: worldToClipGL is a column_major std140 mat4 packed from the SAME 16
//     raw floats GL uploads (glUniformMatrix4fv GL_FALSE). clip = M*worldPos;
//     Physical reverse-Z depth (the scene depth test resolves the coast).
//     WATER-MVP-ORACLE-1 proved bit-exact (commit 4d30d93e5; oracle shader in the
//     archive/vk-probe-fixtures tag). Do NOT row_major, do
//     NOT transpose.
//   - BASE LAYER ONLY: the GL FS discards o_isWater==2 (detail/spray), so P9a
//     renders only the base layer (isWater=1, the old gl_DrawIDARB==0 draw).
//     uvScale=oneOverTF, uvOffset=(cloudOffsetX,cloudOffsetY), detailMode=0.
//   - Reflection/HDRI OFF (P9a): the FS base branch runs its camera-independent
//     path; those inputs are gated to 0/absent by the C++ upload.
//
// Everything below mirrors the GL VS math VERBATIM. Any single index/stride
// drift = geometry garbage; this file is the load-bearing parity surface.
#include "include/water_fft.slang"
[[vk::constant_id(12)]] const int kWaterDbgPhysical = 0;

// --- Recipe SSBO (mission-static). std430 layout mirrors WaterRecipe (64B).
//     GL binding 5; here set0/binding5 for descriptor-set clarity. ---
struct WaterRecipe {
    float4  v01;   // (v0x,v0y, v1x,v1y)
    float4  v23;   // (v2x,v2y, v3x,v3y)
    float4  elev;  // (v0e,v1e,v2e,v3e)
    uint4 ctrl;  // (quadIdx, flags, terrainTypes, waterBits)
};
[[vk::binding(5, 0)]] StructuredBuffer<WaterRecipe> recipes;

// --- Per-frame thin record SSBO (48B). GL binding 6 -> set0/binding6. ---
struct WaterThinRecord {
    uint4 ctrl;      // (recipeIdx, flags, _pad, _pad)
    uint4 lightRGB;  // corner0..3 ARGB
    uint4 fogRGB;    // corner0..3 fogRGB; .w byte = FogValue
};
[[vk::binding(6, 0)]] StructuredBuffer<WaterThinRecord> thinRecs;
static const uint kPzTri1ValidBit = 0x1u;
static const uint kPzTri2ValidBit = 0x2u;

// --- Uniforms (were flat GL uniforms; here one std140 UBO at set0/binding0).
//     worldToClipGL: column_major (std140 default) -- SAME raw 16 floats as GL
//     GL_FALSE upload (WATER-MVP-ORACLE-1). ---
struct WaterVsParams {
    row_major float4x4 worldToClipGL;
    float4  p0;   // (waterElevation, alphaDepth, mapTopLeftX, mapTopLeftY)
    float4  p1;   // (frameCos, maxMinUV, uvScale, uvOffsetX)
    float4  p2;   // (uvOffsetY, waterDepthFudgeFast, alphaEdgeByte, alphaMiddleByte)
    float4  p3;   // (alphaDeepByte, shoreFlat (visual terrain flat plane, 0/1), shoreDepthK, _pad)
};
[[vk::binding(0, 0)]] ConstantBuffer<WaterVsParams> U;

// HORIZON-WAVE-1: the vertex stage reads the camera position (f0.yzw, MC2 world, the same space as
// WorldPos) from the FS parameter block; only its leading vec4s are declared here (std140 prefix).
struct WaterFsParams {
    float4 fog_color;
    float4 f0;    // (time, cameraPosX, cameraPosY, cameraPosZ)
    float4 f1;
    float4 f2;
    float4 f3;
    float4 DEEP_COLOR;
    float4 SHALLOW_COLOR;
    float4 f4;
    float4 f5;
    float4 f6;
    float4 f7;
    float4 f8;
    float4 f9;
    float4 bake;
    float4 debug;
    float4 swash;           // tune-mode shoreline: (phase speed, front base (wu), front amplitude (wu), pulse width (wu)); off 240 LOCKSTEP with vulkan_water_island.h
    float4 foam;            // tune-mode shore foam: (strength, 0 = off (owner 11-28), waterline gain, wash gain, unused); off 256
};
[[vk::binding(1, 0)]] ConstantBuffer<WaterFsParams> F;
[[vk::binding(14, 0)]] StructuredBuffer<float> shoreSurface;
float shoreBed(float2 p) {
    int side=int(U.p3.z);
    float2 q=clamp(float2(p.x+F.f7.w,F.f7.w-p.y)/32.0,float2(0),float2(side-1));
    int2 a=min(int2(floor(q)),int2(side-2)); float2 f=q-float2(a);
    int i=a.x+a.y*side;
    return lerp(lerp(shoreSurface[i],shoreSurface[i+1],f.x),
               lerp(shoreSurface[i+side],shoreSurface[i+side+1],f.x),f.y);
}

// Output varyings -> water_geom.frag (base-layer subset of gos_terrain_water_mdi.frag).

float2 cornerXY(WaterRecipe r, uint c) {
    if (c == 0u) return r.v01.xy;
    if (c == 1u) return r.v01.zw;
    if (c == 2u) return r.v23.xy;
    return r.v23.zw;
}
float cornerElev(WaterRecipe r, uint c) {
    if (c == 0u) return r.elev.x;
    if (c == 1u) return r.elev.y;
    if (c == 2u) return r.elev.z;
    return r.elev.w;
}
uint cornerLightRGB(WaterThinRecord t, uint c) {
    if (c == 0u) return t.lightRGB.x;
    if (c == 1u) return t.lightRGB.y;
    if (c == 2u) return t.lightRGB.z;
    return t.lightRGB.w;
}
uint cornerFogRGB(WaterThinRecord t, uint c) {
    if (c == 0u) return t.fogRGB.x;
    if (c == 1u) return t.fogRGB.y;
    if (c == 2u) return t.fogRGB.z;
    return t.fogRGB.w;
}
float4 unpackARGB(uint bits) {
    return float4(float((bits >> 16u) & 0xFFu) / 255.0,
                float((bits >>  8u) & 0xFFu) / 255.0,
                float((bits       ) & 0xFFu) / 255.0,
                float((bits >> 24u) & 0xFFu) / 255.0);
}

// WATER-RIPPLE-DISPLACE: a tiny vertical swell from the two long wind trains of water_geom.frag (same direction, wavelength,
// dispersion and phase as kWaveTrain[0..1], so height and normal agree in phase). The mesh is one terrain cell (128 wu)
// per vertex, so only wavelengths of 2.5 cells and up are carried; the shorter trains stay normal-only. Heights are
// 0.9 wu total at most. Faded to zero in shallow water (the shore keeps its depth fudge and cannot z-fight) and at grazing views.
static const int   SWELL_TRAINS = 2;
static const float4  kSwell[SWELL_TRAINS] = {
    float4(0.985, 0.174, 420.0, 0.5),    // dir x, y, wavelength wu, height amplitude wu
    float4(0.857, 0.515, 640.0, 0.4)};
static const float SWELL_G = 30.0;            // keep equal to WAVE_G in water_geom.frag
float swellHeight(float2 p, float t) {
    float h = 0.0;
    for (int i = 0; i < SWELL_TRAINS; ++i) {
        float4  w = kSwell[i];
        float k = 6.2831853 / w.z;
        h += w.w * sin(k * dot(w.xy, p) - sqrt(SWELL_G * k) * t + float(i) * 2.39996);
    }
    return h;
}

// row_major emits SPIR-V ColMajor. The HLSL matrix value is the transpose.
[shader("vertex")]
void main(uint vertexIndex : SV_VulkanVertexID,
          out float4 position : SV_Position,
          [[vk::location(0)]] out float4 Color,
          [[vk::location(3)]] out float WaterThickness,
          [[vk::location(4)]] out float3 WorldPos) {
    float waterElevation = U.p0.x;
    float alphaDepth     = U.p0.y;
    float2  mapTopLeft     = U.p0.zw;
    float maxMinUV       = U.p1.y;
    float uvScale        = U.p1.z;
    float2  uvOffset       = float2(U.p1.w, U.p2.x);

    // Offshore split (water_draw_args.comp.slang): the top two bits of the vertex index tag the draw. 0 = classic single draw,
    // 1 = coastal run (subdivided, already classified by the cull), 2 = offshore run (original two triangles).
    uint vidTag       = vertexIndex >> 30u;
    uint vid          = vertexIndex & 0x3FFFFFFFu;
    uint divisions = (U.p3.w == 2.0 && vidTag != 2u) ? 64u : 1u;
    uint subTriangle = (vid / 3u) % divisions;
    uint vertInRecord = (vid / (divisions * 3u)) % 2u * 3u + vid % 3u;
    uint triIdx       = vertInRecord / 3u;
    uint id           = vertInRecord % 3u;
    uint thinIdx      = vid / (6u * divisions);

    WaterThinRecord trec = thinRecs[thinIdx];
    uint recipeIdx = trec.ctrl.x;
    uint thinFlags = trec.ctrl.y;
    WaterRecipe rec = recipes[recipeIdx];

    // Preserve the original triangles offshore, including their interpolation.
    if (divisions > 1u && vidTag == 0u && U.p3.z > 1.0) {
        float2 diagonal = cornerXY(rec, 2u) - cornerXY(rec, 0u);
        float2 center = cornerXY(rec, 0u) + diagonal * 0.5;
        float2 gradient = float2(shoreBed(center+float2(32,0))-shoreBed(center-float2(32,0)),
                             shoreBed(center+float2(0,32))-shoreBed(center-float2(0,32))) / 64.0;
        float distance = max(waterElevation-shoreBed(center), 0.0) / max(length(gradient), 0.08);
        if (distance > 100.0 + length(diagonal)) divisions = 1u;
    }

    uint pzValid = (triIdx == 0u) ? (thinFlags & kPzTri1ValidBit)
                                  : (thinFlags & kPzTri2ValidBit);
    if (pzValid == 0u || (divisions == 1u && subTriangle != 0u)) {
        position    = float4(0.0, 0.0, -2.0, 1.0);
        Color          = float4(0.0);
        WaterThickness = 0.0;
        WorldPos       = float3(0.0);
        return;
    }

    uint flags  = rec.ctrl.y;
    uint uvMode = flags & 1u;

    uint cornerIdx;
    if (uvMode == 0u) {
        if (triIdx == 0u) cornerIdx = (id == 0u) ? 0u : (id == 1u) ? 1u : 2u;
        else              cornerIdx = (id == 0u) ? 0u : (id == 1u) ? 2u : 3u;
    } else {
        if (triIdx == 0u) cornerIdx = (id == 0u) ? 0u : (id == 1u) ? 1u : 3u;
        else              cornerIdx = (id == 0u) ? 1u : (id == 1u) ? 2u : 3u;
    }

    float2  vxy       = cornerXY(rec, cornerIdx);
    float velev     = cornerElev(rec, cornerIdx);
    float4 light = unpackARGB(cornerLightRGB(trec, cornerIdx));
    float fog = float((cornerFogRGB(trec, cornerIdx) >> 24u) & 255u) / 255.0;
    if (divisions > 1u) {
        uint a = uvMode == 0u || triIdx == 0u ? 0u : 1u;
        uint b = triIdx == 0u ? 1u : 2u;
        uint c = uvMode == 0u && triIdx == 0u ? 2u : 3u;
        if (uvMode == 0u && triIdx == 1u) b = 2u;
        uint row = uint(sqrt(float(subTriangle)));
        uint j = (subTriangle - row * row) / 2u;
        float2 uv = float2(j, row - j);
        if ((subTriangle & 1u) == (row & 1u)) {
            if (id == 1u) uv.x += 1.0;
            if (id == 2u) uv.y += 1.0;
        } else {
            uv.x += 1.0;
            if (id == 1u) uv.x -= 1.0;
            if (id == 2u) uv.y -= 1.0;
        }
        uv *= 0.125;
        float3 weights = float3(1.0 - uv.x - uv.y, uv.x, uv.y);
        vxy = cornerXY(rec,a)*weights.x + cornerXY(rec,b)*weights.y + cornerXY(rec,c)*weights.z;
        velev = dot(float3(cornerElev(rec,a),cornerElev(rec,b),cornerElev(rec,c)), weights);
        light = unpackARGB(cornerLightRGB(trec,a))*weights.x + unpackARGB(cornerLightRGB(trec,b))*weights.y
              + unpackARGB(cornerLightRGB(trec,c))*weights.z;
        fog = dot(float3(cornerFogRGB(trec,a)>>24u,cornerFogRGB(trec,b)>>24u,cornerFogRGB(trec,c)>>24u),weights)/255.0;
    }

    WaterThickness = waterElevation - velev;   // negative = above waterline
    float shoreBlendVS = max(alphaDepth, 1.0);
    // The 128-wu mesh cannot carry independent +/-10-wu corner offsets: its
    // triangle slopes become a coarse lattice in low-angle reflections. Keep
    // the visual-terrain waterline level so scene depth defines its exact coast.
    const bool shoreFlat = (U.p3.y != 0.0);
    float wz = (shoreFlat || WaterThickness >= 0.0)
             ? waterElevation
             : min(velev, waterElevation + shoreBlendVS);
    float swell = shoreFlat ? 0.0 : swellHeight(vxy, F.f0.x) * smoothstep(8.0, 40.0, WaterThickness);
    float swellApplied = 0.0;
    if (shoreFlat || WaterThickness >= 0.0) {
        float3  toV = float3(vxy, waterElevation) - F.f0.yzw;
        swell *= smoothstep(0.03, 0.12, abs(toV.z) / max(length(toV), 1.0));
        wz += swell;
        swellApplied = swell;
    }
    float3 worldPos = float3(vxy, kWaterDbgPhysical != 0 ? waterElevation : wz);
    if (divisions > 1u && U.p3.z > 1.0) {
        float bed=shoreBed(vxy);
        float2 gradient=float2(shoreBed(vxy+float2(32,0))-shoreBed(vxy-float2(32,0)),
                           shoreBed(vxy+float2(0,32))-shoreBed(vxy-float2(0,32)))/64.0;
        float depth = waterElevation-bed;
        float distance = max(depth,0.0)/max(length(gradient),0.08);
        float weight = (1.0-smoothstep(36.0,100.0,distance))*smoothstep(0.04,0.08,length(gradient));
        float3 displacement = fftShore(vxy,depth)*weight;
        worldPos += displacement;
    }
    WorldPos = worldPos;

    float u = (vxy.x - mapTopLeft.x) * uvScale + uvOffset.x;
    float v = (mapTopLeft.y - vxy.y) * uvScale + uvOffset.y;

    // Per-triangle MaxMinUV wrap correction (legacy quad.cpp:2863-2884).
    {
        uint c0, c1, c2;
        if (uvMode == 0u) {
            if (triIdx == 0u) { c0=0u; c1=1u; c2=2u; }
            else              { c0=0u; c1=2u; c2=3u; }
        } else {
            if (triIdx == 0u) { c0=0u; c1=1u; c2=3u; }
            else              { c0=1u; c1=2u; c2=3u; }
        }
        float2 p0 = cornerXY(rec, c0);
        float2 p1 = cornerXY(rec, c1);
        float2 p2 = cornerXY(rec, c2);
        float u0 = (p0.x - mapTopLeft.x) * uvScale + uvOffset.x;
        float u1 = (p1.x - mapTopLeft.x) * uvScale + uvOffset.x;
        float u2 = (p2.x - mapTopLeft.x) * uvScale + uvOffset.x;
        float v0 = (mapTopLeft.y - p0.y) * uvScale + uvOffset.y;
        float v1 = (mapTopLeft.y - p1.y) * uvScale + uvOffset.y;
        float v2 = (mapTopLeft.y - p2.y) * uvScale + uvOffset.y;
        float maxU = max(u0, max(u1, u2));
        float maxV = max(v0, max(v1, v2));
        if (maxU > maxMinUV || maxV > maxMinUV) {
            u -= floor(maxU - (maxMinUV - 1.0));
            v -= floor(maxV - (maxMinUV - 1.0));
        }
    }

    // BASE layer (detailMode==0): alpha owned by FS shore term; opaque sentinel.

    Color    = float4(light.rgb,1.0).bgra;

    float4 clip = mul(float4(worldPos, 1.0), U.worldToClipGL);
    // Test the water surface at its physical depth. A tile-dependent lift
    // occludes rocks above the waterline and exposes straight tile edges.
    // The swell moves the surface on screen but not in depth: a unit standing or hovering at the waterline would otherwise
    // flip above and below the moving swell (+/-0.9 wu) every frame. Its depth stays on the flat plane at this vertex.
    float4 clipFlat = mul(float4(worldPos - float3(0.0, 0.0, swellApplied), 1.0), U.worldToClipGL);
    clip.z = clipFlat.z / clipFlat.w * clip.w;
    position = clip;
}

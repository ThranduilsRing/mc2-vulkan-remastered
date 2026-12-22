// VK-P14 MECH TIER-1 — skinned instanced mech VS.
// =============================================================================
// SUB-SLICE 1: skinning + flat color (proven — silhouette parity).
// VK-MECH-MATERIAL-LIGHTING-1: adds per-vertex calc_light Lambert (the GL default
// mech path, u_lightingMode=1) so the FS can do albedo * v_litColor + highlight,
// matching mech.frag/mech.vert when MC2_MECH_VIEWUNIFORMS + MC2_STANDARD_LIT_V1 are
// OFF (both default-OFF). NOT the PBR/StandardLit GGX path — that requires the
// viewuniforms variant and is not the default deploy target.
//
// Port of shaders/mech.vert's skinning + world->clip + calc_light, into the VK
// shared-GBuffer co-write pipeline. Linear-blend skinning over 4 bone weights
// (mech.vert:156-180), then the Stuff->MC2 axis swap worldMC2 = vec3(-x, z, y).
//
// Bone convention (mech.vert:5-7): GpuMechBone stores Stuff LinearMatrix4D rows;
// mat4(row0..row3) fills GLSL COLUMNS => boneT is the TRANSPOSE of the Stuff
// matrix and boneT * vec4(pos,1) is row-vector math. Do NOT "fix" the transpose.
// row_major buffer matrices emit ColMajor in SPIR-V. Slang row 3 of
// a LightTransform is the translation (GLSL column 3). Transpose the
// row-filled bone constructor to match GLSL's column-filled mat4.
#include "include/mech_frame_ubo_vk.slang"
#include "include/environment_ubo_vk.slang"
#include "terrain/lighting.slang"

// Per-instance record (64B): generated from RenderCore/gpu_abi/GpuMechInstance.h.
// fogRGB.a is the per-actor haze factor.
#include "../include/gpu_abi_mech_instance.gen.slang"
[[vk::binding(1, 0)]] StructuredBuffer<GpuMechInstance> uInst;

// Per-frame bone palette (GpuMechBone 64B; 4 explicit rows).
struct GpuMechBone { float4 row0, row1, row2, row3; };
[[vk::binding(2, 0)]] StructuredBuffer<GpuMechBone> uBones;

float4x4 boneMatrix(GpuMechBone bn) { return transpose(float4x4(bn.row0, bn.row1, bn.row2, bn.row3)); }

// ---------------------------------------------------------------------------
// LightsData — verbatim port of shaders/include/lighting.hglsl's ObjectLights +
// calc_light (the 4-param Slice-2.C kernel). MAX_LIGHTS_IN_WORLD=32 (LIGHT-ABI-
// WIDEN-STAGE0-1 cap). Copied per-frame from the GL SSBO (binding 20). std430 ==
// the GL side's std430 LightsData; byte-identical layout (mat4/vec4-array+ivec4).
// ---------------------------------------------------------------------------
#include "../include/gpu_abi_object_lights.gen.slang"
#include "../include/axis.slang"
#include "../include/mech_render_flags.slang"
#if defined(MECH_VERTEX_PULL)
#include "include/mech_vertex_pull_vk.slang"   // mech_tier1_pull.vert.slang: one instanced draw per run (MC2_MECH_VERTEX_PULL)
#define MECH_PULL_PARAM , uint vertexID : SV_VulkanVertexID
#else
#define MECH_PULL_PARAM
#endif
#define MAX_LIGHTS_IN_WORLD GPU_ABI_OBJECTLIGHTS_LIGHT_TO_WORLD_LEN
#define TG_LIGHT_AMBIENT              0
#define TG_LIGHT_INFINITE            1
#define TG_LIGHT_INFINITEWITHFALLOFF 2
#define TG_LIGHT_POINT               3
#define TG_LIGHT_SPOT                4
#define TG_LIGHT_TERRAIN             5
#define Stuff_SMALL 1e-4

[[vk::binding(4, 0)]] StructuredBuffer<ObjectLights> uLights;   // GLSL LightsData{ ObjectLights light[]; }

bool GetFalloff(float len, float3 fd, out float falloff) {
    if (len <= fd.x) { falloff = 1.0; return true; }
    if (len >= fd.y) { falloff = 0.0; return false; }
    falloff = (fd.y - len) * fd.z;
    return true;
}

// mech.vert calls calc_light with MC2_STATIC_PROP_LIGHTING defined -> the
// numLights==0 early-return preserves base_light (not vec3(1)). Match that.
#define MC2_ENVIRONMENT_AMBIENT
// Shared one-sun rotation: live direction -> authored direction.
#include "include/one_sun_vk.slang"
//PORT-BEGIN:calc_light
float3 calc_light(int idx, float3 normal, float3 wpos, float3 base_light, int sunAxisMc2Fix, bool legacyVehicle, out float3 sunDirGL, out int sunFound) {
    sunDirGL = float3(0.0);
    sunFound = 0;
    const int fillMode = (legacyVehicle && uFrame.miscI.w == 0) ? 0 : uFrame.miscI.y;   // MC2_MECH_FILL; ground vehicles follow it too unless MC2_LIGHT_LIFT=0
    float3 sunLc = float3(0.0);
    // Keep only the count local: copying the matrix arrays creates private indexed storage.
    ObjectLights ld;
    ld.numLights = uLights[idx].numLights;
    if (ld.numLights.x == 0) return base_light;   // MC2_STATIC_PROP_LIGHTING branch
    float3 final = base_light;
    float3 ambient = float3(0.0);
    int n = min(ld.numLights.x, MAX_LIGHTS_IN_WORLD);
    for (int i = 0; i < n; ++i) {
        int lt = int(uLights[idx].light_dir[i].w);
        if (sunFound == 0 && (lt == TG_LIGHT_INFINITE || lt == TG_LIGHT_INFINITEWITHFALLOFF)) {
            float3 sdStuff = uLights[idx].light_dir[i].xyz;
            sunDirGL = mc2ToRender(sdStuff);
            sunFound = 1;
        }
#ifndef MECH_PREVIEW
        // World local lights come from the shared fragment grid, never the
        // capped per-object vertex row. Studio previews keep their own rig.
        if (lt == TG_LIGHT_POINT || lt == TG_LIGHT_SPOT) continue;
#endif
        float3 lc = uLights[idx].light_color[i].xyz;
        if (lt == TG_LIGHT_AMBIENT) {
            if (legacyVehicle && uFrame.miscI.w == 0) ambient += lc * uEnv.ambRelight.rgb;   // the light row's own ambient, not the environment's; moves like the ground (one-sun rule)
        } else if (lt == TG_LIGHT_INFINITE) {
            // One-sun rule (shaders/vulkan/include/one_sun_vk.glsl): shade against the authored sun direction and undo the live pitch in the row colour.
            // The rotation lives in the MC2 world frame; the row direction is a Stuff vector, so go through the exact swizzles and back.
            float3 sd = mul(oneSunAuthFromLive(), mc2ToRender(uLights[idx].light_dir[i].xyz));
            if (sunAxisMc2Fix == 0) sd = renderToMc2(sd);
            float ndlRaw = dot(normal, -sd);
            float ndl = (fillMode >= 2) ? clamp((ndlRaw + 0.25) / 1.25, 0.0, 1.0) : clamp(ndlRaw, 0.0, 1.0);
            lc *= uEnv.pitchUndo.rgb;
            final += incidentLight(float3(0), ndl * lc, float3(1), 1.0);
            sunLc = max(sunLc, lc);
        } else if (lt == TG_LIGHT_INFINITEWITHFALLOFF) {
            float3 lp = uLights[idx].light_to_world[i].value[3].xyz;
            float d = length(wpos - lp); float f;
            if (GetFalloff(d, uLights[idx].light_falloff[i].xyz, f)) {
                float3 sd = (sunAxisMc2Fix != 0) ? mc2ToRender(uLights[idx].light_dir[i].xyz) : uLights[idx].light_dir[i].xyz;
                float ndl = clamp(dot(normal, -sd), 0.0, 1.0);
                final += ndl * lc * f;
            }
        } else if (lt == TG_LIGHT_POINT) {
            float3 lp = uLights[idx].light_to_world[i].value[3].xyz;
            float3 tl = lp - wpos; float d = length(tl); float f;
            if (GetFalloff(d, uLights[idx].light_falloff[i].xyz, f) && d > Stuff_SMALL) {
                float ndl = clamp(dot(normal, tl / d), 0.0, 1.0);
                final += ndl * lc * f;
            }
        } else if (lt == TG_LIGHT_SPOT) {
            float3 lp = uLights[idx].light_to_world[i].value[3].xyz;
            float3 tl = lp - wpos; float d = length(tl); float f;
            if (GetFalloff(d, uLights[idx].light_falloff[i].xyz, f) && d > Stuff_SMALL) {
                float ndl = clamp(dot(normal, tl / d), 0.0, 1.0);
                final += ndl * lc * f;
            }
        }
        // TG_LIGHT_TERRAIN: ignored (spec R2, matches GL calc_light).
    }
    if (fillMode >= 1) {
        // Hemispheric fill sized from the sun: shade side ~40% of the sun-facing side, sky above, ground bounce below (normal is in the MC2 world frame: z = up, y = north; tests/unit/test_mech_up_axis.cpp).
        float up = clamp(normal.z * 0.5 + 0.5, 0.0, 1.0);
        float3 fill = sunLc * 0.60 * lerp(0.65, 1.0, up);
        final += max(fill - base_light, float3(0.0));
    }
    return incidentLight(ambient, final, float3(1), 1.0);
}
//PORT-END:calc_light

// Keep the GLSL.std.450 MatrixInverse instruction on the motion path.
float3x3 inverse3(float3x3 m)
{
    return spirv_asm { result : $$float3x3 = OpExtInst glsl450 34 $m };
}

struct VSOut
{
    float4 position : SV_Position; // Invariant added by slang_compile.py for both mech passes.
    [[vk::location(0)]] float2 vUv;
    [[vk::location(1)]] float3 vNormalGL;   // MC2/GL-world normal (swapped), for GBuffer1
    [[vk::location(2)]] float3 vLitColor;   // per-vertex Lambert lit color (v_litColor.rgb)
    [[vk::location(3)]] float4 vHighlight;  // inst.aRGBHighlight forwarded to FS
    // VK-PARITY-MECH-1: the mech.vert MC2_USE_VIEW_UNIFORMS + MC2_IMPORTED_MECH_MATERIAL
    // varyings (both compiled into the GL default variant).
    [[vk::location(5)]] float3 vWorldPos;            // worldMC2 (== GL v_worldPos)
    [[vk::location(6)]] nointerpolation float3 vMechSunDirGL;   // light_dir.xyz Stuff->GL swapped
    [[vk::location(7)]] nointerpolation int  vMechSunFound;
    [[vk::location(8)]] float3 vTangentGL;           // NORMALS-1 world tangent
    [[vk::location(9)]] nointerpolation uint vImportedMech;   // renderFlags >> 3 & 7
    [[vk::location(10)]] nointerpolation uint vLegacyVehicle; // renderFlags bit 6: ground vehicle, legacy shading
    [[vk::location(11)]] nointerpolation float vTangentW;     // tangent handedness (a_boneIndices.w: 1 = mirrored UV island)
    // Per-object motion: unjittered clip of this vertex now and one frame ago (camera reprojection of the
    // position minus the object's world translation since last frame). The fragment shader writes the difference.
    [[vk::location(12)]] float4 vCurClip;
    [[vk::location(13)]] float4 vPrevClip;
    // Scene debug view "Mech damage" (RenderCore::ViewMode::MechDamage, shader code 6): GpuMechInstance.visualDamage01.
    [[vk::location(14)]] nointerpolation float vDamage01;
};

[shader("vertex")]
VSOut main([[vk::location(0)]] float3 a_position,
           [[vk::location(1)]] float2 a_normalOct,     // s16x2 normalized, octahedral unit normal
           [[vk::location(2)]] float2 a_uv,
           [[vk::location(3)]] uint4 a_boneIndices,  // u8x4 -> uvec4
           [[vk::location(4)]] float4 a_boneWeights,  // u8x4 normalized -> [0,1]
           [[vk::location(5)]] float2 a_tangentOct,   // s16x2 normalized (NORMALS-1 tangent)
           [[vk::location(6)]] uint  a_aRGBLight,    // BGRA packed (unused)
           uint instanceID : SV_VulkanInstanceID MECH_PULL_PARAM)
{
    VSOut output;
    GpuMechInstance inst = uInst[instanceID];

    // Linear-blend skinning (mech.vert:156-170). Stock weights=(1,0,0,0) => single-bone.
    // A PRESKINNED instance's stream was posed by mech_skin.comp.slang: identity here, no bone fetch.
    const bool preskinned = (inst.renderFlags & MECH_RENDER_FLAG_PRESKINNED) != 0u;
#if defined(MECH_VERTEX_PULL)
    // The pull draw's vertex input is the bind-pose VBO: swap in the three words mech_skin.comp rewrote (uv, bones, weights, colour pass through).
    if (preskinned) {
        const uint pv = mechPullVertex(vertexID, instanceID);
        a_position = mechPullPosition(pv);
        a_normalOct = mechPullNormalOct(pv);
        a_tangentOct = mechPullTangentOct(pv);
    }
#endif
    // A scalar Slang constructor splats every lane. GLSL mat4(s) fills only the diagonal.
    float d = preskinned ? 1.0 : 0.0;
    float4x4 boneT = float4x4(d,0,0,0, 0,d,0,0, 0,0,d,0, 0,0,0,d);
    for (int bi = 0; bi < 4 && !preskinned; ++bi) {
        float w = a_boneWeights[bi];
        if (w > 0.0) {
            GpuMechBone bn = uBones[a_boneIndices[bi] + inst.baseBoneOffset];
            boneT += w * boneMatrix(bn);
        }
    }

    float4 worldStuff = mul(boneT, float4(a_position, 1.0));
    float3 worldMC2 = mc2ToRender(worldStuff.xyz);   // Stuff->MC2 swap
    float3 nLocal = float3(a_normalOct.xy, 1.0 - abs(a_normalOct.x) - abs(a_normalOct.y));   // octahedral decode (snorm16x2)
    if (nLocal.z < 0.0)
        nLocal.xy = (1.0 - abs(nLocal.yx)) * float2(nLocal.x >= 0.0 ? 1.0 : -1.0, nLocal.y >= 0.0 ? 1.0 : -1.0);
    float3 normalStuff = mul((float3x3)boneT, normalize(nLocal));
    float3 worldNormal = normalize(mc2ToRender(normalStuff));

    float4 clip = mul(transpose(uFrame.worldToClipGL), float4(worldMC2, 1.0));
    output.vCurClip = clip;
    output.vPrevClip = preskinned ? mul(transpose(uFrame.prevFromCurClip), clip) : clip;
    if (uFrame.miscI.z > 0) {
        // The same vertex skinned with last frame's bone palette (stored after the current one; miscI.z = bone count): pose motion
        // (root rotation and translation, limbs) in one step. Unkeyed actors carry the current pose there, so they get the camera vector.
        // A pre-skinned stream holds the posed position and keeps the indices and weights: undo the current blend (affine, no mat4
        // inverse: translations reach ~12800 units), then apply the previous one.
        float4x4 curBoneT = float4x4(0.0);
        float4x4 prevBoneT = float4x4(0.0);
        for (int bi = 0; bi < 4; ++bi) {
            float w = a_boneWeights[bi];
            if (w > 0.0) {
                const uint idx = a_boneIndices[bi] + inst.baseBoneOffset;
                GpuMechBone bn = uBones[uFrame.miscI.z + idx];
                prevBoneT += w * boneMatrix(bn);
                if (preskinned) {
                    GpuMechBone bc = uBones[idx];
                    curBoneT += w * boneMatrix(bc);
                }
            }
        }
        float3 prevPos = a_position;
        bool usePrev = true;
        if (preskinned) {
            // Slang lowers matrices transposed. Feed the original columns to
            // both GLSL.std.450 instructions, including the determinant cutoff.
            const float3x3 curRot = transpose((float3x3)curBoneT);
            // Identical matrices (idle actor) or a singular blend: keep the camera vector exactly.
            usePrev = any(curBoneT != prevBoneT) && abs(determinant(curRot)) >= 1e-8;
            // GLSL curBoneT[3].xyz is column 3; this Slang value is the GLSL
            // matrix itself, so column 3 is (S[0].w, S[1].w, S[2].w).
            if (usePrev) prevPos = mul(transpose(inverse3(curRot)), (a_position - float3(curBoneT[0].w, curBoneT[1].w, curBoneT[2].w)));
        }
        if (usePrev) {
            const float3 prevWorldMC2 = mc2ToRender(mul(prevBoneT, float4(prevPos, 1.0)).xyz);
            output.vPrevClip = mul(transpose(uFrame.prevFromCurClip), mul(transpose(uFrame.worldToClipGL), float4(prevWorldMC2, 1.0)));
        }
    }
    clip.z += uFrame.objectDepthBias * clip.z;   // mech.vert:187
    output.position = clip;

    // Per-vertex lighting — mech.vert:204-235 (u_lightingMode=1, lightsOut branch).
    // worldNormal is mc2ToRender(Y-up bone-space normal) = MC2 world frame: .z is up, .y is north (tests/unit/test_mech_up_axis.cpp).
    // Ground vehicles keep their legacy lighting: the row's ambient and sun, no environment ambient; point and spot lights apply (stock vehicles were lit by them).
    bool legacyVehicle = (inst.renderFlags & MECH_RENDER_FLAG_LEGACY_VEHICLE) != 0u;
    bool vehicleOnMechPath = legacyVehicle && uFrame.miscI.w != 0;   // MC2_LIGHT_LIFT: vehicles share the mech environment ambient and fill (they read darker than mechs in the same light)
    bool mechFill = (!legacyVehicle || vehicleOnMechPath) && uFrame.miscI.y >= 1;
    float ambUp = worldNormal.z;
    float3 environmentAmbient = uEnv.hemiSky.rgb * uEnv.ambRelight.rgb   // moves like the ground (R x authored/live ambient; one-sun rule)
        * lerp(0.5, 1.0, clamp(ambUp * 0.5 + 0.5, 0.0, 1.0));
    const uint  kRenderFlagLightsOut = 0x2u;
    bool lightsOut = (inst.renderFlags & kRenderFlagLightsOut) != 0u;
    float3 baseLight;
    output.vMechSunDirGL = float3(0.0);
    output.vMechSunFound = 0;
    if (lightsOut) {
        baseLight = environmentAmbient;
    } else if (uFrame.lightingReady != 0) {
        float3 base = (legacyVehicle && !vehicleOnMechPath) ? float3(0.0) : environmentAmbient;
        float3 litRGB = calc_light(int(inst.lightDataIndex), worldNormal, worldMC2, base, (uFrame.sunAxisMc2Fix != 0 || mechFill) ? 1 : 0, legacyVehicle, output.vMechSunDirGL, output.vMechSunFound);
        baseLight = clamp(litRGB + inst.aRGBHighlight.rgb * inst.aRGBHighlight.a, 0.0, 1.0);
    } else {
        // LightsData not yet copied — mirror mech.vert's Slice-A passthrough (flat white).
        baseLight = clamp(environmentAmbient + inst.aRGBHighlight.rgb * inst.aRGBHighlight.a, 0.0, 1.0);
    }

    output.vUv       = a_uv;
    output.vNormalGL = worldNormal;
    output.vLitColor = baseLight;
    output.vHighlight = inst.aRGBHighlight;

    // VK-PARITY-MECH-1: port of mech.vert's imported-mech marker + octahedral
    // tangent decode (MC2_IMPORTED_MECH_MATERIAL) and the specular sun finder
    // (MC2_USE_VIEW_UNIFORMS) -- verbatim, same SSBO bytes.
    output.vImportedMech = (inst.renderFlags >> 3) & 7u;
    if ((inst.renderFlags & MECH_RENDER_FLAG_ORM) != 0u) output.vImportedMech |= 8u;
    output.vLegacyVehicle = legacyVehicle ? 1u : 0u;
    output.vTangentW = (a_boneIndices.w != 0u) ? -1.0 : 1.0;
    output.vDamage01 = inst.visualDamage01;
    {
        float2 te = a_tangentOct;                                  // s16-normalized [-1,1]
        float3 tLocal = float3(te.xy, 1.0 - abs(te.x) - abs(te.y));
        if (tLocal.z < 0.0)
            tLocal.xy = (1.0 - abs(tLocal.yx)) *
                        float2(tLocal.x >= 0.0 ? 1.0 : -1.0, tLocal.y >= 0.0 ? 1.0 : -1.0);
        tLocal = normalize(tLocal);
        float3 tStuff = mul((float3x3)boneT, tLocal);
        float3 tGL    = mc2ToRender(tStuff);       // same swap as worldNormal
        tGL = tGL - worldNormal * dot(worldNormal, tGL);
        float tLen = length(tGL);
        output.vTangentGL = (tLen > 1e-5) ? (tGL / tLen) : float3(0.0);
    }
    output.vWorldPos     = worldMC2;
    if (lightsOut && uFrame.lightingReady != 0) {
        int specIndex = int(inst.lightDataIndex);
        int n_spec = min(uLights[specIndex].numLights.x, MAX_LIGHTS_IN_WORLD);
        for (int i = 0; i < n_spec; ++i) {
            int lt = int(uLights[specIndex].light_dir[i].w);
            if (lt == TG_LIGHT_INFINITE || lt == TG_LIGHT_INFINITEWITHFALLOFF) {
                float3 sdStuff  = uLights[specIndex].light_dir[i].xyz;
                output.vMechSunDirGL = mc2ToRender(sdStuff);
                output.vMechSunFound = 1;
                break;
            }
        }
    }
    // glslang retains this unconsumed vertex attribute until optimization.
    if ((uFrame.miscI.x & 0) != 0) output.vLitColor = float3(a_aRGBLight);
    return output;
}

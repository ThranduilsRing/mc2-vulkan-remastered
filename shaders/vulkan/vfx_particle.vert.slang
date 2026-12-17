// VK-FIELD-VFX-1 -- Vulkan port of the GL particle billboard VS
// (shaders/particle_billboard.vert), UNTEXTURED colored-soft-billboard slice.
//
// PARITY CONTRACT (vs the GL particle VS):
//   - Procedural, VERTEX-LESS: 6 verts/particle (2 triangles) expanded from
//     gl_VertexIndex indexing the per-frame GpuParticle SSBO. SAME expansion as
//     the GL VS (vid/6 -> particleId, vid%6 -> cornerSlot). Draw call is
//     vkCmdDraw(count*6, 1, group.start*6, 0) so gl_VertexIndex is already
//     offset to the group's first vertex.
//   - Billboard: view-aligned via camRight/camUp (already GL-world-space,
//     axis-swapped by the C++ caller), aspect + in-plane spin from velocity.xyz,
//     axis-swapped center (GL_x=-Stuff_x, GL_y=Stuff_z, GL_z=Stuff_y).
//   - MVP: worldToClipGL is the SAME 16 raw floats GL uploads (GL_FALSE); packed
//     column_major (std140 default) -> gl_Position = M * worldPos, exactly like
//     the water island (no transpose, no Y-flip in-shader; the shared GBuffer is
//     authored in GL clip by every island, so consistency is what matters).
//   - Atlas uv: group sub-rect (push constants) plus the per-particle flipbook
//     frame when atlasColumns > 1, as the GL VS computes v_uv; head flag from
//     kind_flags bit 0.
// Native Slang port of vfx_particle.vert -- interface preserved exactly (locations
// 0..4/6/7, set 0 bindings 0/1, push constants; indexed variant adds location 5 and
// set 1 binding 1) -- see SLANG-CONVERT batch 07. U.worldToClipGL is `row_major`
// (SPIR-V ColMajor like the GLSL upload), so GLSL M * v is mul(transpose(M), v) and
// GLSL M[c][r] reads M[r][c]; GLSL mat2(a,b,c,d) column-fill is float2x2(a,c,b,d)
// row-fill here (docs/shaders-slang.md).
#include "../include/axis.slang"

struct Particle {
    float3  position;  uint _pad0;    // 0 / 12: group index on the indexed path
    float4  color;                     // 16
    float3  velocity;  uint  kind_flags; // 32 / 44
    float lifetime;  float age;      // 48 / 52
    float size;      uint  atlasIndex; // 56 / 60
};
[[vk::binding(1, 0)]] StructuredBuffer<uint> words; // scalar-packed: 16 words/legacy particle, 10/indexed vertex
float2 read2(uint at) { return asfloat(uint2(words[at], words[at+1u])); }
float3 read3(uint at) { return asfloat(uint3(words[at], words[at+1u], words[at+2u])); }
float4 read4(uint at) { return asfloat(uint4(words[at], words[at+1u], words[at+2u], words[at+3u])); }
Particle readParticle(uint index) {
    uint b = index * 16u;
    return Particle(read3(b), words[b+3u], read4(b+4u),
        read3(b+8u), words[b+11u], asfloat(words[b+12u]),
        asfloat(words[b+13u]), asfloat(words[b+14u]), words[b+15u]);
}

struct VfxVsParams {
    row_major float4x4 worldToClipGL;   // SAME 16 raw floats as GL GL_FALSE upload
    float4 camRight;        // xyz = GL-world-space camera right (w unused)
    float4 camUp;           // xyz = GL-world-space camera up    (w unused)
};
[[vk::binding(0, 0)]] ConstantBuffer<VfxVsParams> U;

// Per-group atlas sub-rect; LOCKSTEP with VfxGroupPush in vulkan_vfx_island.cpp.
struct VfxGroupPush {
    float2 uvOffset;
    float2 uvSize;
    uint atlasColumns;   // 0 / 1 = static, > 1 = flipbook (frame = atlasIndex)
    uint blendMode;      // VFX blend recipe, VFX_ADD_*
};
[[vk::push_constant]] VfxGroupPush G;

#ifdef VFX_INDEXED
struct Group {
    float2 uvOffset;
    float2 uvSize;
    uint atlasColumns;
    uint blendMode;
    uint page;
    uint blend;   // island blend mode 0/1/2/3/4/5; the fragment shader weights it for the premultiplied fold
};
[[vk::binding(1, 1)]] StructuredBuffer<Group> groups;
#endif

// Atlas UVs for the four billboard corners (normalized [0,1]).
static const float2 kCornerUv[4] = { float2(0.0, 0.0), float2(1.0, 0.0), float2(0.0, 1.0), float2(1.0, 1.0) };
// Two CCW triangles per quad (matches the GL VS winding fix).
static const int kCornerIdx[6] = { 0, 1, 2, 2, 3, 1 };

// Group additive mode (push constant blendMode).
static const uint ADDITIVE_ONE_ONE = 2u;   // pure additive (GL OneOne); ADDITIVE_* mirrors VfxAdditive in vulkan_vfx_island.cpp

// SHADERIZE-01 (gate MC2_VFX_TUBE_VS): SoA tube ribbons, push atlasColumns 0xfffffffc. Record layout: GameOS/gameos/vfx_tube_soa.h.
// The instance index is the ribbon header's word offset in words[]; vertexID is ribbon-local. The CPU twin is appendRibbon
// (gos_particle_bridge_tube.cpp) with beam_vfx.h tubeForeshorten / clampSection; constants mirror beam_vfx.h.
static const uint kTubeVerts = 32u;      // kTubeRibbons(4) * kSections(4) * 2
static const float kMinTubePx = 6.4;
static const float kMinBeamPx = 8.0;
// beam_vfx.h sectionPx: MC2-world ends through the terrain MVP; camRight.w / camUp.w are 2 / width and 2 / height.
float tubeSectionPx(float3 e0, float3 e1) {
    float4 c0 = mul(transpose(U.worldToClipGL), float4(e0, 1.0));
    float4 c1 = mul(transpose(U.worldToClipGL), float4(e1, 1.0));
    if (!(c0.w > 1e-3) || !(c1.w > 1e-3)) return -1.0;
    float dx = (c0.x / c0.w - c1.x / c1.w) / U.camRight.w;
    float dy = (c0.y / c0.w - c1.y / c1.w) / U.camUp.w;
    return sqrt(dx * dx + dy * dy);
}
void tubeSoaVertex(uint i, uint hdr, out float3 worldPos, out float4 color, out float2 uv, out uint flags) {
    uint soa = words[hdr];
    uint n = words[hdr + 1u];
    uint op = words[hdr + 3u];
    flags = words[hdr + 2u];
    float3 p = read3(soa + i * 3u);
    color = read4(soa + n * 3u + i * 4u);
    uv = read2(soa + n * 7u + i * 2u);
    if (op == 1u) {
        // Laser tube (tubeForeshorten): colour.a = this ribbon's share of the section's projected width; a section thinner than
        // kMinTubePx is widened about the axis. The CPU writes alpha 1 to the first 32 vertices of a tube that is not 32 long.
        if (n != kTubeVerts) {
            if (i < kTubeVerts) color.a = 1.0;
        } else {
            uint s = (i >> 1u) & 3u;
            float px[4];
            float norm = 0.0;
            bool clipped = false;
            for (uint r = 0u; r < 4u; ++r) {
                uint j = r * 8u + s * 2u;
                float w = tubeSectionPx(read3(soa + j * 3u), read3(soa + j * 3u + 3u));
                clipped = clipped || w < 0.0;
                px[r] = max(0.0, w);
                norm += px[r] * px[r];
            }
            norm = sqrt(2.0 * norm / 4.0);
            if (!clipped && norm > 1e-3 && norm < kMinTubePx) {
                uint j = i & ~1u;
                float3 a = read3(soa + j * 3u), b = read3(soa + j * 3u + 3u);
                float3 mid = 0.5 * (a + b), h = 0.5 * (b - a) * (kMinTubePx / norm);
                p = (i & 1u) != 0u ? mid + h : mid - h;
            }
            color.a = norm > 1e-6 ? clamp(px[i >> 3u] / norm, 0.0, 1.0) : 1.0;
        }
    } else if (op == 2u) {
        // PPC (clampSection, kMinBeamPx): a thinner cross-section widens and its energy falls by the same ratio.
        uint j = i & ~1u;
        float3 a = read3(soa + j * 3u), b = read3(soa + j * 3u + 3u);
        float w = tubeSectionPx(a, b);
        float f = 1.0;
        if (w >= 0.0 && w < kMinBeamPx) {
            if (w < 0.05) {
                f = 0.0;
            } else {
                float3 mid = 0.5 * (a + b), h = 0.5 * (b - a) * (kMinBeamPx / w);
                p = (i & 1u) != 0u ? mid + h : mid - h;
                f = w / kMinBeamPx;
            }
        }
        color.a *= f;
    }
    // Ops 1/2 carry MC2 world (the CPU path swaps them and the compact branch swaps back); op 0 is the RenderVertex space.
    worldPos = op == 0u ? mc2ToRender(p) : p;
}

struct VSOut {
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv;
    [[vk::location(1)]] float4 color;
    [[vk::location(2)]] nointerpolation uint flags;
    [[vk::location(3)]] float4 vegData;
    [[vk::location(4)]] float2 vegAux;
#ifdef VFX_INDEXED
    [[vk::location(5)]] nointerpolation uint page;
#endif
    [[vk::location(6)]] nointerpolation uint blend;
    [[vk::location(7)]] float3 worldPos;
};
[shader("vertex")]
VSOut main(uint vertexID : SV_VulkanVertexID, uint instanceID : SV_VulkanInstanceID)
{
    VSOut o;
    o.position = float4(0.0);
    o.uv = float2(0.0);
    o.color = float4(0.0);
    o.flags = 0u;
    o.vegData = float4(0.0);
    o.vegAux = float2(0.0);
#ifdef VFX_INDEXED
    o.page = 0u;
#endif
    o.blend = 0u;
    o.worldPos = float3(0.0);
#ifdef VFX_INDEXED
    uint record = G.atlasColumns == 0xffffffffu ? vertexID : vertexID / 6u;
    Group g = groups[words[record * 16u + 3u]];
    o.page = g.page; o.blend = g.blend;
#else
    // Keep the original page-binding shader usable without descriptor indexing.
    #define g G
    o.blend = G.blendMode;
#endif
    o.vegData=float4(0.0); o.vegAux=float2(0.0);   // vegetation has its own vertex shader (vfx_vegetation.vert); the fragment shader still reads these
    if (G.atlasColumns == 0xfffffffdu || G.atlasColumns == 0xfffffffcu) {
        if (G.atlasColumns == 0xfffffffcu) {
            tubeSoaVertex(vertexID, instanceID, o.worldPos, o.color, o.uv, o.flags);
        } else {
            uint b = vertexID * 10u;
            o.worldPos = mc2ToRender(read3(b));
            o.color = read4(b+3u); o.uv = read2(b+7u); o.flags = words[b+9u];
        }
        o.position = mul(transpose(U.worldToClipGL), float4(o.worldPos, 1.0));
        if ((o.flags & 128u) != 0u)
            o.position.xy += o.uv * float2(U.camRight.w, U.camUp.w) * o.position.w;
        // Laser beams (bit 12): the muzzle end sits inside the shooter's hull and would fail the depth test, so the first ~120 world
        // units get a depth-only pull toward the camera (screen position unchanged), fading to none: terrain and buildings
        // further along still hide the beam.
        if ((o.flags & 4096u) != 0u) {
            // Dev depth modes (MC2_BEAM_DEV, flag bits 6/8): 0 default (300u pull held 600u then fading out by 1200u so a lamp head or hull near the muzzle cannot cut the beam, far terrain still hides it), 1 no pull, 2 constant pull, 3 always on top (the old sprite beam).
            uint dev = ((o.flags >> 6u) & 1u) | (((o.flags >> 8u) & 1u) << 1u);
            if (dev == 3u) {
                o.position.z = o.position.w;
            } else if (dev != 1u) {
                float pull = dev == 2u ? 300.0 : 300.0 * (1.0 - smoothstep(600.0, 1200.0, o.uv.x));
                if (((o.flags >> 13u) & 7u) >= 5u) pull = 12.0;   // PPC arcs/core fly free of the shooter: only a small lift off the ground and tube
                // The laser tube never lifts more than half its view depth: a point nearer than the pull lands behind the camera and
                // its lifted depth is garbage.
                if (((o.flags >> 13u) & 7u) < 5u) pull = min(pull, 0.5 * o.position.w);
                float3 toCam = normalize(cross(U.camRight.xyz, U.camUp.xyz));
                float4 lifted = mul(transpose(U.worldToClipGL), float4(o.worldPos - toCam * pull, 1.0));
                if (lifted.w > o.position.w) lifted = mul(transpose(U.worldToClipGL), float4(o.worldPos + toCam * pull, 1.0));   // pick the direction that approaches the camera
                o.position.z = lifted.z / lifted.w * o.position.w;
            }
        }
        return o;
    }
    // Native mesh/ribbon vertices share the 64-byte frame-ring stride.
    if (g.atlasColumns == 0xffffffffu) {
        Particle p = readParticle(vertexID);
        // The terrain MVP includes the MC2-to-render conversion. Native
        // gosFX geometry is already in render space, so convert it back first.
        float3 world = mc2ToRender(p.position);
        o.worldPos = world;
        o.position = mul(transpose(U.worldToClipGL), float4(world, 1.0));
        // Surface flares need depth clearance, but moving their world corners
        // toward the camera enlarges explosions. Preserve authored screen size.
        if ((p.kind_flags & 64u) != 0u && g.blendMode == ADDITIVE_ONE_ONE) {
            float3 liftedWorld = world - normalize(cross(U.camRight.xyz, U.camUp.xyz))
                             * min(4.0 * p.size, 0.25 * max(o.position.w, 0.0));
            float4 lifted = mul(transpose(U.worldToClipGL), float4(liftedWorld, 1.0));
            o.position.z = lifted.z / lifted.w * o.position.w;
        }
        // PointCloud retains the original screen-sized right triangle.
        if ((p.kind_flags & 128u) != 0u)
            o.position.xy += float2(p.velocity.x * U.camRight.w, p.velocity.y * U.camUp.w) * o.position.w;
        o.uv = p.velocity.xy;
        o.color = p.color;
        o.flags = p.kind_flags;
        return o;
    }
    uint particleId = vertexID / 6u;
    int  cornerSlot = int(vertexID % 6u);
    int  cornerIdx  = kCornerIdx[cornerSlot];

    Particle p = readParticle(particleId);

    // Aspect-scaled corner with in-plane spin (velocity.xyz = sizeX,sizeY,spin
    // from the oracle path; 0,0,0 from placeholder). Mirrors the GL VS floors.
    float sizeFloor = (p.lifetime > 0.5) ? 1.0 : 8.0;
    float sX = (p.velocity.x > 0.0) ? max(p.velocity.x, 4.0) : max(p.size, sizeFloor);
    float sY = (p.velocity.y > 0.0) ? max(p.velocity.y, 4.0) : max(p.size, sizeFloor);
    float2 unitCorner = (kCornerUv[cornerIdx] - float2(0.5)) * 2.0;   // [-1,1]
    float cs = cos(p.velocity.z);
    float sn = sin(p.velocity.z);
    // GLSL mat2(cs, sn, -sn, cs) column-fill is the row-fill float2x2(cs, -sn, sn, cs) here.
    float2 corner = mul(float2x2(cs, -sn, sn, cs), unitCorner * float2(sX, sY));

    float3 stuffCenter = p.position.xyz;
    float3 glCenter    = mc2ToRender(stuffCenter);
    // Beam heads and additive flares sit on the surface they hit and would fail the depth test there, so lift them
    // toward the camera. Smoke, dust and alpha sprites keep true depth. The lift never crosses the near plane.
    bool pulled = ((p.kind_flags & 1u) != 0u) || (g.blendMode == ADDITIVE_ONE_ONE);
    float liftedDepth = 0.0;
    if (pulled) {
        float3  toCamera = normalize(cross(U.camRight.xyz, U.camUp.xyz));
        float4 clipC     = mul(transpose(U.worldToClipGL), float4(glCenter, 1.0));
        float viewW    = clipC.w;
        float nearD    = U.worldToClipGL[2][3] / (U.worldToClipGL[2][2] - 1.0);
        float room     = clamp(viewW - max(nearD, 0.0) * 1.05 - 0.01, 0.0, 0.5 * max(viewW, 0.0));
        float4 lifted = mul(transpose(U.worldToClipGL), float4(glCenter - toCamera * min(4.0 * max(sX, sY), room), 1.0));
        // Depth-only clearance: billboard corners retain authored projection.
        liftedDepth = lifted.z / lifted.w;
    }
    float3 worldPos    = glCenter
                     + U.camRight.xyz * corner.x
                     + U.camUp.xyz    * corner.y;

    o.worldPos = worldPos;
    o.position = mul(transpose(U.worldToClipGL), float4(worldPos, 1.0));
    if (pulled) o.position.z = liftedDepth * o.position.w;

    float2 frameOffset = float2(0.0);
    if (g.atlasColumns > 1u) {
        frameOffset = float2(float(p.atlasIndex % g.atlasColumns), float(p.atlasIndex / g.atlasColumns));
    }
    o.uv      = g.uvOffset + (frameOffset + kCornerUv[cornerIdx]) * g.uvSize;
    o.color   = p.color;
    o.flags = (p.kind_flags & 1u) | (g.blendMode == ADDITIVE_ONE_ONE ? 2u : 0u);
    return o;
}

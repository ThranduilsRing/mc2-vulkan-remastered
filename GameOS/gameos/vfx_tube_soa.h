#pragma once
// SHADERIZE-01 : tube ribbons reach the VFX island as SoA records and vfx_particle.vert expands them; no per-vertex AoS
// repack, no CPU beam math. Gate MC2_VFX_TUBE_VS (default 1; 0 = the CPU RenderVertex repack in gos_particle_bridge_tube.cpp).
// No Vulkan here; the same flags/op helpers feed both paths so the per-vertex flags word cannot drift between them.
//
// RECORD LAYOUT (the delivery format SHADERIZE-00, the GPU missile salvo, writes): all words live in the island's particle
// binding (set 0 binding 1, `words[]`, dynamic offset = the frame span's particle region), after the frame's RenderVertex array.
//
//   SoA block (per ribbon, at header.soaWord; exactly gos_tube_ribbon_enqueue's arena layout, memcpy'd):
//       float position[numVerts][3]   MC2 world for beam ops 1/2; for op 0 the same space RenderVertex::position carries today
//       float color[numVerts][4]      0..1 (beam: colour.a is overwritten by the op's foreshortening / energy factor)
//       float uv[numVerts][2]
//   Header (16 B, 4 words, one per ribbon):
//       word 0  soaWord    word offset of the SoA block inside words[]
//       word 1  numVerts   ribbon vertices; every index of the ribbon is local (0..numVerts-1)
//       word 2  flags      the RenderVertex::flags word every vertex of the ribbon carries (ribbonFlags below)
//       word 3  op         VfxTubeOp: 0 plain (VS applies mc2ToRender), 1 laser tube (tubeForeshorten), 2 PPC (clampSection)
//   Draw: vkCmdDrawIndexed(indexCount, 1, firstIndex, vertexOffset 0, firstInstance = header WORD offset in words[]), uint32
//   ribbon-local indices; one draw per ribbon in enqueue order. A GPU writer emits VkDrawIndexedIndirectCommand with the same
//   firstInstance meaning (needs drawIndirectFirstInstance) and writes SoA blocks + headers into the same region.
#include <cstdint>
#include "beam_vfx.h"
#include "vulkan_vfx_geometry.h"

inline constexpr uint32_t kVfxSoaTubeAtlas = 0xfffffffcu;   // VfxParticleDraw::atlasColumns / push atlasColumns sentinel (VS branch)

inline constexpr uint32_t VfxTubeOpPlain = 0, VfxTubeOpLaserTube = 1, VfxTubeOpPpcClamp = 2;   // header op word

struct VfxTubeSoaHeader {
    uint32_t soaWord = 0;
    uint32_t numVerts = 0;
    uint32_t flags = 0;
    uint32_t op = VfxTubeOpPlain;
};
static_assert(sizeof(VfxTubeSoaHeader) == 16);

namespace mc2vfx {

// The per-vertex flags appendRibbon wrote for every vertex of a ribbon (they do not depend on the vertex).
inline uint32_t tubeRibbonFlags(int blend, bool untextured) {
    const unsigned mode = static_cast<unsigned>(blend) & 255u;
    if ((blend & mc2::beam_vfx::kBeamBlendBit) != 0)
        return VfxGeometryTube | VfxGeometryUntextured | 512u | mc2::beam_vfx::vertexFlags(blend);
    constexpr uint32_t clampUv = 16u;   // vfx_particle.frag geometry UV policy
    // Bit 11 of the blend word marks missile smoke puffs (local uv + seed; the fragment shader erodes their edge); bit 9 is the beam lane's.
    const bool smokePuff = (blend & (2048 | 512)) == 2048;
    return VfxGeometryTube | (mode == 2 ? VfxGeometryOneOne : 0u) | ((blend & 256) != 0 ? clampUv : 0u) |
           (mode == 4 || mode == 5 ? 512u : 0u) | (mode == 3 ? 1024u : 0u) | (untextured ? VfxGeometryUntextured : 0u) |
           (smokePuff ? 2048u : 0u);
}

// What the CPU path does to a ribbon's positions before the island (with an MVP and a viewport, which both paths require):
// beams with an even vertex count get the laser-tube foreshortening (profiles 1..4) or the PPC section clamp, then the axis swap;
// an odd-count beam and every non-beam ribbon pass through.
inline uint32_t tubeRibbonOp(int blend, unsigned numVerts) {
    if ((blend & mc2::beam_vfx::kBeamBlendBit) == 0 || (numVerts & 1u) != 0) return VfxTubeOpPlain;
    return ((static_cast<unsigned>(blend) >> 10) & 7u) < 5u ? VfxTubeOpLaserTube : VfxTubeOpPpcClamp;
}

}  // namespace mc2vfx

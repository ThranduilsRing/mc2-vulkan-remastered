// Native triangle input to the VFX island's shared frame ring.
// The 64-byte record shares the particle SSBO stride; geometry draws use one
// record per vertex rather than the billboard's six procedural vertices.
#pragma once
#include <cstdint>
#include <cstddef>
#include <span>
#include "vulkan_vfx_island.h"

inline constexpr uint32_t kVfxGeometryAtlas = 0xffffffffu;
inline constexpr uint32_t kVfxVegetationAtlas = 0xfffffffeu;
inline constexpr uint32_t kVfxCompactGeometryAtlas = 0xfffffffdu;
// 40-byte scalar-packed vertices (fx::RenderVertex), with uint32 indices.
// start/count in each draw address indices; vertex indices remain global.
int mc2_vk_vfx_indexed_run(const void* vertices, uint32_t vertexCount,
    const uint32_t* indices, uint32_t indexCount, const VfxParticleDraw* draws,
    uint32_t drawCount, const float* mvp, const float* right, const float* up, int w, int h);
// Frame batch: between begin and end, mc2_vk_vfx_indexed_run only appends (vertices, indices and draws are copied) and returns 1;
// end records ONE render pass and ONE submit for everything appended, in append order (gosFX packets, tube ribbons, mesh effects).
extern "C" void mc2_vk_vfx_native_batch_begin();
extern "C" int mc2_vk_vfx_native_batch_end();
extern "C" int mc2_vk_vfx_native_batch_is_open();
// SHADERIZE-01 (MC2_VFX_TUBE_VS): SoA tube ribbons, record layout in vfx_tube_soa.h. Append-only into the open frame batch (in order
// with the other native runs); headers carry soaWord relative to `soaWords`, indices are ribbon-local, draws use kVfxSoaTubeAtlas and
// VfxParticleDraw::soaHeader. Returns 0 (nothing taken) when no batch is open or an argument is invalid.
struct VfxTubeSoaHeader;
int mc2_vk_vfx_tube_soa_append(const float* soaWords, uint32_t soaWordCount, const VfxTubeSoaHeader* headers, uint32_t headerCount,
    const uint32_t* indices, uint32_t indexCount, const VfxParticleDraw* draws, uint32_t drawCount, const float* mvp, int w, int h);
namespace mc2tex { struct TextureArrayCpu; }
void mc2_vk_vfx_vegetation_atlas(const mc2tex::TextureArrayCpu& atlas);
namespace mc2veg { struct CullParams; }
// GPU-culled vegetation draw (vulkan_vfx_island.cpp). False: nothing was submitted this frame.
bool mc2_vk_vfx_vegetation_run(const mc2veg::CullParams& params, const float* worldToClipGL, std::span<const uint32_t> visibility, int w, int h);
// Flags travel in a uint32_t shader field; keep the host constants the same type.
inline constexpr uint32_t VfxGeometryMesh = 4u;
inline constexpr uint32_t VfxGeometryTube = 8u;
inline constexpr uint32_t VfxGeometryUntextured = 32u;
inline constexpr uint32_t VfxGeometryOneOne = 2u;
struct VfxGeometryVertex {
    float position[3]{};
    float pad0{};
    float color[4]{};
    float uv[2]{};
    float pad1{};
    uint32_t flags{};
    float extra[4]{};
};
static_assert(sizeof(VfxGeometryVertex) == 64);
static_assert(offsetof(VfxGeometryVertex, color) == 16 && offsetof(VfxGeometryVertex, uv) == 32);
static_assert(offsetof(VfxGeometryVertex, flags) == 44 && offsetof(VfxGeometryVertex, extra) == 48);

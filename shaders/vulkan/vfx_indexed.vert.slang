// VFX_INDEXED variant of vfx_particle.vert.slang (CMake GLSL alias: -DVFX_INDEXED=1).
// Thin wrapper so the Slang glob emits vfx_indexed.vert.spv unchanged (batch 07).
#define VFX_INDEXED 1
#include "vfx_particle.vert.slang"

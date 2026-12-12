// VEGETATION_SHADE_EARLY_TESTS variant of vfx_vegetation.frag.slang (CMake GLSL alias:
// -DVEGETATION_SHADE_EARLY_TESTS=1). Thin wrapper so the Slang glob emits
// vfx_vegetation_shade.frag.spv unchanged (batch 07).
#define VEGETATION_SHADE_EARLY_TESTS 1
#include "vfx_vegetation.frag.slang"

// slang-allow-glsl: same bridge as terrain_tier1_baked. The scanned cliff's own colour shader (cache descriptors not needed: rock never reads the material cache).
#define TERRAIN_LIVE_ONLY 1
#define MC2_CLIFF_SHADER 1
#include "terrain/cliff_textures.slang"
#include "terrain_tier1_baked.frag.slang"

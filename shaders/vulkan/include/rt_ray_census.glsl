// PERF-52 ray census (queue 155): per-pass counters of the sun / tree / mover / lamp rays a receiver issues and of the work an existing exact
// skip saved. COMPILED OUT unless the shader is built with -DMC2_RT_RAY_CENSUS=1 (CMake option MC2_RT_RAY_CENSUS, default OFF): with it off
// every macro below expands to nothing, so the shipped SPIR-V is the same as before this file existed (no look change by construction).
// Counters never reset: the host (vk_rt_scene.cpp censusTick) logs the delta between two snapshots taken N frames apart, so a frame in
// flight at a snapshot moves at most one frame's counts between windows. Keep slot numbers in sync with GameOS/gameos/rt_ray_census.h
// (scripts/tests/test_rt_ray_census_slots.py pins the pair). Census builds are for counting only: never time a census build.
#ifndef MC2_RT_RAY_CENSUS_GLSL
#define MC2_RT_RAY_CENSUS_GLSL

#define RT_CENSUS_PIXELS            0   // receiver pixels that entered the ray-traced shadow block (the caller counts)
#define RT_CENSUS_NDOTL_SKIP        1   // static-prop sun term skipped because dot(N, sun) <= 0 (existing exact skip)
#define RT_CENSUS_CEIL_SKIP         2   // static-prop sun term skipped because its floor already reaches the ceiling (existing exact skip)
#define RT_CENSUS_SUN_CACHE_HIT     3   // static-prop sun term answered by the terrain sun cache (no ray)
#define RT_CENSUS_SUN_RING          4   // cache miss: the 16-ray penumbra ring ran
#define RT_CENSUS_SUN_RING_RAYS     5   // rays the ring actually issued (4..16 per ring)
#define RT_CENSUS_SUN_RING_CEIL_OUT 6   // rings that stopped after 4 rays because the result could not beat the ceiling (existing exact skip)
#define RT_CENSUS_SUN_SINGLE_RAY    7   // cache miss answered with one hard ray (ShadowSoften singleRay)
#define RT_CENSUS_MOVER_RAY         8   // mover (mech / live prop) hard rays issued
#define RT_CENSUS_TREE_RAY          9   // tree visibility queries issued
#define RT_CENSUS_TREE_FLOOR_SKIP   10  // tree ray skipped because the tree-free term is already at the sun floor (existing exact skip)
#define RT_CENSUS_LAMP_CALL         11  // lpa_rtLampVisibility calls that traced (lamp shadows on, ray span long enough)
#define RT_CENSUS_LAMP_SHORT_SKIP   12  // lamp calls skipped because tMax <= tMin + 1 (existing exact skip)
#define RT_CENSUS_LAMP_PROP_RAYS    13  // lamp rim rays against the static props
#define RT_CENSUS_LAMP_MOVER_RAYS   14  // lamp rim rays against the movers TLAS
#define RT_CENSUS_LAMP_UNBLOCKED    15  // lamp calls whose rays all missed: visibility 1.0, mix(1, 1, lit) == 1 exactly, the rays changed no bit
// TT-0 tree-receiver census (pass 2, color_prop_tier1.frag treeVisibility -> rtTreeSunVisibility look B). Slot 0 counts the tree fragments that asked for the
// sun ray, slot 3 the cache hits; the rest are below.
#define RT_CENSUS_TREE_RASTER_ZERO     16  // tree fragments whose raster visibility was already 0: the ray was not asked
#define RT_CENSUS_TREE_NDOTL_SKIP      17  // dot(N, sun) <= 0: answered 1 without a cache read or ray
#define RT_CENSUS_TREE_CACHE_SHADOWED  18  // cache hit that answered 0 (the other hits are lit: slot 3 minus this)
#define RT_CENSUS_TREE_MISS_UNUSABLE   19  // cache miss: footprint / not ready / sun mismatch / off the map / chunk not baked
#define RT_CENSUS_TREE_MISS_ABOVE      20  // cache miss: usable cell, the fragment is above the cell ceiling + tolerance (canopy over the terrain)
#define RT_CENSUS_TREE_MISS_OTHER      21  // cache miss: edge cell (word 0) or below the cell floor
#define RT_CENSUS_TREE_HARD_RAY        22  // hard rays against the 0x0C static props actually issued (= the three misses)
#define RT_CENSUS_TREE_HARD_BLOCKED    23  // of those, rays that hit a static prop
#define RT_CENSUS_SUN_RING_CUTOUT_RAYS 24  // ring rays past four equal ones, traced because a ray met a cutout (1119 arm D, spread origins)
#define RT_CENSUS_SLOTS             25
#define RT_CENSUS_PASSES            3   // MC2_RT_RAY_CENSUS_PASS: 0 terrain patches, 1 ShadowResolve (screen_shadow_rt), 2 tree receivers (color_prop_tier1)

#if defined(MC2_RT_RAY_CENSUS) && defined(MC2_RT_RAY_CENSUS_PASS)
// Binding 16 of the sun set: after the bake's 14/15 so the bake layout (kSunBakeBindings) keeps its slots. Host: vk_rt_descriptors.h.
#ifdef MC2_RT_RAY_CENSUS_SLANG
// Slang receivers (screen_shadow_csm via rt_sun_shadow.slang) include this file for the slot numbers and take the Slang buffer form.
// (the Slang buffer itself is declared in rt_sun_shadow.slang: the binding validator scans every included file's text, so the declaration must not sit in a file GLSL-bridge shaders include)
#define RT_CENSUS(slot) InterlockedAdd(rtRayCensus[uint(MC2_RT_RAY_CENSUS_PASS) * uint(RT_CENSUS_SLOTS) + uint(slot)], 1u)
#define RT_CENSUS_N(slot, n) InterlockedAdd(rtRayCensus[uint(MC2_RT_RAY_CENSUS_PASS) * uint(RT_CENSUS_SLOTS) + uint(slot)], uint(n))
#else
layout(std430, set=MC2_SUN_TLAS_SET, binding=16) buffer RtRayCensus { uint rtRayCensus[]; };
#define RT_CENSUS(slot) atomicAdd(rtRayCensus[uint(MC2_RT_RAY_CENSUS_PASS) * uint(RT_CENSUS_SLOTS) + uint(slot)], 1u)
#define RT_CENSUS_N(slot, n) atomicAdd(rtRayCensus[uint(MC2_RT_RAY_CENSUS_PASS) * uint(RT_CENSUS_SLOTS) + uint(slot)], uint(n))
#endif
#define RT_CENSUS_IF(cond, slot) if (cond) RT_CENSUS(slot)
#else
#define RT_CENSUS(slot)
#define RT_CENSUS_N(slot, n)
#define RT_CENSUS_IF(cond, slot)
#endif

#endif

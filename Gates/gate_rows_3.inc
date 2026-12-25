L(Lead1, "MC2_SHADER_HOT_RELOAD", Bool, false, "gameos", "", "", verified),
// SPIRV-CONSUMER-PILOT-BUILD-1: runtime SPIR-V consumer (postprocess pilot).
// history: docs/gate-history.md#MC2_SHADER_SPIRV
// history: docs/gate-history.md#MC2_SHADER_SPIRV_FATAL
// history: docs/gate-history.md#MC2_SHADOW_BOUNDED_NEAR_RADIUS
// history: docs/gate-history.md#MC2_SHADOW_CASTER_CULL_CACHE
// history: docs/gate-history.md#MC2_SHADOW_DEBUG_MODE
G("MC2_SHADOW_DEBUG_MODE", String, "", "post", "", "SHADOW-ENV-DEBUG-MODE-1: selects shadow debug map overlay without ImGui.", passthrough | registry(Trace, "MC2_DIAG_SHADOW_DEBUG_MODE", -1, false) | verified),
// history: docs/gate-history.md#MC2_SHADOW_DYNAMIC_PROP_CASTERS
// history: docs/gate-history.md#MC2_SHADOW_ENABLE
L(Lead0Kill, "MC2_SHADOW_ENABLE", Bool, true, "unclassified", "", "Dynamic object shadow caster pass (GpuStaticPropBatcher + GpuMechBatcher flushShadow).", passthrough | registry(Feature, "MC2_FEATURE_SHADOW_MAPS", 5, true) | verified),
// history: docs/gate-history.md#MC2_SHADOW_FRUSTUM_DIAG
// history: docs/gate-history.md#MC2_SHADOW_GUARD_CLAMPED_SUN
P("MC2_SHADOW_MECH_SOFT", Float, 1.0, "unclassified", "", "", clampRange(0.0, 4.0) | verified),
P("MC2_SHADOW_MOVER_SOFT", Float, 0.5, "post", "", "Mech shadow softness: the half-angle of the sun disk in degrees (0 = hard ray, 0.5 default, 1.5 max).", clampRange(0.0, 1.5) | verified),
// history: docs/gate-history.md#MC2_SHADOW_MIN_SUN_ALT
P("MC2_SHADOW_MOVER_SAMPLES", Int, 32, "post", "", "Spatial mover-shadow filter samples; independent of texture residency and static shadow quality.", clampRange(4, 32) | passthrough | verified),
// ShorelineLegacySuppress (SHORELINE-GLOW-1)
// kFeatureTable is indexed by RendererFeature, so this entry's position is
// its enum value (58).
L(Presence, "MC2_SHOT_RESULTS", Bool, false, "code", "", "", verified),
G("MC2_SHOT_SCREEN", String, "", "code", "", "Proof tool: screenshot a front-end screen (<id>[@N]: campaign_missions, logistics, mechbay, ...) after N settled frames, then exit.", passthrough | verified),
G("MC2_SIM_FAULT_INJECT", Int, 0, "code", "", "Test-only crash-bundle fault injection: 1 worker throw, 2 worker invalid-parameter, 3 hard overlap violation; 0 = off.", clampRange(0, 3) | passthrough | registry(Trace, "MC2_SIM_FAULT_INJECT", -1, false) | verified),
// ── SIM-IDENTITY-HASH-1 ────────────────────────────────────────────────
// Per-sim-frame world-state hash (mover positions / orientations / gesture
// + anim phase / target ids) feeding the refuse-to-grade gate in
// scripts/sim_identity.py. Mover nondeterminism is a DESYNC, not a metrics
// problem; this is the lockstep-game instrument for it.
//
// `defaultOn = true` is deliberate and load-bearing, NOT a copy-paste slip.
// The consumer is a gate that REFUSES to compare two capture arms whose
// worlds differ. A default-OFF producer would leave the block absent from
// every manifest, and "absent" is the one input the gate cannot grade -- so
// the refusal would fire on everything on day one, get called noise, and be
// switched off. Classified Trace because it emits diagnostic output only:
// the collector is read-only (getters only; the mutating zero-arg
// getMovePath() is deliberately never called) and changes no render, no
// gameplay and no sim state.
//
// The DEFAULT IS READ FROM code/sim_identity.cpp envOnOff(), which parses
// "0"/"false"/"off"/"no" as OFF -- unlike the neighbouring
// MC2_BRIDGE_MOVER_STATE, which is `getenv() != nullptr` and therefore
// ENABLES on `=0`. Do not "harmonize" these two; the difference is the fix.
// history: docs/gate-history.md#MC2_SIM_IDENTITY
// history: docs/gate-history.md#MC2_SIM_IDENTITY_TRACE
G("MC2_SIM_IDENTITY_TRACE", Bool, false, "code", "", "SIM-IDENTITY-HASH-1: emit one `[SIMID v1] simframe=N t=T n=C graded=.. visual=.. strict=..` line per SIM frame to stdout.", passthrough | registry(Trace, "MC2_SIM_IDENTITY_TRACE", -1, false) | verified),
// history: docs/gate-history.md#MC2_SIM_IDENTITY_TRACE_DETAIL
G("MC2_SIM_IDENTITY_TRACE_DETAIL", Bool, false, "code", "", "SIM-IDENTITY-HASH-1: with MC2_SIM_IDENTITY_TRACE on, additionally emit one `[SIMID v1 mover]` line per mover per sim frame.", passthrough | registry(Trace, "MC2_SIM_IDENTITY_TRACE_DETAIL", -1, false) | verified),
L(Lead0Kill, "MC2_SIM_OVERLAP", Bool, true, "code", "", "G7b: run the banked sim tick on a worker during snapshot drawing; 0 = serial loop (permanent serial harness mode: the determinism reference).", passthrough | verified),
P("MC2_SIM_OVERLAP_AUDIT", Int, 0, "code", "", "G7: 1 aborts on overlap violations; 2 also arms the render fence; 3..52 adds 0..(value-2) ms of jitter using a private RNG.", passthrough | clampRange(0, 52) | verified),
P("MC2_SIM_SPEED", Float, 1.0, "code", "", "SIM-SPEED-BUTTON-1: play (wall clock) = seed of the HUD/dev-shell dt multiplier; harness fixed-step clock, unfocused = floor(N) 1/30 s steps per drawn frame.", passthrough | clampRange(0.25, 4.0) | verified),
// BACKEND-DEFAULT-PARITY-1: skybox fog exclusion (was unregistered, and that
// is what let two readers disagree in silence for the whole life of the gate).
// history: docs/gate-history.md#MC2_SMART_LOAD
G("MC2_SLOT", String, "", "harness", "", "Harness-owned box wrapper metadata; ignored by the engine.", passthrough),
L(Lead0Kill, "MC2_SMART_LOAD", Bool, true, "code", "", "SMART-LOAD startup/mission-load perf path (logisticsdata.cpp).", registry(Feature, "MC2_FEATURE_SMART_LOAD", -1, true) | verified),
L(Lead0, "MC2_SMOKE_ACTIVE", Bool, false, "editor", "", "Editor smoke forwards --smoke-active to the playtest child.", passthrough | verified),
L(Presence, "MC2_SMOKE_FIXED_TIMESTEP", Bool, false, "gameos", "", "S9D deterministic clock.", passthrough | verified),
L(Lead0, "MC2_SMOKE_FREEZE_ANIM", Bool, false, "mclib", "", "Freeze mech gait and building animation frames (capture and SIMID determinism).", passthrough | verified),
P("MC2_SMOKE_MISSION_HOLD_SECS", Int, 0, "gameos", "", "Test hook (smoke mode): wait N seconds before the mission load starts, standing in for time spent at the menu.", passthrough | verified),
L(Presence, "MC2_SMOKE_MODE", Bool, false, "gameos", "", "", passthrough | verified),
G("MC2_SMOKE_SEED", String, "", "gameos", "", "", passthrough | verified),  // default not derivable from the tree
// history: docs/gate-history.md#MC2_SNAPSHOT_MECH_EXTRACT
L(Lead0, "MC2_SNAPSHOT_MECH_EXTRACT", Bool, false, "mech", "", "MECH-EXTRACTION-0: mech snapshot extraction (observe-only, no GL mutation).", passthrough | registry(Trace, "MC2_DIAG_SNAPSHOT_MECH_EXTRACT", -1, false) | verified),
L(Presence, "MC2_SOAK_AUTOWIN", Bool, false, "code", "", "", passthrough | verified),
L(Presence, "MC2_SOAK_AUTOWIN_COUNTDOWN", Bool, false, "code", "", "With MC2_SOAK_AUTOWIN: end the mission through the normal results countdown (resultsDone on the sim worker) instead of the instant WIN_BIG.", passthrough | verified),
L(Presence, "MC2_SOAK_AUTO_PURCHASE", Bool, false, "code", "", "SOAK-AUTO-PURCHASE-1 (MC2_SOAK_AUTO_PURCHASE).", verified),
L(Presence, "MC2_SOAK_CHECK_SCREENS", Bool, false, "code", "", "SOAK-SCREEN-CHECK-1 (MC2_SOAK_CHECK_SCREENS).", verified),
L(Presence, "MC2_SOAK_KILL_ENEMY", Bool, false, "code", "", "--- MC2_SOAK_KILL_ENEMY ------------------------------------------------- When set, kills one random live enemy BattleMech before autowin fires so the...", verified),
L(Presence, "MC2_SOAK_LANCE_RANDOM", Bool, false, "code", "", "SOAK-LANCE-RANDOM-1 (MC2_SOAK_LANCE_RANDOM).", verified),
P("MC2_SOAK_LOSE_MISSION", Int, 0, "code", "", "With MC2_SOAK_AUTOWIN: =N makes the N-th mission end of the run a loss instead of a win (test of the save after a lost mission).", verified),
L(Presence, "MC2_SOAK_PILOT_PROMOTE", Bool, false, "code", "", "--- MC2_SOAK_PILOT_PROMOTE ---------------------------------------------- Grants a deployed pilot enough skill delta to cross the next rank threshold, then...", verified),
// GitHub-issue fix batch 2026-07-16 (issues #42a, #50, #34)
// history: docs/gate-history.md#MC2_SOAK_SALVAGE_TRADEMOVER
L(Presence, "MC2_SOAK_SALVAGE_TRADEMOVER", Bool, false, "code", "", "ISSUE-42a repro fixture (code/mission.cpp soak harness): with MC2_SOAK_AUTOWIN + MC2_SOAK_KILL_ENEMY, exercises the REAL mid-mission salvage-craft flow...", passthrough | registry(Trace, "MC2_TRACE_SOAK_SALVAGE_TRADEMOVER", -1, false) | verified),
L(Presence, "MC2_SOAK_SCRIPTED_RESULTS", Bool, false, "code", "", "Soak + MC2_INPUT_SCRIPT: the script takes the salvage and pilot screens; the soak neither dismisses them nor salvages itself. OFF = the soak does.", verified),
L(Presence, "MC2_SOAK_STOP_AT_BAY", Bool, false, "code", "", "SOAK-STOP-AT-BAY-1 (MC2_SOAK_STOP_AT_BAY).", verified),
P("MC2_SOAK_WIN_AFTER_SEC", Float, 5.0, "code", "", "Seconds of scenario time before the soak autowin fires; negative clamps to 0.", clampRange(0.0, 3.4e38) | passthrough | verified),
// META-FIX-BATCH-1 (recurrence-proofing, designs C + E — 2026-07-16)
// history: docs/gate-history.md#MC2_SPOTLIGHT_DIRECTION_FIX
G("MC2_SPOTLIGHT_DIRECTION_FIX", Enum, "0", "code", "", "SPOTLIGHT-DIRECTION-1: fixes two coordinate-space defects at the building/guard-tower spotlight registration site (mclib/bdactor.cpp).", passthrough | registry(Trace, "MC2_SPOTLIGHT_DIRECTION_FIX", -1, false) | tokens("0|1|2") | verified),
// SP-BATCHER-ALPHASCAN-GATE-1 (framebudget-2 perf).
// BUILDING-GLASS-1: dither-glass translucency for static-prop ALPHA_TEST packets.
// SSAO-BLUR-1: the missing denoise. Killswitch, NOT an opt-in -- default ON
// whenever SSAO runs, because the un-blurred chain is not a shippable config.
G("MC2_STABLE_LIGHT_SKIP", Bool, true, "props", "", "Std Bool row: any text other than 0/false/off/no/1/true/on/yes (e.g. =2) still reads as on but is reported badvalue, which MC2_CONFIG_STRICT=1 turns fatal.", passthrough | verified),
// history: docs/gate-history.md#MC2_STATICPROP_BC7
// Static-prop ORM (PBR) — load-only feature + trace
// history: docs/gate-history.md#MC2_STATICPROP_MATERIAL_PBR_SLOTS
L(Lead0Kill, "MC2_STATICPROP_RECIPE_SPOTLIGHT_SKIP", Bool, true, "props", "", "", passthrough | verified),
L(Presence, "MC2_STATIC_POP_SPLIT", Bool, false, "props", "", "", verified),
G("MC2_STATIC_PRESENT_COMMIT", Bool, true, "code", "", "ENGINE-ARCH-01.5: tick-originated draw writes of static appearances are recorded and applied by presentation; 0 = legacy direct write.", passthrough | verified),
// history: docs/gate-history.md#MC2_STATIC_PROP_BUILDING_SHADOW_REBAKE_TEST_DESTROY_AT_FRAME
P("MC2_STATIC_PROP_BUILDING_SHADOW_REBAKE_TEST_DESTROY_AT_FRAME", Int, -1, "code", "", "STATIC-BLDG-SHADOW-REBAKE-1: deterministic repro hook (test-only, no production callers).", passthrough | registry(Trace, "MC2_STATIC_PROP_BUILDING_SHADOW_REBAKE_TEST_DESTROY_AT_FRAME", -1, false) | verified),
// SPFLUSH-COST-SPLIT-1: RDTSC decomposition of StaticPropRegistryFlush hot zone.
P("MC2_STATIC_PROP_GLOBAL_CAP", Int, 131072, "props", "", "", verified),
L(Lead0P, "MC2_STATIC_PROP_GLOBAL_POOL_LEGACY", Bool, false, "props", "", "", verified),
// ── IBL-ROTATION-LAND-1 ────────────────────────────────────────────────
// Both rows live in kAuxEnvVars, not kFeatureTable: kFeatureTable is
// INDEXED BY RendererFeature and neither of these needs an enum ordinal --
// nothing dispatches on them, the only consumer is a uniform upload. Same
// placement rationale as MC2_FEATURE_WATER_SHORE_MEANDER above.
G("MC2_STATIC_PROP_LATE_SPAWN_REG", Bool, false, "props", "", "Set MC2_STATIC_PROP_LATE_SPAWN_REG=1 to opt in (default OFF as of 2026-05-20).", verified),
G("MC2_STATIC_PROP_MISSION_LOAD_REG", Bool, true, "props", "", "Task 9 (Track B): mission-load + late-spawn registration ON by default.", verified),
L(Lead0, "MC2_STATIC_PROP_PICK", Bool, false, "code", "", "", verified),
L(Lead0Kill, "MC2_STATIC_PROP_SNAPSHOT_FILL_DIRTYONLY", Bool, true, "gameos", "", "", passthrough | verified),
L(Lead0, "MC2_STATIC_PROP_TRACE", Bool, false, "props", "", "Stage 2.C+ instrumentation: one-shot registered-types dump.", verified),
L(Presence, "MC2_STATIC_STALE_DROP_FATAL", Bool, false, "props", "", "Opt-in teeth for CI / bisection: abort on the regression signature.", passthrough | verified),
G("MC2_STATIC_UPDATE_TRACE", Bool, false, "terrain", "", "", verified),
// SunAxisFix (SUN-AXIS-FIX-1)
// kFeatureTable is indexed by RendererFeature, so this entry's position is
// its enum value (59).
// SunElevationFix (SUN-ELEVATION-FIX-1)
// kFeatureTable is indexed by RendererFeature, so this entry's position is
// its enum value (60).
// history: docs/gate-history.md#MC2_TACTICAL_ARC_OVERLAY
L(Lead0, "MC2_TACTICAL_ARC_OVERLAY", Bool, false, "code", "", "TACTICAL-ARC-OVERLAY-MVP-1: world-space range ring + facing line on each SELECTED mover, drawn in-scene by the debug renderer just before its flush...", registry(Trace, "MC2_FEATURE_TACTICAL_ARC_OVERLAY", -1, false) | verified),
L(DefOnAtoiNZ, "MC2_TACTIC_WEIGHTS", Bool, true, "code", "", "TACTIC-WEIGHTS-A: load [Tactics] block from <missionName>_ai.fit into tacticWeights[].", verified),
// TERRAIN-CLIFF-MATERIAL-TRIPLANAR-1: world-axis triplanar ROCK NORMAL + relief
// on steep terrain cells (terrain_lod_chunk.frag useTriplanarCliff branch,
// gos_terrain_lod_chunk.cpp kTglcCliffTriplanar upload). Samples the merged
// matNormalArray layer 5 (MAT_LAYER_MARBLE_CLIFF, mat5_normal.tga: rgb=normal,
// a=marble_cliff-derived displacement) projected from world axes so vertical
// faces stop showing the stretched top-down splat and read as real rock relief.
// Independent of any albedo path: the normal
// array is the always-loaded legacy terrain normal array, so this needs no
// albedo path. Default OFF -> uploads useTriplanarCliff=0 -> frag block no-op
// (byte-identical).
// TERRAIN-CACHE-PROTO: prototype under A/B review, default off (GameOS/gameos/vulkan_terrain_cache.h).
P("MC2_TERRAIN_AMPLIFY", Float, 0.0, "terrain", "", "TERRAIN-AMPLIFY-LAB: erosion-like gullies on steep non-standable ground, added once at map load; 0 = off (identical picture), 1 = default.", passthrough | clampRange(0.0, 4.0) | verified),
P("MC2_TERRAIN_LAYER_OFF", Int, 0, "terrain", "", "TERRAIN-AMPLIFY-LAB diagnostic: bit 1 rock layers off, bit 2 detail normals off, value/4 = view (1 tri normal, 2 material, 3 hollow, 4 height diff)", passthrough | clampRange(0, 31) | verified),
P("MC2_TERRAIN_GULLY", Float, 0.0, "terrain", "", "TERRAIN-AMPLIFY-LAB: 4-8 wu erosion gullies on slopes (normal + colour, in the shader, follows downhill); 0 = off, 1 = default.", passthrough | clampRange(0.0, 3.0) | verified),
P("MC2_TERRAIN_HEIGHTBLEND", Float, 0.0, "terrain", "", "TERRAIN-AMPLIFY-LAB: height-aware grass/dirt/rock borders (sharp, not noisy); 0 = off, 1 = default.", passthrough | clampRange(0.0, 3.0) | verified),
P("MC2_TERRAIN_GROUNDBREAK", Float, 0.0, "terrain", "", "TERRAIN-AMPLIFY-LAB: ground break-up, five noise octaves 0.45-34 m on value, relief, dust tint (NVIDIA forest demo formulas); 0 = off.", passthrough | clampRange(0.0, 3.0) | verified),
P("MC2_TERRAIN_ERODE", Float, 0.0, "terrain", "", "TERRAIN-AMPLIFY-LAB: eroded 4 wu height (stored per map, erosion_4x16.r16) as normal, shade and material in the terrain shader; 0 = off, 1 = on.", passthrough | clampRange(0.0, 2.0) | verified),
P("MC2_TERRAIN_ERODE_FILE", String, "", "terrain", "", "TERRAIN-AMPLIFY-LAB: path of the eroded-height sidecar (int16 delta, 1/2048 wu, 4 wu grid) instead of data/missions/<map>.beauty/erosion_4x16.r16.", passthrough | verified),
P("MC2_TERRAIN_AMPLIFY_DUMP", String, "", "terrain", "", "TERRAIN-AMPLIFY-LAB: folder; slope, curvature, flow, amp, detail maps are written there as PGM at map load.", passthrough | verified),
P("MC2_TERRAIN_CACHE", Int, 1, "terrain", "", "World-space terrain material cache (0 off, 1 on, 2 on with a level tint).", clampRange(0, 2) | passthrough | verified),
P("MC2_TERRAIN_CACHE_DETAIL", Int, 2, "terrain", "", "TERRAIN-CACHE-PROTO: near detail: 0 cached only, 1 live high-pass, 2 live normal and material AO.", clampRange(0, 2) | passthrough | verified),
P("MC2_TERRAIN_CACHE_L1_MUL", Int, 4, "terrain", "", "TERRAIN-CACHE-PROTO: level 1 texel as a multiple of the finest texel (4 = prior; lower = finer ground detail beyond the near window).", clampRange(1, 8) | passthrough | verified),
P("MC2_TERRAIN_CACHE_LIVE_REACH", Int, 2, "terrain", "", "TERRAIN-CACHE-PROTO: live detail reach: 0 finest texel only, 1 to level 1 (LOD1 chunks), 2 to level 2 (LOD2 too, default); fades at the edge.", clampRange(0, 2) | passthrough | verified),
P("MC2_TERRAIN_CACHE_TEXEL", Int, 50, "terrain", "", "TERRAIN-CACHE-PROTO: finest cache texel in 1/100 world unit.", clampRange(12, 400) | passthrough | verified),
// TERRAIN-CLIFF-DISPLACE S1: dense LOD0 cliff blocks (visualMode 3) displaced along the macro normal in terrain_cliff_displace.slang.
// Render-only; on by default at amplitude 60 (owner 12-22); =0 restores the flat cliffs. history: docs/gate-history.md#MC2_TERRAIN_CLIFF_DISPLACE (the old GL tess spike reused the name).
L(Lead0Kill, "MC2_TERRAIN_CLIFF_DISPLACE", Bool, true, "terrain", "", "TERRAIN-CLIFF-DISPLACE S1: vertex relief on impassable cliffs within 2500 wu (dense LOD0 mesh, 8 wu a vertex). Main view only.", verified),
P("MC2_TERRAIN_CLIFF_DISPLACE_AMP", Float, 60.0, "terrain", "", "TERRAIN-CLIFF-DISPLACE S1: outward cliff relief amplitude, world units (0 = off).", passthrough | clampRange(0.0, 64.0) | verified),
// GATE-REGISTRATION-BACKFILL-1 (terrain-V2 catch-up): register terrain-V2
// arc gates flagged UNREGISTERED by check-new-gates / check-env-registry.
// TERRAIN-CONTROLMAP-SAMPLE-1: authored RGBA control-map override replacing
// the colormap-colour material classifier (frag u_useControlMap).
// history: docs/gate-history.md#MC2_TERRAIN_CONTROLMAP
L(Lead0, "MC2_TERRAIN_CONTROLMAP", Bool, false, "terrain", "", "TERRAIN-CONTROLMAP-SAMPLE-1: load an authored per-mission RGBA control-map sidecar (data/missions/<stem>.beauty/control_map.png, vertex-resolution) that...", passthrough | registry(Feature, "MC2_TERRAIN_CONTROLMAP", -1, false) | verified),
P("MC2_TERRAIN_CONTROLMAP_ALBEDO_STRENGTH", Float, 0.0, "terrain", "", "", passthrough | verified),  // default not derivable from the tree
// history: docs/gate-history.md#MC2_TERRAIN_CONTROLMAP_FILE
G("MC2_TERRAIN_CONTROLMAP_FILE", String, "", "terrain", "", "TERRAIN-CONTROLMAP-SAMPLE-1: override the control-map sidecar path (default data/missions/<stem>.beauty/control_map.png).", passthrough | registry(Feature, "MC2_TERRAIN_CONTROLMAP_FILE", -1, false) | verified),
L(Lead0Kill, "MC2_TERRAIN_DEPTH_PREPASS", Bool, true, "terrain", "2027-03-16", "PERF-54 A1: terrain depth-only pre-pass, then the colour pass at depth EQUAL with no depth write. Default on; MC2_TERRAIN_DEPTH_PREPASS=0 opts out.", passthrough | verified),
L(Lead0Kill, "MC2_TERRAIN_INDIRECT", Bool, true, "terrain", "", "", passthrough | verified),
L(Lead0Kill, "MC2_TERRAIN_INDIRECT_MINE", Bool, true, "terrain", "", "", passthrough | verified),
L(Lead0Kill, "MC2_TERRAIN_LIGHTING_GPU", Bool, true, "terrain", "", "", passthrough | verified),
// NIGHT-LIGHT-POOLS-1: the LOD-chunk terrain consumes the per-frame terrain
// light pool (gos_terrain_lighting PackAndDispatch light SSBO) per-fragment,
// restoring stock-style night up-lighting on ground + cement pads.
P("MC2_TERRAIN_LOD_CHUNK_DIAG", Int, 0, "terrain", "", "", passthrough | verified),
P("MC2_TERRAIN_LOD_CHUNK_FORCE_LOD", Int, -1, "terrain", "", "", verified),
G("MC2_TERRAIN_MATERIAL_LIB_FILE", String, "", "terrain", "", "", passthrough | verified),  // default not derivable from the tree
// TERRAIN-OVERLAY-V2-PARITY-1: authored cement/pad/runway overlay sidecar.
// history: docs/gate-history.md#MC2_TERRAIN_OVERLAY_V2
L(Lead0, "MC2_TERRAIN_OVERLAY_V2", Bool, false, "terrain", "", "TERRAIN-OVERLAY-V2-PARITY-1: composite an authored world-XY-bounded cement/pad/runway overlay sidecar (data/missions/<stem>.beauty/overlay_v2.png...", passthrough | registry(Feature, "MC2_TERRAIN_OVERLAY_V2", -1, false) | verified),
// TERRAIN-OVERLAY-V2-DECAL-SUPPRESS-1.
// history: docs/gate-history.md#MC2_TERRAIN_OVERLAY_V2_DECAL_SUPPRESS
L(Lead0Kill, "MC2_TERRAIN_OVERLAY_V2_DECAL_SUPPRESS", Bool, true, "terrain", "", "TERRAIN-OVERLAY-V2-DECAL-SUPPRESS-1: in the static decal bake, skip legacy runway/road/cement decals for tiles fully inside the armed OVERLAY_V2 sidecar...", registry(Feature, "MC2_TERRAIN_OVERLAY_V2_DECAL_SUPPRESS", -1, true) | verified),
// history: docs/gate-history.md#MC2_TERRAIN_OVERLAY_V2_FILE
G("MC2_TERRAIN_OVERLAY_V2_FILE", String, "", "terrain", "", "TERRAIN-OVERLAY-V2-PARITY-1: override the overlay_v2 sidecar path (default data/missions/<stem>.beauty/overlay_v2.png).", passthrough | registry(Feature, "MC2_TERRAIN_OVERLAY_V2_FILE", -1, false) | verified),
// TERRAIN-CHUNK-POM-1: real view-vector parallax occlusion mapping on the
// LIVE LOD-chunk terrain path (gos_terrain_lod_chunk.cpp uploads,
// terrain_lod_chunk.frag chunkParallaxView). Gate OFF preserves the legacy
// faux-view-vector chunkParallax output VERBATIM (supervisor ruling:
// byte-identity INCLUDES the faux shear — pomParams is NOT zeroed when OFF).
// history: docs/gate-history.md#MC2_TERRAIN_SHADOW_GUARD_CLAMPED_SUN
L(Lead0Kill, "MC2_TERRAIN_SHORELINE", Bool, true, "terrain", "", "", passthrough | verified),

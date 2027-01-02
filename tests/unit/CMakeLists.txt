# tests/unit/CMakeLists.txt
# doctest-based unit tests for pure-logic MC2 code.
# Tier 2 of the testing strategy (docs-history-1231 tag: docs/testing-strategy.md).
#
# STANDALONE BUILD (preferred -- leaves the main build64/ cache untouched):
#   cmake -S tests/unit -B build64-tests -G "Visual Studio 17 2022" -A x64
#   cmake --build build64-tests --config RelWithDebInfo --target mc2_tests
#   build64-tests/RelWithDebInfo/mc2_tests.exe
#
# Pure-logic only -- the test target deliberately avoids pulling in OpenGL,
# SDL, FFmpeg, or file I/O. Anything dragging those in either:
#   (a) gets factored into a header-only / leaf TU first (preferred --
#       most candidates here are already small files that could land that
#       way), or
#   (b) gets a narrowly-scoped target_sources entry that picks ONE .cpp
#       from the engine without its transitive .cpp neighbors.
#
# Vulkan-prep angle: the more units we get into a no-GL-context test
# target, the more code that survives the eventual RHI port unchanged.
# Tests of pure CPU logic outlive every renderer rewrite.

cmake_minimum_required(VERSION 3.16)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/Mc2Vcpkg.cmake")
project(mc2_tests CXX)

# Informational BV core and offline calibration adapter share the same function.
add_executable(mc2_bv_calibration ../../code/battle_value.cpp)
target_compile_definitions(mc2_bv_calibration PRIVATE MC2_BV_REPORT_MAIN)
target_compile_features(mc2_bv_calibration PRIVATE cxx_std_17)

enable_language(C)
# Mc2Standalone first: its MC2_COMPILE_CACHE /Zi -> /Z7 swap must reach enet's C flags, or sccache
# fails to collect enet.pdb in cached harness trees.
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/Mc2Standalone.cmake")
add_subdirectory(../../3rdparty/enet enet EXCLUDE_FROM_ALL)
set(PLUM_NO_EXAMPLE ON CACHE BOOL "" FORCE)
add_subdirectory(../../3rdparty/libplum plum EXCLUDE_FROM_ALL)

# Resolve the worktree root (this CMakeLists lives at <root>/tests/unit/).
get_filename_component(MC2_WORKTREE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
# Shared cache path normalization must not replay another checkout's __FILE__.
string(SHA256 MC2_UNIT_SOURCE_ID "${MC2_WORKTREE_ROOT}")
# Not the game sources and stubs every test program links: they open no file by __FILE__ (messages only), and with it no checkout could
# reuse another one's cached objects (12-24: 64% of all test compiling).
set(_mc2_shared_objects "$<OR:$<STREQUAL:$<TARGET_PROPERTY:NAME>,mc2_unit_support>,$<STREQUAL:$<TARGET_PROPERTY:NAME>,mc2_unit_stubs>>")
add_compile_definitions("$<$<NOT:${_mc2_shared_objects}>:MC2_UNIT_SOURCE_ID=\"${MC2_UNIT_SOURCE_ID}\">")
find_package(Python3 REQUIRED COMPONENTS Interpreter)   # before its first use: without it the generator below is an empty command
add_custom_target(mc2_unit_sim_identity
    COMMAND "${CMAKE_COMMAND}" -P "${MC2_WORKTREE_ROOT}/cmake/CheckSimulationRules.cmake"
    COMMAND "${Python3_EXECUTABLE}" "${MC2_WORKTREE_ROOT}/cmake/gen_build_fingerprint.py"
        --out "${CMAKE_CURRENT_BINARY_DIR}/generated/build_fingerprint.h" --src "${MC2_WORKTREE_ROOT}"
    BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/generated/sim_code_identity.h)
include_directories(${CMAKE_CURRENT_BINARY_DIR}/generated)

set_source_files_properties(${MC2_WORKTREE_ROOT}/RenderCore/KtxBasis.cpp PROPERTIES COMPILE_DEFINITIONS NDEBUG)  # vendored basisu asserts do not compile under clang
add_executable(mc2_tests
    test_explosion_pieces.cpp
    test_mission_end.cpp
    test_san_fault.cpp
    test_toy_scene.cpp
    test_building_overlay_rect.cpp
    test_terrain_deform_stamp.cpp   # MODDING-11.3: impact-crater stamp for the visual height bake
    test_career.cpp
    test_career_blocks.cpp
    test_career_content.cpp
    test_career_story.cpp
    test_career_sector.cpp
    test_career_terms.cpp
    test_career_years.cpp
    test_mech_quirks.cpp
    test_career_home.cpp
    test_career_launch.cpp
    test_career_debrief.cpp
    test_career_hub.cpp
    test_career_pages.cpp
    test_career_travel.cpp
    test_career_contracts.cpp
    test_career_hiring.cpp
    test_career_repair.cpp
    test_career_salvage.cpp
    test_career_steps.cpp
    test_battle_value.cpp
    test_battle_value_tiers.cpp
    test_canon_variants.cpp
    test_mech_feed_ready.cpp
    test_cloud_threshold_band.cpp
    test_audio_focus_mute.cpp
    test_audio_device_pick.cpp
    test_sdr_output.cpp
    test_hdr_output.cpp
    test_surface_format.cpp
    test_mech_motion_history.cpp
    test_camera_clip_history.cpp
    test_mech_flush_buckets.cpp
    test_mech_body_draw.cpp
    test_foot_effect_gate.cpp
    ../../code/battle_value.cpp
    ../../code/battle_value_tiers.cpp
    ../../code/canon_variants.cpp
    test_chassis_layout.cpp
    test_classic_grid.cpp
    ${MC2_WORKTREE_ROOT}/code/chassis_layout.cpp
    test_order_menu.cpp
    test_net_session.cpp
    test_mission_start.cpp   # the start record, the mission kind, the own-files rule, the version table
    test_mission_start_check.cpp   # the one check of the agreed lance list
    test_career_remix.cpp   # the career planner: swaps toward a target battle value, against an exhaustive oracle
    test_career_threat.cpp   # the threat level of a star system: pure rules and the data file
    test_career_zones.cpp   # career War Zones: which systems are at war, three offers per zone
    test_mission_facts.cpp   # 2036: the one reader of a mission (units, goals, groups, squads, digest)
    ${MC2_WORKTREE_ROOT}/code/mission_facts.cpp
    test_career_catalog_check.cpp   # the offline check of the career map catalogue: free, fixed, unknown units and the reachable range
    test_career_zones_game.cpp   # a War Zones company: the block, the board of its zone, the settling step
    test_career_standing.cpp   # the contract terms pay, and the standing and renown a settlement moves
    test_career_goals.cpp   # pilot goals: data file, counters, warning, the end with its choice, save rows
    test_net_nat.cpp
    ${MC2_WORKTREE_ROOT}/code/net/nat.cpp
    test_net_turn.cpp   # 1776: the relay client against a fake TURN server, and the agreed way (direct or relay)
    ${MC2_WORKTREE_ROOT}/code/net/turn_crypto.cpp
    ${MC2_WORKTREE_ROOT}/code/net/turn.cpp
    ${MC2_WORKTREE_ROOT}/code/net/relay_path.cpp
    test_match_end.cpp
    ${MC2_WORKTREE_ROOT}/code/net/session.cpp
    test_net_lockstep.cpp
    ${MC2_WORKTREE_ROOT}/code/net/lockstep.cpp
    ${MC2_WORKTREE_ROOT}/code/net/offline_peer.cpp
    ${MC2_WORKTREE_ROOT}/code/net/runtime.cpp
    test_net_lobby_client.cpp
    ${MC2_WORKTREE_ROOT}/code/net/lobby_client.cpp
    test_update_check.cpp   # 1559: version compare, release answer, checksum list, resume, refusals
    ${MC2_WORKTREE_ROOT}/code/update_check.cpp
    test_net_internet_match.cpp
    test_update_apply.cpp   # 1560: the Windows update helper's journal, refusals and a kill after every step (tools/mc2_updater/apply.h, header-only)
    ${MC2_WORKTREE_ROOT}/code/net/internet_match.cpp
    test_fog_policy.cpp
    test_water_reactive.cpp
    test_shore_surf.cpp  # compiles shaders/vulkan/include/shore_surf.slang: no envelope jumps where one wave ends and the next begins
    test_water_atoll_bake.cpp  # a map whose water lies at height 0 or below can have the atoll sea
    test_water_wave_field.cpp  # compiles shaders/vulkan/include/water_wave_tile.slang: seams, speeds and strength of the wind waves
    test_open_water.cpp  # 1091: open sea or still water, per body of every stock mission
    test_river_flow.cpp  # 1093: one flow per river, solved for the whole stream
    test_fx_native.cpp
    test_window_mode.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_render.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_format.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_catalog.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_curve.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_mesh_data.cpp
    test_component_rules.cpp
    test_unit_display.cpp
    test_support_craft.cpp
    test_jump_target.cpp
    test_cursor_selection_policy.cpp
    test_path_work.cpp
    test_contact_pick.cpp
    test_contact_transitions.cpp
    test_radar_filter.cpp
    test_iff_palette.cpp  # ACCESS-14: Default IFF palette equals the stock tactical-map colours (offline, header-only code/iff_palette.h)
    test_building_static_eligibility.cpp
    test_terrain_dirty_queue.cpp
    test_angular_cull.cpp  # exact sphere-vs-view-sides cull: 100000 random boxes, none with a corner on screen is dropped
    ${MC2_WORKTREE_ROOT}/mclib/cliff_decal_tuning.cpp  # the cliff wall's draw matrix, for test_angular_cull
    test_sim_tick_cut.cpp  # SIM-TICK-CUT: terrain tick list + occupied-cell collision walk match the legacy scans
    test_present_handoff.cpp
    test_scanned_cliff.cpp
    test_terrain_cliff_dense_mesh.cpp  # TERRAIN-CLIFF-DISPLACE S1: dense cliff mesh counts, no T-junction, D = 2 fallback (header-only)
    test_terrain_record_cache.cpp  # H8 terrain-submit-cut: record cache (static camera 0 rebuilds, one dirty = one)
    test_present_mode_select.cpp  # VSync option to present mode: On is strict FIFO
    test_present_surface_policy.cpp  # zero-extent surface skips the frame, never tears the present stack down
    test_present_wait.cpp  # PRESENT-HARDEN: pumped bounded main waits, failure seen at seal, start-spaced cap pacing
    test_crash_session_sentinel.cpp  # ALTTAB-CRASH: a session that died with no handler is recorded at the next launch
    test_loading_pump_meter.cpp
    test_hung_watch.cpp  # ALTTAB-INSTRUMENT: HUNG v1 edges, watchdog lateness, [FOCUS v1] regain meter
    test_loading_detail.cpp
    test_load_plan.cpp
    test_commander_team.cpp # COMMANDER-TEAM: commanderPartTeam fallback (first part wins, team 0, non-home team, no parts)
    test_coop_authority.cpp
    test_unit_owner.cpp # CO-OP D01: guest commander, isPlayer and mine, owner rows of the state hash
    test_play_on.cpp    # host plays on when the guest is gone: reason table, guest commander
    test_pilot_kill_result.cpp
    test_soft_splash.cpp
    test_salvo_roll.cpp
    test_weaponbolt.cpp  # 2195: bolt point fallbacks (no target, no point, mech without appearance)
    test_display_fit.cpp   # DISPLAY-FIT: resolutions the display cannot show are hidden; saved-size startup fallback
    test_vk_device_pick.cpp   # OPT-08: saved-UUID device pick precedence
    test_display_pick.cpp     # OPT-08: saved Monitor name -> display
    test_astra_options_devices.cpp  # Astra HIGH 12-19: env size keeps devices, display list, duplicate monitors, device index 0, Low restart
    test_astra_mechtype_map_data.cpp  # mech node counts/declarations, clip commit-on-success (offline)
    test_debug_layout_guards.cpp  # HIGH-1219: debug window text bounds, mod layout slot counts (offline)
    test_cursor_map.cpp    # CURSOR-SCALE-1: logical 2D space -> ImGui display mapping of the software cursor
    test_ui_scale.cpp      # UI-SCALE-1: HUD scale transform, inverse and screen-width clamp
    test_image_crop.cpp    # 1935: icon and portrait crops keep their place at every shipped picture size
    test_hud_vs_xform.cpp  # SHADERIZE-05: deferred HUD flush transform == CPU vertex passes, bitwise
    test_visual_capture_live_settle.cpp  # CAPTURE-LIVE-CLOCK: pose -> run N sim-s -> pause sequencing
    ${MC2_WORKTREE_ROOT}/3rdparty/imgui/imgui.cpp
    ${MC2_WORKTREE_ROOT}/3rdparty/imgui/imgui_draw.cpp
    ${MC2_WORKTREE_ROOT}/3rdparty/imgui/imgui_tables.cpp
    ${MC2_WORKTREE_ROOT}/3rdparty/imgui/imgui_widgets.cpp
    test_runtime_observation.cpp
    test_runtime_bridge_protocol.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/runtime_bridge_protocol.cpp
    test_building_gameplay_observation.cpp
    test_sim_math.cpp
    ${MC2_WORKTREE_ROOT}/3rdparty/detmath/openlibm.cpp
    test_mplayer_null.cpp   # MPlayer is a constant null the compiler sees; the writers of other files keep compiling
    test_main.cpp           # owns DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
    test_abl_callback_address.cpp
    test_mp_ui_guards.cpp
    test_crash_bundle.cpp
    test_mission_environment.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/visual_tuning_profile.cpp
    ${MC2_WORKTREE_ROOT}/GameAdapters/MissionEnvironmentAdapter.cpp
    mission_environment_light_stubs.cpp
    test_hashing.cpp
    test_projection.cpp     # currently scope-stopped; placeholder skipped case
    test_argb_pack.cpp
    test_mech_tangent_sign.cpp
    test_mover_los_epoch.cpp
    test_screen_pick.cpp
    test_camera_start_pick.cpp
    test_camera_elevation.cpp
    test_spawn_tree_clear.cpp
    test_tree_canopy.cpp
    test_tree_sim_bounds.cpp # tree LOS/contact radius pinned to the stock shape
    test_tree_static_cache.cpp  # per-mission tree caches are dropped when the mission shapes are freed
    test_quality_presets.cpp
    test_graphics_panel_model.cpp
    test_perf_readout.cpp
    test_graphics_panel_layout.cpp  # HUD-UI-10.2 Options GRAPHICS layout plans (MC2_OPTIONS_LAYOUT mocks)
    test_access_flash.cpp   # ACCESS-07 Reduce flashes: pure brightness helpers (code/access_flash.h)
    test_access_hud.cpp     # ACCESS-08 cursor outline, thick selection, health bar size
    test_access_audio.cpp   # ACCESS-09 mono downmix, UI sounds volume
    test_menu_focus.cpp     # ACCESS-10 keyboard menus: focus order and moves (gui/menu_focus.h)
    test_screen_reader.cpp  # ACCESS-11 screen reader prototype: label + announce queue (gui/screen_reader.h)
    test_order_feedback.cpp
    test_auto_quality.cpp
    test_campaign_menu.cpp
    test_mc2x_catalogue.cpp # MODDING-07.2: mc2x.net single-mission catalogue rows (mclib/mc2x_catalogue.h)
    test_mods_model.cpp
    test_import_model.cpp
    test_save_dir.cpp
    test_campaign_preview.cpp
    test_rendercore.cpp     # RENDERCORE-UNIT-TESTS-1: GL-free substrate invariants
    test_pose_carry.cpp     # mclib/pose_carry.h: the pose on screen carried across an animation cut
    test_frame_arena.cpp    # FRAME-ARENA-1: FrameArena typed L2 allocator invariants
    test_depth_hzb.cpp      # HZB-DEPTH-CONVENTION-TESTS-1: reverse-Z / HZB reduction contract
    test_hzb_cull_reference.cpp  # CPU reference of hzb_cull.comp.slang (RenderCore/hzb_prop_bounds.h): keep-bit cases
    test_prop_light_contract.cpp
    test_water_planar.cpp
    test_water_chunk_frustum.cpp
    test_clip_sample.cpp  # glTF clip sampling: STEP / LINEAR / CUBICSPLINE (header-only, no Assimp)
    test_torso_twist.cpp
    ${MC2_WORKTREE_ROOT}/mclib/mech_skel_import.cpp
    test_skin_rig.cpp  # PRECOOK-03 S2: MC2PSKN1 rig schema, round trip, reader validation, aiScene extractor (links Assimp unconditionally in mc2_tests)
    test_gameos_debug_keys.cpp  # INFRA-06.2 S11: RAlt debug-key cycles
    test_match_keys.cpp  # developer keys a match refuses
    test_gameos_sound_mix.cpp  # INFRA-06.2 S14: sound gain, pan and video PCM ring arithmetic
    ${MC2_WORKTREE_ROOT}/mclib/skin_rig.cpp
    test_precook_scene_contract.cpp  # PRECOOK-03 S1: production Assimp flags separate (not remove) point/line meshes
    ${MC2_WORKTREE_ROOT}/mclib/skin_rig_extract.cpp
    test_skin_rebake.cpp  # PRECOOK-03 S4b: exact scene rebake parity
    test_rig_plan.cpp  # PRECOOK-03 S3a: RigPlan tables equal production BuildPlan (synthetic aiScene)
    ${MC2_WORKTREE_ROOT}/mclib/rig_plan.cpp
    ${MC2_WORKTREE_ROOT}/mclib/rig_blob_cache.cpp
    test_height_sig.cpp  # gameplay_height.sig hash equals the Python writer's test vector (header-only)
    test_support_panel_format_cache.cpp  # PERF-03.4 support-panel cost-string cache equals per-frame formatting (header-only)
    test_terrain_visual_smooth.cpp  # load-time visual height smoothing (header-only)
    test_render_snap.cpp  # UNIT-VISUAL-SNAP-2 render-only effect-anchor and selection-box lift (header-only)
    test_shadow_bake_math.cpp  # the static shadow bake's mask layout, reach, footprint and caster-window math (header-only, no Vulkan)
    test_terrain_fine_height_bake.cpp  # terrain_tier1.frag fine-normal fetch: the baked filtered height field equals per-tap cliffVisualHeight (header-only)
    test_shadow_mover_fit.cpp
    test_mover_shadow_select.cpp  # SHADERIZE-06 s1: static sphere cache select equals the per-prop select (header-only)
    test_static_caster_set.cpp
    test_light_rebake_epoch.cpp  # deferred static-light rebake bookkeeping (header-only)
    ../../GameOS/gameos/static_caster_set.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/diagnostic_trace.cpp
    test_gate.cpp           # GATE-REGISTRY-G1A: truthiness matrix, slot cache, [CONFIG v1] dump
    test_tactical_overview.cpp   # TACTICAL-OVERVIEW-1: blend-state pure logic
    test_xform_convention.cpp    # XFORM-CONVENTION-HARNESS-1: clip-space convention lock
    test_zoom_light_step.cpp     # the sun colour of the lighting record is the state's bytes, not the per-object world-light row
    test_lighting_state.cpp      # dynamic ToD T1: LightingState producer (no curve = today's bytes), curve, legacy daylight maths
    test_environment_gpu.cpp     # U1: the environment block SH basis (Y-up data, MC2 up -> zenith) and the one producer
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/mission_environment_gpu.cpp
    test_mech_up_axis.cpp        # mech-up-axis: which component of the mech/prop world normal is up
    test_static_prop_origin.cpp  # prop instance origin layout: translation at [3][7][11]
    test_texture_probe_memo.cpp  # HITCH-ATTRIB-2: destroy-time probe memo primed at load
    test_prop_record_cache.cpp  # prop scene generations and per-frame-slot cache keys
    test_prop_list_route.cpp  # colour-prop draw-list routing per packet, tier fringe skip
    test_tree_smalltri_table.cpp  # PERF-TREES S5 small-triangle table: bound sort, kept prefix, header
    test_prop_cull_plan.cpp  # colour-prop compaction skip: dispatch / re-upload / direct per parity slot
    test_prop_lod_state.cpp  # flat per-instance LOD hysteresis table equals the unordered_map it replaced
    test_prop_tier_slots.cpp  # persistent-tier slots equal the per-feed unordered_map: flattened bytes, runs, generation, lifecycle
    test_prop_lod_retype.cpp  # far/shadow retype and lod_skips_late: single find() equals contains()+at()
    test_prop_lod_evaluation.cpp
    test_tree_far_level.cpp  # a remastered tree never draws the bare two-card X
    test_searchlight_aim.cpp
    test_cone_beam_links.cpp
    test_beam_lights.cpp
    test_beam_clip.cpp
    test_deferred_submit_batch.cpp  # submit-order-guard: reserved recordings vs prefix flush vs the present worker (offline)
    test_capability.cpp     # UNIT-PROFILE-SEAM-1
    test_unit_actions.cpp   # UNITPROFILE-OFFLINE-HARNESS-1: resolveAction + executor registry (offline)
    test_unit_profile_validator.cpp  # UNITPROFILE-VALIDATOR-1: load-time construction-rules validator (offline)
    test_view_currency.cpp  # VIEW-EPOCH-DEDUPE-1: object MVP currency kernel (offline)
    test_temporal_inputs.cpp  # temporal track slice B: jitter sequence, neutral path, MV algebra (offline)
    test_upscaler_provider.cpp  # upscaler provider registry, fallback order, quality-mode math (offline)
    test_frame_graph.cpp    # FRAME-GRAPH-SKELETON-1: resource-DAG validation (offline)
    test_vk_resource_graph.cpp
    test_vk_barrier_batch.cpp  # sync2 barrier batch + per-image tracker: previous use is the source (offline, no Vulkan)
    test_completion_tracker.cpp  # the Vulkan completion tracker: ticket math and frame sealing (offline)
    test_deferred_destroy.cpp  # the Vulkan deferred-destroy queue: not before the ticket, after it, negative control (offline)
    test_frame_ring.cpp  # the Vulkan frame ring offset arithmetic: slots, alignment, growth sizing (offline)
    test_record_pools.cpp  # parallel command recording lanes: per-thread pools, canonical merge order, slot restart (offline)
    test_mission_warmup.cpp  # mission-start warm-up state machine: load frame skipped, floor and caps, hidden window not counted, reset per mission (offline)
    test_vfx_draw_plan.cpp  # VFX island draw packing: equal-state merge, additive runs sorted, alpha order kept
    test_fx_packet_parity.cpp  # MECHS-FX-04.1: toy and game build the FxPacket from code/fx_packet_derive.h; pinned to the game's pre-share inline math
    test_beam_vfx.cpp  # procedural laser beam: sprite-name profile ids, flag packing, soft-cap geometry, thin-ribbon widening
    test_readback.cpp  # the Vulkan readback ring: ticket, tag and generation checks, wrong-tag negative control (offline)
    test_light_pool_culling.cpp
    test_cpu_run_cache.cpp
    test_explosion_light.cpp
    test_terrain_vertex_dirty.cpp
    test_light_feed_sync.cpp  # LIGHTING-CPU-CUT: light-feed slot sync (revision fast exit + journal) equals the source rows
    test_local_lights.cpp   # LOCAL-LIGHTS: pool packing vs shader decode, shadow-tile selection, mission light profile (offline)
    test_shadow_bake_stage.cpp   # PERF-03.4: retained shadow-bake staging equals the per-call-local algorithm (offline)
    test_shadow_object_mesh.cpp   # PERF-03.3 S5: patched object-map terrain mesh equals a full rebuild (offline)
    test_texture_service.cpp  # P4a texture/material identity: key dedupe, mod precedence, paint variants, stale handles, material sets (offline)
    test_visibility_history.cpp # native actor visibility: paired IDs, lagged tiers, OR, stale fail-open
    test_texture_sources.cpp    # session source admission, strong refs, mission scopes, no renderer
    test_tick_commit.cpp
    test_touch_damage.cpp
    test_sim_overlap_fence.cpp  # Astra HIGH #26: audit fence armed for a job finished before beginFrameDraw
    test_astra_high_1219.cpp  # Astra HIGH 12-19 #51 #57 #73: mech caster descriptors, pool retire, tree RT recipe off the worker
    test_draw_record_threads.cpp  # census counters: 2 writers + flusher (TSan)
    test_actor_pool.cpp  # session-owned typed actor pool: spawn/retire/reuse, stale IDs, render-packet deferred destruction (offline)
    ${MC2_WORKTREE_ROOT}/code/tick_commit.cpp
    test_playmovie_deferral.cpp  # VIDEO-DECODE-OFFLINE-1: real ControlGui::playMovie + MC2Movie::init on the real overlap worker, decoder seam only
    ${MC2_WORKTREE_ROOT}/code/controlgui_chat.cpp
    ${MC2_WORKTREE_ROOT}/code/mc2movie.cpp
    ${MC2_WORKTREE_ROOT}/code/render_view_store.cpp
    ${MC2_WORKTREE_ROOT}/mclib/texture_sources.cpp
    test_handle_slots.cpp  # P3 handle slots: ticket-gated reuse, stale handles refused, generation wrap, range exhaustion (offline)
    test_world_registry_grid.cpp
    test_frame_packets.cpp  # P1 frame packets: publish freezes a frame's views and lighting, per-slot arenas, republish and recycle (offline)
    test_det_rng.cpp        # DETERMINISTIC-RNG-1: LCG kernel determinism (offline)
    test_clock_text.cpp     # the date and time text gos_GetFormattedDate/Time return for explicit arguments (offline)
    test_astra_high_beacon_shadow_cache.cpp # 1048: beacon row membership from mission fixtures, independent of view
    test_arm_node_remap.cpp # arm-off weapon-node remap: valid node on the remaining body (named sim change)
    test_appearance_rng.cpp # the appearance-side random stream: replayable, in range, apart from the simulation's
    test_script_music.cpp   # the music state an ABL script sees: its own request on the scenario clock, never the device
    alloc_probe.cpp         # the allocation probe + ScopedLeakCheck, allocation accounting and standard-owner coverage
    alloc_probe_new.cpp     # this binary's global operator new/delete, routed through the probe
    test_saved_objects_check.cpp  # SAVE-REJECT-1: object-packet run check of an in-mission save (offline)
    test_save_struct_zero.cpp  # SAVE-ZERO-1: MC2_SAVE_STRUCT zeroes struct padding on a dirty stack (offline)
    test_fit_number.cpp     # FIT-NUMBER-1: the FIT number readers shared with the editor keep the game's quirks
    test_text_parser_ub.cpp # 775: FIT/CSV/component-row parsers: shift past type width, signed index, null array, unsigned decimal, truncated row
    test_save_pointer_pins.cpp  # SAVE-PTR-PIN-1: Gate closestObject and QueuedTacOrder marker are written as null (source pins)
    test_sim_identity.cpp   # SIM-IDENTITY-HASH-1: world-hash order/quantum kernel
    ${MC2_WORKTREE_ROOT}/code/sim_identity_detail.cpp
    test_anim_binding_cache.cpp
    test_msl_node_walk.cpp  # MSL-NODE-WALK-1: keyed node rebuild equals a full rebuild bit for bit (header-only, mclib/msl_node_walk.h)
    test_vulkan_contract.cpp  # VULKAN-CONTRACT-COVERAGE-1: descriptor-class coverage/consistency (offline)
    test_veg_hardsurface.cpp  # VEG-CEMENT-1: cement coverage -> vegetation falloff curve, crack weeds, class-3 union (offline)
    test_move_grid.cpp  # editor MOVE pitch and footprint helpers (offline)
    test_veg_preset.cpp  # ground-cover presets: parse bounds, neutral look bytes, rock frame marker (offline)
    test_plant_override.cpp  # painted plant amounts (<stem>.plants): format, limits, lookup (offline, header-only)
    test_system_check.cpp  # the ten system-check rows and their sentences (offline, header-only)
    test_veg_groundscatter.cpp  # VEGETATION-06.2: GroundScatter reconfigure + deriveActive tables (offline)
    ${MC2_WORKTREE_ROOT}/GameAdapters/GroundScatterConfig.cpp
    test_prop_array_buckets.cpp  # PROP-ARRAY-BUCKETS: alpha-ON prop albedo size buckets + (bucket, layer) encoding (offline)
    test_startup_work.cpp  # PC night startup: bounded dedup, appearance noise, TGA scratch reuse
    test_hardpoint.cpp        # HARDPOINT-ID-SCHEMA-1: HardpointId join key + weapon-tag/damage-location link (offline)
    test_armor_alloc.cpp
    test_target_move_row.cpp
    test_mechlab_loc_layout.cpp  # MECHLAB-LOC-1: location-view rect table (draw == hit at 800x600/1080p/4K) + refusal reasons (offline)
    test_logistics_save_version.cpp  # MECHLAB-LOC-1: save version 10005 + variant chassis key boundary for revised layouts (offline)
    test_special_area_packets.cpp  # SAVE-SPECIAL-AREA-PACKETS-1216: special-area count/footprint packet validation (offline, header-only mclib/special_area_packets.h)
    test_logistics_var_codec.cpp  # SAVE-VARIANT-LENGTH-BOUNDS: .var decoder length validation + VariantCount cap (offline)
    test_logistics_var_encode.cpp  # SAVE-VAR-STAGED-ENCODE-1216: checked .var encode + staged replace keeps the old file on failure (offline)
    test_logistics_component_cap.cpp  # HUNT-027 01: vehicle FIT loader component cap 54 (offline)
    test_loadout_list.cpp  # 1090: sensor / ECM named once in the loadout list (offline, header-only code/loadout_list_lines.h)
    test_replaceable_file.cpp  # WriteStagedFile replaces whole, follows links, refuses read-only destinations
    test_logistics_ui_ub_guards.cpp  # HIGH-1219: logistics UI UB guards (fixed arrays vs counts, uninitialised buffers, signed sentinel) (offline)
    test_mech_body_table.cpp  # which body dresses which mech: table rules, choice, type limit (offline, header-only code/mech_body_table.h)
    test_package_chassis.cpp  # BT2018-FIRST-CLASS P3/P7: package chassis regions/mounts/payload + type-number allocation (offline)
    test_astra_purchase_pilot_flows.cpp  # Astra HIGH 12-19: purchase cancel colors/balance, rules-switch scratch save, vehicle pilot removal, pilot review skip/promotion, career cache (source-slice pins)
    test_purchase_catalog.cpp
    test_inventory_restore.cpp  # GULAG-SAVE-1: saved inventory mechs restore by chassis stem, fall back to stock loadout, never vanish silently
    test_dropweight_rules.cpp
    test_mod_clip_fields.cpp  # MODDING-12.1: WalkClip/IdleClip gesture binding + name rules (offline)
    test_mech_clip_state.cpp  # BT2018-FIRST-CLASS P9: imported-mech clip state machine + stride matching (offline)
    test_mech_wreck.cpp
    test_getweaponnode_adapter.cpp  # GETWEAPONNODE-HARDPOINT-ADAPTER-1: chooseWeaponNode() authoritative-with-fallback (offline)
    test_weapon_definition.cpp  # WEAPONDEF-SCHEMA-1: WeaponFacet (was WeaponDefinition) facets + WeaponId string-id identity + weaponFitsHardpoint join (offline)
    test_equipment_definition.cpp  # EQUIPMENT-DEFINITION-SCHEMA-1: EquipmentDefinition top type (kind/tags/legacyMasterId-alias/facet slots) + WeaponFacet fold-in + equipmentFitsHardpoint (offline)
    test_nonmech_data_unit_proof.cpp  # NON-MECH-DATA-UNIT-PROOF-1: data-driven mount route + UI override + validateUnitDefinition coherence (offline)
    test_action_anim_tag.cpp  # ACTION-ANIMATION-BINDINGS-1: ActionAnimTag -> gesture-id resolver + fallback chains (offline)
    test_ui_profile.cpp       # UI-PROFILE-1: UIProfile facet + accessor-override helpers + UPV_UI_ASSET_MISSING (offline)
    test_unit_definition.cpp  # SINGLE-SOURCE-UNIT-DEFINITION-1: UnitDefinition facade + mergeUIProfile single UI resolution (offline)
    test_facet_names.cpp      # UNIT-DEFINITION-SHADOW-COMPARE-1: locomotion/damage token-name emitters + parse round-trip (offline)
    test_modlint.cpp          # UNIT-MODLINT-CLI-1: reason-code->message table + facts-JSON parse + formatter (offline)
    test_modlint_manifest.cpp # MOD-PACKAGE-MANIFEST-1: mod.json manifest MODMAN_* rules + formatter (offline)
    test_mod_conflict.cpp     # MOD-LOAD-ORDER-CONFLICT-REPORT-1: pure conflict classifier + formatter (offline)
    test_variant_csv_modlint.cpp # UNIT-VARIANT-ADD-1 (S4): legacy chassis-CSV variant-block validator (VARC_ rules: stride/unreachable/dup-name/loadout-refs/truncation) (offline)
    test_modder_finding.cpp   # MODDER-FIRST-ERROR-SURFACE-1: shared finding struct + one-line context format + silent-fallback token probes (offline)
    test_command_verbs.cpp    # INFRA-29: scenario-verb argument parsing (offline)
    test_qualified_id.cpp     # UNIT-ID-NAMESPACE-1: namespace:name convention + charset + deterministic override precedence (offline)
    test_weapon_events.cpp    # WEAPON-FACET-PRESENTATION-SCHEMA: WeaponFacet.fireExecutor binding + WeaponEvent->asset presentation grid + flat back-compat (offline)
    test_equipment_validator.cpp  # WEAPON-VALIDATOR-1: pure construction-rules validator for EquipmentDefinition/WeaponFacet (EQV_* findings) (offline)
    test_equipment_modlint.cpp    # WEAPON-MODLINT-1: EQV_ reason-code->message table + equipment facts-JSON parse + converter-roster parse + formatter (offline)
    test_equipment_registry.cpp   # EQUIPMENT-REGISTRY-FACADE-1: pure slug (mirrors converter _slug) + form->kind + registry query API (offline)
    test_equipment_id_alias.cpp   # LOADOUT-EQUIPMENT-ID-ALIAS-1 (E5): resolveLoadoutEquipmentRef qualified/numeric/not-found/needs-widen (offline)
    test_fire_executor_registry.cpp  # FIRE-EXECUTOR-REGISTRY-1 (E7): bind/isBound/entryFor/resolve + stock executor set + classify unset/unbound (offline)
    test_missile_model_core.cpp  # missile salvo render-only presentation core (launcher map, ASE cut, poses)
    test_missile_salvo_gpu.cpp  # SHADERIZE-00: GPU salvo records + per-thread decomposition bit-exact vs the core (header-only)
    test_impact_decals.cpp  # weapon impact decals: event->recipe mapping, count budget, merge/fade/heat, anchors, GPU box, atlas
    test_cockpit_glb.cpp  # ENGINE-ARCH-02.4 cockpit interior reader: draw order (glass last), baked transforms, attach bone, refusals, tonnage->kit
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/cockpit_glb.cpp
    test_weapon_presentation_resolve.cpp  # ONE-WEAPON-PRESENTATION-PROOF-1 (E8): pure OnFire/OnMuzzleFlash data-vs-legacy effect-id resolution + asset->id parse (offline)
    test_unit_source_flip.cpp  # UNIT-SOURCE-FLIP-SWITCH-1: MC2_UNIT_DEFINITION_SOURCE gate parse + variant-slug + generated-token facet apply (offline)
    test_equipment_source_flip.cpp  # EQUIPMENT-SOURCE-FLIP-SWITCH-1: MC2_EQUIPMENT_DEFINITION_SOURCE gate parse + range-bucket->ordinal + per-field overlay fallback (offline)
    test_equipment_add_fill.cpp  # EQUIP-ADD-FILL-1 (S2): gate parse + ns-aware def path + fill decision matrix + kind->form + AllowedLocations->crit + dual-consumer CSV line lock + EQV_ADD_* validator mirrors (offline)
    test_mod_cache_sig.cpp       # MOD-INDEX-CACHE-MTIME-1: mod-index cache validity-signature kernel (sig-line parse/format + match rule, offline)
    test_vulkan_layout_chain.cpp  # VULKAN-LAYOUT-CHAIN-VALIDATOR-2: sampled-image layout-chain coverage/producer (offline)
    test_subgraph_contiguity.cpp  # SUBGRAPH-CONTIGUITY-GUARD-1: postprocess sub-pass contiguity rule (offline)
    test_file_inifile.cpp   # MINIMAL-VIABLE-HARNESS-1: real file/inifile/packet stack, game-free
    test_save_result.cpp    # save result: one sentence per failure, none for a success (offline)
    test_save_staged.cpp    # staged save: failed create/write/close/replace keeps the previous file; File write latch (offline)
    test_autosave_slots.cpp  # OPT-10: rotating autosave slots, staged-write failure keeps older slots, trigger decisions (offline)
    ${MC2_WORKTREE_ROOT}/code/autosave.cpp
    test_write_fault.cpp  # write-fault seam: latch trips at 0 bytes / mid packet / seek table; staged saves keep the old file (offline)
    test_durable_replace.cpp  # save replace: flush scratch before the move, bounded retry on sharing violation (offline)
    test_menu_save_staged.cpp  # campaign menu save seam: a close-time failure must not replace the previous save (offline)
    ${MC2_WORKTREE_ROOT}/mclib/ablfile.cpp
    test_file_family_contract.cpp   # step 4 B3.0: the File family's name/child/buffer contract before B3.1
    test_file_io_bounds.cpp     # Astra HIGH 1219: positioned write seek/bounds/cursor, borrowed-image close, FST truncated count + readFast capacity
    test_pak_read_exact.cpp     # step 4 B4.1: mc2::pak::readExact, the size-checked packet read of the move maps (malformed pak rejected with one log line)
    test_replace_file.cpp       # 1104 r2: mc2::cache::replace, a linked name keeps its bytes, a failed rename leaves no .tmp
    test_tga_scratch.cpp        # step 4 B4.2a: the whole-file read and the TGA body-size check of the terrain texture loaders
    test_terrain_overlay_tiles.cpp  # overlay-load-used-tiles-1: used-tile derivation of the overlay loader
    test_globalmap_limits.cpp   # step 4 B4.1c: the range checks of every count a global move map reads from a pak, plus the zeroed owner helper
    test_terrain_part_chunk.cpp
    test_texture_ref.cpp        # step 4 B5.1: mc2::BasicTextureRef, one release per adopted texture node reference
    test_prefs_init.cpp         # deterministic preference init: options.cfg x orgprefs.cfg presence matrix and resulting bytes
    test_path_permutations.cpp  # META-FIX design E: canonical-key permutation matrix (issue #8 family)
    test_csvfile.cpp        # MINIMAL-VIABLE-HARNESS-2: real csvfile.cpp (Buildings.csv-shaped)
    test_prewarm.cpp
    test_deferred_steps.cpp # startup: deferred logistics-screen build (sliced behind the movie, finished at every entry point)
    test_memorystream.cpp   # Stuff::MemoryStream::ReadBytes bounds check (truncated mod .fx)
    test_stuff_bounds.cpp   # mclib stuff/msl bounds batch: MString read, MemoryStream write/rewind/SetPointer, ASE line scan, frame clamp
    test_objective_text.cpp # objective text reader/writer + boolean flag table (step 4 B1.1)
    test_objective_script_bridge.cpp # script-held objective flag id, ABL status map, allHeld rule (MC1 port)
    test_score_sort_ties.cpp    # step 4 B2.4: the CRT qsort tie table recorded from the old SortList (golden/sortlist_ties.h) against the new rule
    test_score_sort.cpp         # step 4 B2.4: mc2::sort_scored, the ordering rule that replaces SortList (SS1-SS7)
    test_pqueue_contract.cpp    # step 4 B2.0/B2.5: the open list (mc2::OpenHeap) against the 2000 golden scripts of the removed PriorityQueue (golden/pqueue_golden.h)
    test_dropdown_rect_count.cpp # drop list / combo box Rectcount clamp (gui/rect_count_clamp.h)
    test_gui_bridge.cpp     # widget text bridge: setText / setEntry overload resolution (compile-time, step 4 B1)
    test_ui_script.cpp
    test_campaign_extra.cpp     # damage, wounds and stock of a linear campaign: the save block's text
    test_campaign_shell.cpp     # a campaign mod's own between-mission screens: file format, page fit, text keys
    test_game_editor_input.cpp  # in-exe editor viewport wheel guard + exit-confirm rule
    test_mc2str.cpp         # mc2::str helpers (from_c, ASCII-fold equality/order, ascii_lower/upper) + the stock-identifier corpus against the old compare
    test_resource_strings.cpp
    test_resource_messages.cpp  # typed resource messages over the real catalog (MC2Strings.cpp linked)
    test_text_fit.cpp       # drawText bounded-region fit math (header-only)
    test_abl_include_path.cpp  # ABL #include_ next to the including script: mixed separators, OConst.abi (Windows regression)
    test_abl_concat.cpp     # ABL concat(): the append never writes past the script variable's declared size
    test_abl_position.cpp   # ABL getRelativePositionToObject: the REAL binding against a scripted argument queue (abl_exec_shim.cpp)
    test_cast_census.cpp    # cast census: MString hash (bounded copies, five-bit shift) and ABL double2long keep their results
    test_abl_stack_limit.cpp  # ABL resetStack: the root stack limit is the storage end (abl_exec_shim.cpp)
    abl_exec_shim.cpp       # the interpreter stack / object table the position bindings read, answered from the scripted queue
    ${MC2_WORKTREE_ROOT}/mclib/abl_script_events.cpp  # the ABL reject/clamp log lines (leaf: reads CurModule / execLineNumber, answered by abl_exec_shim.cpp)
    ${MC2_WORKTREE_ROOT}/code/ablmc2_position.cpp  # the ABL position builtins under test (a TU of their own so they link without ablmc2_misc.cpp)
    test_fst_roundtrip.cpp  # MINIMAL-VIABLE-HARNESS-2: FST create/writeFast -> loose-vs-FST ladder
    test_pak_provider.cpp
    test_zlib_compat.cpp
    ${MC2_WORKTREE_ROOT}/mclib/pak_zip.cpp
    ${MC2_WORKTREE_ROOT}/mclib/pak_zip_writer.cpp  # pak writer under test; compressor = mc2_zstd_compress (renamed 1.5.7 symbols)
    ${MC2_WORKTREE_ROOT}/tools/asset_viewer/ArchiveIo.cpp  # the viewer's extract/zip-slip logic
    test_fst_backslash.cpp  # retail backslash/mixed-case FST members canonicalized in memory at open; stock parity
    test_paths_mod.cpp      # MINIMAL-VIABLE-HARNESS-2: paths.cpp globals + mod-index (mc2::vfs::openRead) resolution
    test_mod_regressions.cpp # quick synthetic regressions; no installed mods or game required
    ${MC2_WORKTREE_ROOT}/mclib/model_override_registry.cpp
    test_vfs_content_digest.cpp  # container plan M1: SourceRecord authority rank + content digest (same-size edit, mod order, FST registration order)
    test_vfs_shared_pack.cpp  # deploy content sharing: .release-shared units mount per mod beside mod.mc2pak
    test_pak_default.cpp    # pak-default carry: digest memo, missing FST absent, LookupArchivePath/ReadArchiveBytes pak probes
    test_pilot_profile_preserve.cpp  # PILOT-PROFILE-PRESERVE-1: editor Profile save decision kernel (offline)
    test_pilot_pick.cpp  # getBestPilot out-of-pool kernel (offline)
    test_results_ui_canvas.cpp  # results screens draw on the 16:9 UI canvas (source-level guard)
    test_ui_defs_lockstep.cpp  # UI-DEFS-LOCKSTEP-HARDEN-1: defs/ui package version + zero-element/zero-draw fail-soft (offline)
    test_hud_tab_registry.cpp  # HUD-IMGUI slice C: tab registry order/cycle invariants (offline)
    test_objectives_panel.cpp
    test_gos_debug_keys.cpp  # gameos_graphics_debug.cpp draw-call stepping keys (clean-room pins)
    test_input_capture_policy.cpp  # I3: pure input capture/focus/modal policy + press/release edge kernel (offline)
    test_input_layers.cpp  # Gates/input_layers.h: one owner of pointer and keys, held-press owner (offline)
    test_input_actions.cpp  # Gates/input_actions.h: key presses as named actions, one owner takes once (offline)
    test_gamepad_map.cpp  # OPT-14: pad response curve, default bindings, virtual-pad hotplug/poll (offline)
    test_joystick_input.cpp  # joystick / HOTAS: dead zone, lever -> throttle, binding text (pure part, offline)
    test_key_block.cpp  # old options.cfg [Keyboard] block: load and save unchanged (pure text part, offline)
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/gos_gamepad.cpp
    test_infowindow_model.cpp  # HUD-IMGUI slice D: info-window component aggregation kernel (offline)
    test_terrain_material.cpp  # TERRAIN-MATERIAL-SINGLE-SOURCE: terrain type -> material table (type 20 = Concrete)
    test_terrain_normal_load.cpp
    test_sim_tick_clock.cpp  # R1: the fixed 30 Hz sim tick accumulator (frame-rate independence, game-speed scaling)
    test_waypoint_latch.cpp  # ACCESS-04: waypoint key tap-latch (WaypointToggle), stock behaviour when off (header-only code/waypoint_latch.h)
    test_missiongui_input_fixes.cpp  # Astra HIGH 12-19 #104-#111 mission GUI input helpers
    test_mc2log.cpp         # LOGGING-FACADE-P0: mc2::log facade (level gate, vformat fail-soft, MC2_EVENT bytes, MC2_LOG spec)
    test_player_log.cpp
    test_mc2fmt.cpp         # STEP3-LOGGING-B0: mc2fmt.h to_buf/to_buf_n/safe/as_* vs snprintf (offline)
    test_printf_corpus.cpp  # STEP3-LOGGING-B0: generated format corpus, printf vs mc2::fmt::to_buf byte equality
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/utils/mc2log.cpp  # LOGGING-FACADE-P0: leaf TU (no engine deps)
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/render_backend_select.cpp  # the MC2_RENDER_BACKEND reporter (backendRequestFromText)
    test_texture_decode.cpp  # backend-neutral texture decode + upload policy (no GL)
    ${MC2_WORKTREE_ROOT}/mclib/burnin_jpeg_decode.cpp
    test_ui_chrome_sheets.cpp  # UI-CHROME-SPLIT-1: manifest, sheet re-pack, stored PNG, nine-slice geometry, checked-in manifest
    ${MC2_WORKTREE_ROOT}/mclib/ui_chrome_sheets.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/texture_decode.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/utils/Image.cpp     # the TGA / PNG decoders texture_decode wraps (WIC for PNG)
    "${MC2_WORKTREE_ROOT}/Platform/$<IF:$<PLATFORM_ID:Windows>,win32,posix>/ImageDecode.cpp"
    test_terrain_packet_side.cpp  # Terrain::init exact-square packet check
    test_terrain_field_store.cpp  # the CPU terrain fields both backends draw from (no GL)
    test_hard_sources.cpp  # hard-ground decoder: cooked corners, 16 contour, planes (header-only)
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/terrain_field_store.cpp
    test_terrain_surface_asset.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/terrain_surface_asset.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/cook_cache.cpp
    test_precook_pack.cpp  # pre-cooked content packs: hit, stale source, foreign cooker version, damaged blob, emit mode
    test_content_ir_decode.cpp  # cooked node blocks decode byte for byte; a truncated block is refused
    ${MC2_WORKTREE_ROOT}/mclib/content_ir.cpp
    test_prop_mesh_cache.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/prop_mesh_cache.cpp
    test_shadow_mask_asset.cpp  # the shadow mask cook: header/payload validation, BC4 block packing, cold/warm/changed/healed cache
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/shadow_mask_asset.cpp
    test_terrain_surface_cook.cpp
    test_terrain_gi.cpp
    ${MC2_WORKTREE_ROOT}/tools/terrain_cook/terrain_gi.cpp
    test_terrain_forest_mask.cpp  # tree-canopy density splat for the forest-floor layer; header-only (terrain_forest_mask.h)
    test_terrain_lod_rules.cpp  # stitch stride pairs crack-free, cull z range; header-only (mclib/terrain_lod_rules.h)
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/terrain_surface_cook.cpp
    test_pt_sampling.cpp  # path-tracer reference: hash, cosine and sun-disc draws (RenderCore/pt_sampling.h); header-only
    test_vk_render_pass_timer.cpp  # VK pass timer tick math (counter wrap, valid bits); header-only, no Vulkan
    test_terrain_skirt_edges.cpp  # skirt N/S/W/E strips lie on their own patch border; slices vulkan_terrain_island_island.cpp
    test_vk_island_fail_policy.cpp  # VK island init failure -> wait/retry/degrade/fatal; header-only, no Vulkan
    test_vk_desc_write_cache.cpp  # descriptor-write cache key (skip, key change, epoch bump, invalidate); header-only, no Vulkan
    test_vk_pipeline_warm_checks.cpp  # pipeline warm-up manifest checks: SPIR-V header scan bounds, compute stage shape; header-only, no Vulkan
    test_shadow_draw_plan.cpp  # shadow draw ring chunk growth and indirect count split; header-only, no Vulkan
    test_terrain_overlay_ring.cpp  # overlay ring-growth skip predicate; header-only, no Vulkan
    test_shadow_instance_box.cpp  # shadow bake instance bounds; header-only
    test_vk_mech_skin_chunks.cpp  # mech skin job chunking covers every vertex once, unchunked fallback; header-only, no Vulkan
    test_vk_desc_pool_chain.cpp  # chained descriptor pools past the 192/480/64 caps, injected pool errors, stable chain on reset; header-only, no Vulkan
    test_vk_rt_caps.cpp  # RT tier selection + [VK_RT v1] line from faked caps; header-only, no Vulkan
    test_vk_ext_tier.cpp  # optional extension tier selection + [VK_EXT v1] line from faked caps; header-only, no Vulkan
    test_vk_rt_layout.cpp  # RT AS storage/scratch math, build barrier chain, SBT layout; header-only, no Vulkan
    test_rt_ray_census.cpp  # PERF-52 ray census: counter layout + window log line (rt_ray_census.h); header-only, no Vulkan
    test_vk_rt_scene.cpp  # RT scene records/keys, prop transform, terrain surface chunks, packet rebase; no Vulkan
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/vk_rt_scene_math.cpp
    test_debug_line_project.cpp  # debug overlay segment projection; header-only
    test_scene_debug_view.cpp  # shared scene debug view: mode/category table, wireframe option, dev settings file; header-only
    test_camera_pick_hash.cpp  # pick revision hash: altitude / shift each move it; header-only
    test_hitch_fence.cpp # hitch trace Vulkan fence-wait record; header-only, no Vulkan
    test_hitch_stats.cpp # hitch_stats.h direct fence-wait and staged-byte counters
    test_screenshot_slot.cpp  # screenshot request slot and its expiry; header-only
    test_player_screenshot.cpp  # F12 picture file name and the waiting room's connection words; header-only
    test_screen_settle_capture.cpp  # MC2_SHOT_SCREEN settle trigger state machine; header-only
    test_tgl_force_z.cpp  # forceZ reverse-Z mirror, both render paths
    test_static_prop_selflit.cpp  # self-lit two-sided card predicate (stock coil yes, imported override no)
    test_static_prop_depth_layers.cpp  # prop depth layers: duplicate drop, stacked-layer lift
    test_ktx_parse.cpp  # the KTX2 container parser every sidecar texture goes through (bounds on hostile files)
    ${MC2_WORKTREE_ROOT}/RenderCore/KtxLoader.cpp
    ${MC2_WORKTREE_ROOT}/RenderCore/KtxBasis.cpp
    ${MC2_WORKTREE_ROOT}/mclib/ktx2_legacy.cpp  # legacy TGA/PNG rebuild from packed (lossless or BC) KTX2

    # MINIMAL-VIABLE-HARNESS-1: malloc-backed heap + GameOS-global shim.
    # Replaces heap.cpp (won't compile standalone -- see
    # docs/testing/fitini-inmem-harness-bootstrap-recon-1.md) and
    # gameos.cpp/gameos_debugging.cpp (Environment / InternalFunctionStop).
    # heap.cpp MUST NOT be added below while this shim is linked (ODR).
    heap_shim.cpp

    # Leaf-TU engine sources (no transitive engine include drag).
    ${MC2_WORKTREE_ROOT}/mclib/fst_hash.cpp
    ${MC2_WORKTREE_ROOT}/mclib/appearance_rng.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/sim_overlap.cpp
    ${MC2_WORKTREE_ROOT}/mclib/unit_animation_tick.cpp
    ${MC2_WORKTREE_ROOT}/mclib/resource_strings.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/MC2Strings.cpp
    ${MC2_WORKTREE_ROOT}/mclib/alloc_probe.cpp       # allocation accounting seam (portable, proof builds + this tier)
    ${MC2_WORKTREE_ROOT}/mclib/xform_conventions.cpp  # XFORM-CONVENTION-HARNESS-1: GL-free leaf TU
    ${MC2_WORKTREE_ROOT}/RenderCore/RenderResourceRegistry.cpp
    ${MC2_WORKTREE_ROOT}/RenderCore/RenderDebugView.cpp
    ${MC2_WORKTREE_ROOT}/code/tacticaloverview_state.cpp  # TACTICAL-OVERVIEW-1
    ${MC2_WORKTREE_ROOT}/code/unitprofile.cpp   # UNIT-PROFILE-SEAM-1
    ${MC2_WORKTREE_ROOT}/code/hudtabregistry.cpp  # HUD-IMGUI slice C (pure leaf TU)

    # MINIMAL-VIABLE-HARNESS-1: the real file/ini/packet stack. This is the
    # measured dependency frontier for file.cpp + inifile.cpp (every TU below
    # is required at link time; nothing else from mclib/GameOS is):
    ${MC2_WORKTREE_ROOT}/mclib/file.cpp       # File base: disk/FST/in-RAM backends
    ${MC2_WORKTREE_ROOT}/mclib/vfs.cpp        # mod/loose/FST VFS module (was file_mod.inc)
    ${MC2_WORKTREE_ROOT}/mclib/vfs_index.cpp  # mc2::vfs mount table + merged index (split from vfs.cpp)
    ${MC2_WORKTREE_ROOT}/mclib/inifile.cpp    # FitIniFile block/var parser
    ${MC2_WORKTREE_ROOT}/mclib/inifile_read.cpp
    ${MC2_WORKTREE_ROOT}/mclib/inifile_arrays.cpp
    ${MC2_WORKTREE_ROOT}/mclib/packet.cpp     # PacketFile (.pak container)
    ${MC2_WORKTREE_ROOT}/mclib/ffile.cpp      # FastFile (FST archive) -- File::open FST branch
    ${MC2_WORKTREE_ROOT}/mclib/fastfile.cpp   # FastFileFind + fastFiles registry
    ${MC2_WORKTREE_ROOT}/mclib/lzdecomp.cpp   # LZDecomp (ffile+packet read path)
    ${MC2_WORKTREE_ROOT}/mclib/lzcomp.cpp     # LZCompress (ffile writeFast path)
    ${MC2_WORKTREE_ROOT}/mclib/err.cpp        # Fatal/Assert -> STOP (inifile error paths)
    ${MC2_WORKTREE_ROOT}/GameOS/src/platform_str.cpp  # S_strlwr/S_stricmp/S_strnicmp

    # MINIMAL-VIABLE-HARNESS-2: csvfile.cpp is a File subclass -> zero new link
    # frontier (same shim, same base class). Completes the data-ingest spine.
    ${MC2_WORKTREE_ROOT}/mclib/csvfile.cpp    # CSVFile (Excel-CSV reader, Buildings.csv)
    ${MC2_WORKTREE_ROOT}/mclib/stuff/memorystream.cpp      # Stuff::MemoryStream (gosFX .fx reader)
    ${MC2_WORKTREE_ROOT}/mclib/stuff/registeredclass.cpp   # its RegisteredClass base
    ${MC2_WORKTREE_ROOT}/mclib/stuff/scalar.cpp            # Scaled_*_Bits used by its bit I/O
    ${MC2_WORKTREE_ROOT}/mclib/stuff/mstring.cpp           # MString used by its string I/O
    ${MC2_WORKTREE_ROOT}/mclib/stuff/style.cpp             # Stuff::SMALL and the other global constants
    ${MC2_WORKTREE_ROOT}/code/objective_text.cpp           # objective string reader/writer (leaf: FitIniFile + log facade)
    ${MC2_WORKTREE_ROOT}/code/objective_flags.cpp          # objective boolean flag table (leaf)

    # MINIMAL-VIABLE-HARNESS-2: paths.cpp is a pure leaf TU (path string globals
    # only -- no mod-index; that logic lives in vfs.cpp, already
    # linked above). Linking it lets tests reference the engine's real path
    # globals (objectPath/artPath/...) instead of stand-ins.
    ${MC2_WORKTREE_ROOT}/mclib/paths.cpp      # path string globals (leaf)

    # V4: the GOS stream handle (gosFileStream) and its gos_* entry points.
    # Disk-only: archive/mod resolution lives above this layer.
    test_gos_file_stream.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/gameos_fileio.cpp

    # gameos safety batch: failed-open stream, indexed-tri check, glyph header validation.
    test_gameos_safety.cpp
    test_gos_texture_state.cpp  # INFRA-06.2 S15: gosTexture state contract
    test_load_abort.cpp         # mission load guard: reason, gate off, retry
    test_load_undo.cpp          # quick load refused after teardown: undo or splash
    # Astra HIGH 12-19: BMP/TGA loader, font metric overflow, TGA encode for textures::save.
    test_image_font_loaders.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/gos_font.cpp
)
mc2_link_gate(mc2_tests)
add_dependencies(mc2_tests mc2_bv_calibration)

# Trigger paths: mclib/mech_skel_import.*, test_torso_twist.cpp.
# Exercise production FK with synthetic scenes and the lane's real Atlas pack.
set(ASSIMP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ASSIMP_INSTALL OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_GLTF_IMPORTER ON CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ALL_EXPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ZLIB ON CACHE BOOL "" FORCE)
set(ASSIMP_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
include(${MC2_WORKTREE_ROOT}/cmake/Mc2Zlib.cmake)
add_subdirectory(${MC2_WORKTREE_ROOT}/3rdparty/assimp out/3rdparty/assimp EXCLUDE_FROM_ALL)
target_link_libraries(mc2_tests PRIVATE assimp::assimp)

# The ABL native-binding headers (ablmc2_internal.h) pull the gui/ and netlib/ headers; only the TUs that include them get those directories.
set_source_files_properties(test_playmovie_deferral.cpp ${MC2_WORKTREE_ROOT}/code/controlgui_chat.cpp ${MC2_WORKTREE_ROOT}/code/mc2movie.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${MC2_WORKTREE_ROOT}/gui;${MC2_WORKTREE_ROOT}/netlib;${MC2_WORKTREE_ROOT}/3rdparty/tracy")
set_source_files_properties(test_abl_position.cpp test_abl_stack_limit.cpp test_cast_census.cpp test_gui_bridge.cpp abl_exec_shim.cpp ${MC2_WORKTREE_ROOT}/code/ablmc2_position.cpp ${MC2_WORKTREE_ROOT}/mclib/abl_script_events.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${MC2_WORKTREE_ROOT}/gui;${MC2_WORKTREE_ROOT}/netlib;${MC2_WORKTREE_ROOT}/3rdparty/tracy")

# LOGGING-FACADE-P0: mc2log.h needs <format>/consteval (C++20); engine headers already build at 23.
set_target_properties(mc2_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)

# The generated printf corpus (one TEST_CASE per converted format pair, thousands of them) exceeds the 65279-section limit of a normal object.
if(MSVC)
    set_source_files_properties(test_printf_corpus.cpp PROPERTIES COMPILE_FLAGS "/bigobj")
endif()

# Only the surface chooser needs Vulkan headers. Keep the SDK's bundled glm out
# of the other translation units, which use the vendored glm::glm target.
find_package(Vulkan REQUIRED)
set_source_files_properties(test_surface_format.cpp PROPERTIES INCLUDE_DIRECTORIES "${Vulkan_INCLUDE_DIR}")

target_include_directories(mc2_tests PRIVATE
    $<TARGET_PROPERTY:ZLIB::ZLIB,INTERFACE_INCLUDE_DIRECTORIES>
    ${MC2_WORKTREE_ROOT}/3rdparty/imgui
    ${MC2_WORKTREE_ROOT}           # for "RenderCore/RenderPassContract.h" style includes
    ${MC2_WORKTREE_ROOT}/mclib
    ${MC2_WORKTREE_ROOT}/GameOS
    ${MC2_WORKTREE_ROOT}/GameOS/include   # XFORM-CONVENTION-HARNESS-1: platform_str.h / gameos.hpp for stuff.hpp chain
    ${MC2_WORKTREE_ROOT}/GameOS/gameos    # XFORM-CONVENTION-HARNESS-1: utils/vec.h pulled by gameos.hpp
    ${MC2_WORKTREE_ROOT}/RenderWorld
    ${MC2_WORKTREE_ROOT}/RenderCore
    ${MC2_WORKTREE_ROOT}/code     # UNIT-PROFILE-SEAM-1: capability.h / unitprofile.h
    ${MC2_WORKTREE_ROOT}/3rdparty/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(mc2_tests PRIVATE ZLIB::ZLIB)
if(WIN32)
    include(${MC2_WORKTREE_ROOT}/3rdparty/curl/mc2_curl.cmake)
else()
    find_package(CURL REQUIRED)
endif()
target_link_libraries(mc2_tests PRIVATE CURL::libcurl)   # test_net_lobby_client (on Windows the static 3rdparty/curl)
if(WIN32)
    target_link_libraries(mc2_tests PRIVATE bcrypt)   # turn_crypto
elseif(NOT APPLE)
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    target_link_libraries(mc2_tests PRIVATE OpenSSL::Crypto)
endif()
if(WIN32)
    target_link_libraries(mc2_tests PRIVATE ole32 windowscodecs)
else()
    target_sources(mc2_tests PRIVATE
        ${MC2_WORKTREE_ROOT}/GameOS/src/platform_winbase.cpp
        ${MC2_WORKTREE_ROOT}/GameOS/src/platform_winuser.cpp
        ${MC2_WORKTREE_ROOT}/GameOS/src/platform_stdlib.cpp
        ${MC2_WORKTREE_ROOT}/GameOS/src/platform_io.cpp)
endif()
target_sources(mc2_tests PRIVATE test_platform_portability.cpp test_platform_winbase.cpp test_data_path.cpp test_folder_lock.cpp)
target_sources(mc2_tests PRIVATE ${MC2_WORKTREE_ROOT}/Platform/DataPath.cpp ${MC2_WORKTREE_ROOT}/Platform/Dialog.cpp
    ${MC2_WORKTREE_ROOT}/Platform/SdlServices.cpp
    ${MC2_WORKTREE_ROOT}/Platform/LegacyFile.cpp)
if(WIN32)
    target_sources(mc2_tests PRIVATE ${MC2_WORKTREE_ROOT}/Platform/win32/System.cpp ${MC2_WORKTREE_ROOT}/Platform/win32/FolderLock.cpp ${MC2_WORKTREE_ROOT}/Platform/win32/Dialog.cpp ${MC2_WORKTREE_ROOT}/Platform/win32/ImportJobTest.cpp ${MC2_WORKTREE_ROOT}/Platform/win32/Network.cpp)
    target_link_libraries(mc2_tests PRIVATE winmm psapi shell32 ws2_32 winhttp)
else()
    target_sources(mc2_tests PRIVATE ${MC2_WORKTREE_ROOT}/Platform/posix/System.cpp ${MC2_WORKTREE_ROOT}/Platform/posix/FolderLock.cpp ${MC2_WORKTREE_ROOT}/Platform/posix/Dialog.cpp ${MC2_WORKTREE_ROOT}/Platform/posix/Network.cpp)
endif()

# Match main build's preprocessor environment so engine headers parse the
# same way they do in production. LINUX_BUILD is the load-bearing one
# (memory/mc2_path_separator_linux_build.md); the engine builds with it
# globally on Windows too.
target_compile_definitions(mc2_tests PRIVATE
    MC2_NET_RUNTIME_TESTS
    LINUX_BUILD
    _CRT_SECURE_NO_WARNINGS
    # XFORM-CONVENTION-HARNESS-1: mclib/xform_conventions.{h,cpp} pulls the
    # Stuff::Matrix4D header chain (stuff.hpp -> gameos.hpp), which selects its
    # platform branch on PLATFORM_WINDOWS and disables the x86 inline-asm matrix
    # path on USE_ASSEMBLER_CODE=0 -- both match the main build's global defines
    # (CMakeLists.txt:62,136). Header-include only; no GL context is created.
    $<$<PLATFORM_ID:Windows>:PLATFORM_WINDOWS>
    USE_ASSEMBLER_CODE=0
)
# MC2_REPO_ROOT / MC2_TEST_FIXTURE_DIR are resolved at runtime by the force-included
# test_repo_root.h: an absolute checkout path in a -D is baked into the object and not
# in the compile-cache key (W114 replayed a deleted worktree's path).
target_include_directories(mc2_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
if(MSVC)
    target_compile_options(mc2_tests PRIVATE /FItest_repo_root.h)
else()
    target_compile_options(mc2_tests PRIVATE SHELL:-include\ test_repo_root.h)
endif()

if(MSVC)
    # /we4002: wrong macro argument count (2-arg CAPTURE misuse) is an error, as it is on clang.
    target_compile_options(mc2_tests PRIVATE /W4 /WX- /we4002)
endif()
mc2_asan_runtime(mc2_tests)

if(NOT WIN32)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/printf_corpus_gen.inc")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/printf_corpus_gen.inc" _native_corpus)
    string(REPLACE "std::snprintf(" "corpusSnprintf(" _native_corpus "${_native_corpus}")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/printf_corpus_native.inc" CONTENT "${_native_corpus}")
    set_source_files_properties(test_printf_corpus.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
endif()

# Make `cmake --build ... --target check` run the tests after build.
add_custom_target(check
    COMMAND mc2_tests
    DEPENDS mc2_tests
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    COMMENT "Running mc2 unit tests"
)

# Convenience target: run only the RenderCore test suite.
add_custom_target(rendercore_tests
    COMMAND mc2_tests --ts=RenderCore
    DEPENDS mc2_tests
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    COMMENT "Running RenderCore substrate unit tests"
)

# CONTRACT-3: per-frame resource-ordering tracking test.
# Standalone binary (own int main, no doctest) because render_contract.cpp
# exercises ordering independently of the doctest runner.
# Native target ownership is supplied by native_render_state.cpp.
add_executable(test_render_contract_3
    test_render_contract_3.cpp
    ${MC2_WORKTREE_ROOT}/mclib/render_contract.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/native_render_state.cpp
    ${MC2_WORKTREE_ROOT}/RenderCore/RenderResourceRegistry.cpp
)

target_include_directories(test_render_contract_3 PRIVATE
    ${MC2_WORKTREE_ROOT}           # for "RenderCore/RenderPassContract.h" style includes
    ${MC2_WORKTREE_ROOT}/mclib
    ${MC2_WORKTREE_ROOT}/RenderCore
    ${MC2_WORKTREE_ROOT}/GameOS
    ${MC2_WORKTREE_ROOT}/3rdparty/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_definitions(test_render_contract_3 PRIVATE
    LINUX_BUILD
    _CRT_SECURE_NO_WARNINGS
)

if(MSVC)
    target_compile_options(test_render_contract_3 PRIVATE /W4 /WX-)
endif()

# render_contract.cpp reads its gates through the typed registry.
mc2_link_gate(test_render_contract_3)

# GameOS debug entry points: standalone binary (own main) so the debugger text sink can be captured.
add_executable(test_gameos_debugging
    test_gameos_debugging.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/gameos_debugging.cpp
)
target_include_directories(test_gameos_debugging PRIVATE
    ${MC2_WORKTREE_ROOT}
    ${MC2_WORKTREE_ROOT}/mclib
    ${MC2_WORKTREE_ROOT}/GameOS
    ${MC2_WORKTREE_ROOT}/GameOS/gameos
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/utils
    ${MC2_WORKTREE_ROOT}/GameOS/include
    ${MC2_WORKTREE_ROOT}/3rdparty/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_compile_definitions(test_gameos_debugging PRIVATE _CRT_SECURE_NO_WARNINGS
    $<$<PLATFORM_ID:Windows>:PLATFORM_WINDOWS> USE_ASSEMBLER_CODE=0)

# UNIT-MODLINT-CLI-1 (Phase-3 slice 3): the offline modder validator CLI.
# Standalone binary that reads a unit facts-JSON, runs the AUTHORITATIVE pure
# validateUnitDefinition() (single source of truth, shared with mc2_tests + the
# engine), and prints modder-readable findings with a CI exit code. GL/IO-free
# like mc2_tests — the only IO is reading the input file. Built from the SAME
# standalone cmake as mc2_tests (build64-tests). No engine, no OpenGL link.
add_executable(mc2_modlint
    ${MC2_WORKTREE_ROOT}/tools/mc2_modlint/mc2_modlint.cpp
)

target_include_directories(mc2_modlint PRIVATE
    ${MC2_WORKTREE_ROOT}/code             # unit_profile_validator.h + facet headers
    ${MC2_WORKTREE_ROOT}/mclib            # mod_conflict.h (shared pure conflict classifier)
    ${MC2_WORKTREE_ROOT}/tools/mc2_modlint
)

target_compile_definitions(mc2_modlint PRIVATE
    LINUX_BUILD
    _CRT_SECURE_NO_WARNINGS
)

if(MSVC)
    target_compile_options(mc2_modlint PRIVATE /W4 /WX-)
endif()

# 1349: standalone robot player planner checks (own main, header-free slice of mission_update_test.cpp).
add_executable(test_mission_planner test_mission_planner.cpp)
target_compile_features(test_mission_planner PRIVATE cxx_std_23)
if(MSVC)
    target_compile_options(test_mission_planner PRIVATE /W4 /WX-)
endif()

# The former contract executables share doctest.
target_sources(mc2_tests PRIVATE
    test_contract_smoke_harness.cpp
    test_shader_contract_harness.cpp
    test_render_state_contract_harness.cpp
    test_objmgr_contract_harness.cpp
    test_ibl_registry_contract_harness.cpp
    test_render_pass_table_harness.cpp
    test_logistics_csv_harness.cpp
    test_bounded_text.cpp
    test_mech_load_bounds.cpp
    test_mover_sim_rules.cpp
    test_mover_ammo_rules.cpp
    test_group_goals.cpp  # move goal search blocks out-of-map cells over stale goalMap contents (offline)
    test_caption_queue.cpp  # ACCESS-13: caption queue order, reading time, bounded waiting list (offline, header-only code/caption_queue.h)
    test_radio_captions.cpp  # ACCESS-01: one caption line per radio call, speaker label, HUD box placement (header-only code/radio_captions.h)
    test_mission_init_caps.cpp
    test_camera_frustum_harness.cpp
    test_alert_pings.cpp  # ACCESS-06: tactical-map alert pings for calls for help: which calls, life, pulse, bound (header-only code/alert_pings.h)
    test_script_reveal.cpp  # MC1 setRevealed: no probe for radius <= 10, one probe per map cell and mission (header-only code/script_reveal.h)
    test_mech_texname_harness.cpp
    test_mech_bodies.cpp  # 2289: guest body frame, swap switch, clean-up kind and simulation-user count (header-only mclib/mech_guest.h)
    test_icon_atlas_harness.cpp
    test_mechicon_damage.cpp  # MECHICON-DAMAGE: a damaged part colours its whole body on stock, enlarged and shrunk icons (header-only code/unit_icon_map.h)
    test_timing_math_harness.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/utils/timing.cpp  # the engine clock over the platform counter
    test_job_system_harness.cpp
    test_los_kernel.cpp
    test_terrain_daylight_harness.cpp
    test_colour_grade.cpp
    test_object_light_row_harness.cpp
    ${MC2_WORKTREE_ROOT}/mclib/render_contract.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/native_render_state.cpp
    ${MC2_WORKTREE_ROOT}/code/job_system.cpp
    ${MC2_WORKTREE_ROOT}/code/los_kernel.cpp
    ${MC2_WORKTREE_ROOT}/code/jobs_fatal.cpp
)
target_compile_features(mc2_tests PRIVATE cxx_std_23)
# Planted sanitizer fault (tools/unit_san.py --fault): empty by default; see test_san_fault.cpp.
set(MC2_SAN_FAULT "" CACHE STRING "heap_uaf | signed_overflow | data_race: compile one deliberate sanitizer fault into mc2_tests")
if(MC2_SAN_FAULT)
    target_compile_definitions(mc2_tests PRIVATE MC2_SAN_FAULT_${MC2_SAN_FAULT}=1)
endif()
target_include_directories(mc2_tests PRIVATE
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/utils
)
find_package(Threads REQUIRED)
find_package(SDL3 CONFIG REQUIRED COMPONENTS SDL3)
# KtxBasis.cpp needs the vendored transcoder; this standalone project must build it itself (a bare
# "basisu_transcoder" is only a -l flag here: "ld.lld: unable to find library -lbasisu_transcoder" on the box).
if(NOT TARGET basisu_transcoder)
    enable_language(C)   # zstddeclib.c
    add_subdirectory("${MC2_WORKTREE_ROOT}/3rdparty/basisu" "${CMAKE_BINARY_DIR}/basisu")
endif()
if(NOT TARGET mc2_zstd_compress)
    add_subdirectory("${MC2_WORKTREE_ROOT}/3rdparty/zstd" "${CMAKE_BINARY_DIR}/zstd")
endif()
target_link_libraries(mc2_tests PRIVATE
    Threads::Threads
    SDL3::SDL3
    basisu_transcoder
    mc2_zstd_compress
)
if(WIN32)
    # The CPU surface tests use SDL3; no graphics context is created.
    add_custom_command(TARGET mc2_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:SDL3::SDL3>"
            "$<TARGET_FILE_DIR:mc2_tests>"
        COMMENT "Copy SDL3 for CPU surface tests"
        VERBATIM
    )
endif()

# Save schema and ABL output bounds exercise their shared production helpers.
target_sources(mc2_tests PRIVATE
    test_save_archive.cpp
    test_match_pause.cpp   # the co-op pause rule: budget, agreed step, stall clock, field order
    test_unit_stance.cpp
    test_trigger_area.cpp  # trigger-area map bounds and the TRIG save round trip (header-only)
    test_terrain_cache_key.cpp
    test_terrain_texture_limits.cpp  # terrain texture/transition table limits keep loading and reuse existing tiles
    test_terrain_spec.cpp
    ${MC2_WORKTREE_ROOT}/code/save_archive.cpp
    test_save_sections.cpp
    test_save_field_omission.cpp
    test_commander_archive.cpp
    test_media_cue_archive.cpp
    test_environment_archive.cpp
    test_contacts_archive.cpp
    test_objective_archive.cpp
    test_logistics_archive.cpp
    test_team_archive.cpp
    test_object_manager_archive.cpp
    test_watch_list_archive.cpp
    test_navigation_archive.cpp
    test_abl_archive.cpp
    test_abl_module_archive.cpp
    test_abl_environment_archive.cpp
    test_save_identity.cpp
    test_warrior_archive.cpp
    test_object_value_codec.cpp
    test_old_saves.cpp  # saves of released builds pass today's pre-teardown checks (archive on this PC only)
    test_save_other_systems.cpp  # save and network numbers are the same on every system (fixtures read on Windows, record byte sizes)
    ${MC2_WORKTREE_ROOT}/code/save_sections.cpp
    ${MC2_WORKTREE_ROOT}/code/mission_systems.cpp
    test_mission_systems.cpp  # mission system rows: write/read blocks, row order, known() through the rows
    ${MC2_WORKTREE_ROOT}/code/mover_dynamics_init.cpp
    test_abl_outarrays.cpp
    test_abl_bounds.cpp  # ABL capacity checks: array counts, local sum, eternal/library tables, restore quarantine, STOP formats
)
target_sources(mc2_tests PRIVATE test_editor_mission_reader.cpp)
target_sources(mc2_tests PRIVATE test_editor_bounds.cpp)  # EDITOR-PLAYTEST-1213 043-C1/C2 041-C4/C5 bounded-copy kernels
target_sources(mc2_tests PRIVATE test_playtest_bridge.cpp)  # EDITOR-PLAYTEST-1213 043-C4: playtest bridge never overwrites stock missions
target_sources(mc2_tests PRIVATE test_combat_retirement.cpp)
target_sources(mc2_tests PRIVATE test_brain_memory_limits.cpp)
target_sources(mc2_tests PRIVATE test_gos_vec.cpp ${MC2_WORKTREE_ROOT}/GameOS/gameos/utils/vec.cpp)  # INFRA-06.2 S7: vec/mat math pins + the clean-room implementation
include("${MC2_WORKTREE_ROOT}/tools/vfx_oracle/CMakeLists.txt")
target_sources(vfx_lifecycle_tests PRIVATE test_vfx_frozen_clouds.cpp)
target_sources(vfx_lifecycle_tests PRIVATE
    test_vfx_native_playback.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_runtime.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_emitters.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_tubes.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_geometry.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_render.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_format.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_catalog.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_curve.cpp
    ${MC2_WORKTREE_ROOT}/mclib/fx/fx_mesh_data.cpp
    ${MC2_WORKTREE_ROOT}/tools/mc2fx/fx_compare.cpp)
# The frozen-cloud tests own the particle bridge capture instead of the platform sink.
set_source_files_properties("${MC2_WORKTREE_ROOT}/tools/vfx_oracle/lifecycle_platform.cpp"
    PROPERTIES COMPILE_DEFINITIONS "gos_particle_bridge_flush=vfx_test_unused_particle_bridge_flush")
target_sources(mc2_tests PRIVATE test_vfx_frozen_driver.cpp)
target_link_libraries(mc2_tests PRIVATE enet plum-static)
target_sources(mc2_tests PRIVATE
    test_heat_model.cpp test_sim_rng.cpp test_tactical_order_queue.cpp test_mission_order_ingress.cpp test_authored_route.cpp
    test_command_replay.cpp test_control_verbs.cpp test_tacorder_wire.cpp test_tactic_table.cpp test_health_bar_place.cpp test_pending_betty.cpp
    ${MC2_WORKTREE_ROOT}/code/command_replay.cpp
    ${MC2_WORKTREE_ROOT}/code/sim_rng.cpp
    ${MC2_WORKTREE_ROOT}/code/tactical_order_queue.cpp
)
target_sources(mc2_tests PRIVATE test_agent_observation.cpp ${MC2_WORKTREE_ROOT}/code/agent_observation.cpp)
set_source_files_properties(${MC2_WORKTREE_ROOT}/code/agent_observation.cpp PROPERTIES COMPILE_DEFINITIONS MC2_AGENT_OBSERVATION_PURE)
set_source_files_properties(test_mission_order_ingress.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${MC2_WORKTREE_ROOT}/gui;${MC2_WORKTREE_ROOT}/netlib;${MC2_WORKTREE_ROOT}/3rdparty/tracy")
# The Part fixtures compile the same leaf sources as the engine.
target_sources(mc2_tests PRIVATE
    test_part_archive.cpp
    ${MC2_WORKTREE_ROOT}/code/mission_init_parts.cpp
    ${MC2_WORKTREE_ROOT}/code/mission_parts_archive.cpp
    ${MC2_WORKTREE_ROOT}/mclib/cident.cpp
    ${MC2_WORKTREE_ROOT}/mclib/mathfunc.cpp
)
set_source_files_properties(test_part_archive.cpp
    ${MC2_WORKTREE_ROOT}/code/mission_init_parts.cpp
    ${MC2_WORKTREE_ROOT}/code/mission_parts_archive.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${MC2_WORKTREE_ROOT}/gui;${MC2_WORKTREE_ROOT}/netlib;${MC2_WORKTREE_ROOT}/3rdparty/tracy")
# B7o.1: TG_TypeNode virtual destructor (header-only plus local stubs for the base out-of-line virtuals)
target_sources(mc2_tests PRIVATE test_tg_type_node_dtor.cpp)
file(READ "${MC2_WORKTREE_ROOT}/mclib/tgl_types.cpp" tg_type_source)
string(FIND "${tg_type_source}" "char *GetNumberData (char *rawData, char *result, size_t resultSize)" tg_helpers_start)
string(FIND "${tg_type_source}" "void TG_TypeNode::destroy (void)" tg_helpers_end)
string(FIND "${tg_type_source}" "long TG_TypeNode::MakeFromHelper (BYTE *aseBuffer, mc2::czstring fileName)" tg_node_start)
string(FIND "${tg_type_source}" "bool TG_TypeNode::LoadBinaryCopy (File &binFile)" tg_node_end)
string(FIND "${tg_type_source}" "long TG_TypeShape::MakeFromHelper (BYTE *aseBuffer, mc2::czstring fileName)" tg_shape_start)
if(tg_helpers_start LESS 0 OR tg_helpers_end LESS 0 OR tg_node_start LESS 0 OR tg_node_end LESS 0 OR tg_shape_start LESS 0)
    message(FATAL_ERROR "TG ASE helper source boundaries changed: mclib/tgl_types.cpp")
endif()
math(EXPR tg_helpers_length "${tg_helpers_end} - ${tg_helpers_start}")
math(EXPR tg_node_length "${tg_node_end} - ${tg_node_start}")
string(LENGTH "${tg_type_source}" tg_type_length)
math(EXPR tg_shape_length "${tg_type_length} - ${tg_shape_start}")
string(SUBSTRING "${tg_type_source}" ${tg_helpers_start} ${tg_helpers_length} tg_type_helpers)
string(SUBSTRING "${tg_type_source}" ${tg_node_start} ${tg_node_length} tg_type_node_helper)
string(SUBSTRING "${tg_type_source}" ${tg_shape_start} ${tg_shape_length} tg_type_shape_helper)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/tg_type_helpers.inc" CONTENT "${tg_type_helpers}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/tg_type_node_helper.inc" CONTENT "${tg_type_node_helper}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/tg_type_shape_helper.inc" CONTENT "${tg_type_shape_helper}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MC2_WORKTREE_ROOT}/mclib/tgl_types.cpp")
set_source_files_properties(test_tg_type_node_dtor.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
# B7o.3: actor appearance owner protocol (header-only, code/appearance_owner.h)
target_sources(mc2_tests PRIVATE test_actor_appearance_owner.cpp)
# A2: the ABL debugger managers are created in one place (source pins; the interpreter is not in this tier)
target_sources(mc2_tests PRIVATE test_abl_debugger_lifetime.cpp)

# B7o.4: queued waypoint marker owners (header-only, code/warrior_queue_markers.h): byte-level oracle histories, final pool slice (ASan), rebind, restore
target_sources(mc2_tests PRIVATE test_warrior_queue_markers.cpp)
# B7o.6a/6b: TG_ShapeRec transfer (reset fields), parent rebuild after detach and compaction; since 6b the record owns its node
target_sources(mc2_tests PRIVATE test_tg_shape_rec_transfer.cpp)
target_sources(mc2_tests PRIVATE test_empty_triangles.cpp)
target_sources(mc2_tests PRIVATE test_vertex_pool.cpp)
# B7 proof gap: GameObject zero-fill against a poisoned operator new (header-only, code/object_zero_new.h)
target_sources(mc2_tests PRIVATE test_object_zero_new.cpp)

# Missing GLM leaves the existing unit tier usable, but cannot prove a math migration.
if(NOT TARGET glm::glm)
    if(EXISTS "${MC2_WORKTREE_ROOT}/3rdparty/glm/glm/glm.hpp")
        add_library(mc2_identity_glm INTERFACE)
        target_include_directories(mc2_identity_glm SYSTEM INTERFACE "${MC2_WORKTREE_ROOT}/3rdparty/glm")
        add_library(glm::glm ALIAS mc2_identity_glm)
    else()
        find_package(glm 1.0.1 EXACT CONFIG QUIET)
    endif()
endif()
if(TARGET glm::glm)
    set(MC2_IDENTITY_SOURCES
        test_glm_math_identity.cpp   # step 5: the glm engine math (convention adapters, byte formats)
    )
    target_sources(mc2_tests PRIVATE ${MC2_IDENTITY_SOURCES})
    target_link_libraries(mc2_tests PRIVATE glm::glm)
    # Uncalled legacy class self-tests reference engine services; only the math is needed here.
    if(MSVC)
        set_property(SOURCE ${MC2_IDENTITY_SOURCES} APPEND PROPERTY COMPILE_OPTIONS /fp:precise /Gy)
        target_link_options(mc2_tests PRIVATE /OPT:REF /INCREMENTAL:NO)
    else()
        set_property(SOURCE ${MC2_IDENTITY_SOURCES} APPEND PROPERTY COMPILE_OPTIONS
            -fno-fast-math -ffp-contract=off -ffunction-sections -fdata-sections)
        if(APPLE)
            target_link_options(mc2_tests PRIVATE -Wl,-dead_strip)
        else()
            target_link_options(mc2_tests PRIVATE -Wl,--gc-sections)
        endif()
    endif()
    message(STATUS "Stuff/GLM bit-identity corpus enabled (GLM 1.0.1, scalar, precise)")
else()
    message(WARNING "Stuff/GLM bit-identity corpus NOT BUILT: vendor GLM 1.0.1; sim migration NOT PROVEN")
endif()

# Preferences use real disk IO; keyboard application remains an engine adapter.
target_sources(mc2_tests PRIVATE
    test_preferences.cpp
    ${MC2_WORKTREE_ROOT}/code/prefs_io.cpp
    ${MC2_WORKTREE_ROOT}/mclib/gamelog.cpp
)
set_source_files_properties(${MC2_WORKTREE_ROOT}/code/prefs_io.cpp test_preferences.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${MC2_WORKTREE_ROOT}/gui;${MC2_WORKTREE_ROOT}/netlib;${MC2_WORKTREE_ROOT}/3rdparty/tracy")

# Exercise the shipped mixer with SDL's dummy device: no game, window, or hardware audio.
find_package(SDL3_mixer REQUIRED)
target_sources(mc2_tests PRIVATE
    test_audio_backend.cpp
    test_audio_resample.cpp
    ${MC2_WORKTREE_ROOT}/GameOS/gameos/gameos_sound.cpp
)
set_source_files_properties(${MC2_WORKTREE_ROOT}/GameOS/gameos/gameos_sound.cpp test_audio_backend.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${MC2_WORKTREE_ROOT}/3rdparty/tracy")
target_link_libraries(mc2_tests PRIVATE SDL3_mixer::SDL3_mixer)
if(WIN32)
    add_custom_command(TARGET mc2_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:SDL3_mixer::SDL3_mixer>" "$<TARGET_FILE_DIR:mc2_tests>"
        VERBATIM)
endif()

# Characterize the production query arithmetic without pulling renderer/sim
# services into the unit binary. These are verbatim source slices, regenerated
# on source changes; no second implementation or production query refactor.
file(READ "${MC2_WORKTREE_ROOT}/code/turret_weapons.cpp" turret_source)
# Protect all eight hit/miss sites, including the NO_ERR-returning replay path.
string(REPLACE ";" "@SC@" turret_source "${turret_source}")
string(REGEX MATCHALL "if \\(!weaponFX\\)[ \t\r\n]*(\\{[^}]*\\}|return(\\(NO_ERR\\))?@SC@)" turret_fx_guards "${turret_source}")
list(LENGTH turret_fx_guards turret_fx_guard_count)
if(NOT turret_fx_guard_count EQUAL 8)
    message(FATAL_ERROR "Expected all 8 turret bolt guards, got ${turret_fx_guard_count}")
endif()
set(turret_fx_guard "")
foreach(guard IN LISTS turret_fx_guards)
    string(REPLACE "@SC@" ";" guard "${guard}")
    string(REPLACE "return(NO_ERR)" "return" guard "${guard}")
    string(APPEND turret_fx_guard "guards.emplace_back([&]() { auto* weaponFX = manager.result; ${guard} ++connects; });\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/turret_fx_guard.inc" CONTENT "${turret_fx_guard}")
set_source_files_properties(test_weapon_events.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MC2_WORKTREE_ROOT}/code/turret_weapons.cpp")
function(mc2_height_slice output source begin end)
    file(READ "${MC2_WORKTREE_ROOT}/${source}" text)
    string(FIND "${text}" "${begin}" first)
    string(FIND "${text}" "${end}" last)
    if(first LESS 0 OR last LESS first)
        message(FATAL_ERROR "Terrain height characterization source boundary changed: ${source}")
    endif()
    math(EXPR length "${last} - ${first}")
    string(SUBSTRING "${text}" ${first} ${length} body)
    set(${output} "${body}" PARENT_SCOPE)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MC2_WORKTREE_ROOT}/${source}")
endfunction()
mc2_height_slice(waypoint_draw_record code/warrior_draw.cpp
    "    for (int i = 0; i < numTacOrdersQueued; ++i) {" "\nvoid mc2::render_view::drawHudWaypoints")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/waypoint_draw_record.inc" CONTENT "${waypoint_draw_record}")
target_sources(mc2_tests PRIVATE test_waypoint_draw_record.cpp)
set_source_files_properties(test_waypoint_draw_record.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")

# Faulty-mod guards: extract the production decisions, including the list call sites.
# Keep these slices/tests when reverting production files for the lane's RED run.
mc2_height_slice(broken_mod_camera code/gamecam.cpp
    "inline GameObjectPtr getCamObject " "\nlong cameraLineChanged")
mc2_height_slice(broken_mod_draw GameOS/gameos/gameos_graphics_hud.cpp
    "void __stdcall gos_TextDraw(" "void gos_TextDrawSingleLine(")
mc2_height_slice(broken_mod_length GameOS/gameos/gameos_graphics_hud.cpp
    "void __stdcall gos_TextStringLength(" "    const gosFont* const font = g_gos_renderer->getTextAttributes().FontHandle;")
mc2_height_slice(broken_mod_bounds GameOS/gameos/gameos_graphics_hud.cpp
    "void __stdcall gos_TextVisualBounds(" "    const gosFont* const font = g_gos_renderer->getTextAttributes().FontHandle;\n    if(!font) {   // no font")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/broken_mod_text.inc"
    CONTENT "${broken_mod_draw}\n${broken_mod_length}measured = text; }\n${broken_mod_bounds}bounded = text; }\n")
mc2_height_slice(broken_mod_icon code/logisticsmechicon.cpp
    "void LogisticsMechIcon::assignAnimation(" "void LogisticsMechIcon::setMech(")
mc2_height_slice(broken_mod_pilot code/logisticspilotlistbox.cpp
    "void LogisticsPilotListBoxItem::setAnimation(" "void LogisticsPilotListBoxItem::render()")
mc2_height_slice(broken_mod_mech code/mechlistbox.cpp
    "void MechListBoxItem::assignAnimation(" "MechListBoxItem& MechListBoxItem::operator=(")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/broken_mod_list_assign.inc"
    CONTENT "${broken_mod_icon}\n${broken_mod_pilot}\n${broken_mod_mech}")
mc2_height_slice(broken_mod_outline code/logisticsmechicon.cpp
    "\tlong color =" "\toutline.setColor( color );")
mc2_height_slice(broken_mod_selection code/missionselectionscreen.cpp
    "int MissionSelectionScreen::handleMessage(" "bool MissionSelectionScreen::setMission(")
mc2_height_slice(broken_mod_selection_init code/missionselectionscreen.cpp
    "\t// getButton() returns nullptr when a mod layout lacks the id." "void MissionSelectionScreen::render(")
mc2_height_slice(broken_mod_caption code/missionselectionscreen.cpp
    "\t// Use >= 0 (not != -1):" "\tif ( LogisticsData::instance->skipLogistics() )")
mc2_height_slice(broken_mod_briefing_init code/missionbriefingscreen.cpp
    "\tmissionListBox.setDisabledFX( -1 );" "\tcamera.init( statics[VIDEO_SCREEN]")
mc2_height_slice(broken_mod_briefing_update code/missionbriefingscreen.cpp
    "\tconst bool tourRunning = !bClicked;" "\tint oldSel = missionListBox.GetSelectedItem();")
mc2_height_slice(broken_mod_pause_click code/pausewindow.cpp
    "void PauseWindow::handleClick(" "bool PauseWindow::inRect(")
mc2_height_slice(broken_mod_pause_end code/pausewindow.cpp
    "void PauseWindow::end()" "//*************************************************************************************************\n// end of file")
# The lookup is new; it is unused and need not exist in the pre-fix RED slice.
file(READ "${MC2_WORKTREE_ROOT}/code/pausewindow.cpp" broken_mod_pause_source)
string(FIND "${broken_mod_pause_source}" "ControlButton* PauseWindow::buttonById(" broken_mod_lookup_pos)
set(broken_mod_pause_lookup "")
if(NOT broken_mod_lookup_pos LESS 0)
    mc2_height_slice(broken_mod_pause_lookup code/pausewindow.cpp
        "ControlButton* PauseWindow::buttonById(" "void PauseWindow::handleClick(")
endif()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/broken_mod_pause_methods.inc"
    CONTENT "${broken_mod_pause_lookup}\n${broken_mod_pause_click}\n${broken_mod_pause_end}")
mc2_height_slice(broken_mod_pause_restrictions code/pausewindow.cpp
    "\tconst std::string& campaignName =" "// PAUSE-IMGUI-SLICE-1: gate")
mc2_height_slice(broken_mod_pause_counts code/pausewindow.cpp
    "void PauseWindow::init( FitIniFile& file )" "\n\tif ( buttons )\n\t\tbuttons.reset();\n\n\tif ( buttonData )")
string(REPLACE "void PauseWindow::init( FitIniFile& file )\n{" "" broken_mod_pause_counts "${broken_mod_pause_counts}")
mc2_height_slice(broken_mod_control_init code/controlgui_init.cpp
    "void ControlButton::initButtons(" "\t\t{\n\t\t\tZoneScopedN(\"ControlButton::initButtons metadata\");")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/broken_mod_control_init.inc"
    CONTENT "${broken_mod_control_init}\n} }\n")
foreach(slice camera outline selection selection_init caption briefing_init briefing_update pause_restrictions pause_counts)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/broken_mod_${slice}.inc" CONTENT "${broken_mod_${slice}}")
endforeach()
target_sources(mc2_tests PRIVATE test_layout_index.cpp test_broken_mod_files.cpp)
set_source_files_properties(test_layout_index.cpp test_broken_mod_files.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(broken_mod_stop_line GameOS/gameos/gameos_debugging.cpp
    "// STOP_LINE_BEGIN" "// STOP_LINE_END")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/broken_mod_stop_line.inc" CONTENT "${broken_mod_stop_line}")
mc2_height_slice(broken_mod_validate_scene mclib/assimp_importer.cpp
    "bool ValidateScene(" "std::optional<const aiNode*> FindNodeForMesh(")
mc2_height_slice(broken_mod_shared_layout gui/logisticsscreen.cpp
    "void LogisticsScreen::init( FitIniFile& file," "bool LogisticsScreen::tryInitDefsOnly(")
# Only redirect the diagnostic sink; all loading/allocation decisions remain verbatim.
string(REPLACE "std::fprintf" "recordLayoutDiagnostic" broken_mod_shared_layout "${broken_mod_shared_layout}")
mc2_height_slice(broken_mod_shared_button gui/logisticsscreen.cpp
    "aButton* LogisticsScreen::getButton(" "aButton* LogisticsScreen::getButtonByIndex(")
foreach(slice validate_scene shared_layout shared_button)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/broken_mod_${slice}.inc" CONTENT "${broken_mod_${slice}}")
endforeach()
mc2_height_slice(ui_parse_uint gui/UiDefs_parse.cpp
    "static bool parseUInt(" "unsigned int parseColor(")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ui_parse_uint.inc" CONTENT "${ui_parse_uint}")
target_sources(mc2_tests PRIVATE test_broken_mod_shared.cpp)
set_source_files_properties(test_broken_mod_shared.cpp test_ui_defs_lockstep.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
file(READ "${MC2_WORKTREE_ROOT}/mclib/camera.h" camera_source)
string(REPLACE ";" "@SC@" camera_source "${camera_source}")
string(REGEX MATCHALL "float vmx = viewMulX[^@]*@SC@[ \t\r\n]*if \\(vmx == 0.0f[^@]*@SC@" camera_viewports "${camera_source}")
set(camera_viewport_checks "")
foreach(viewport IN LISTS camera_viewports)
    string(REPLACE "@SC@" ";" viewport "${viewport}")
    string(APPEND camera_viewport_checks "{ ${viewport} check(vmx, vmy, vax, vay); }\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/camera_viewports.inc" CONTENT "${camera_viewport_checks}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MC2_WORKTREE_ROOT}/mclib/camera.h")
# Terrain skirt edges: N/S/W/E strips must lie on the matching patch border (not transposed).
mc2_height_slice(terrain_skirt_edges GameOS/gameos/vulkan_terrain_island_island.cpp
    "    // Mirrors GL's buildEdge lambda (" "    if (skirtVerts.empty() || skirtIdx.empty()) return nullptr;")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/terrain_skirt_edges.inc" CONTENT "${terrain_skirt_edges}")
mc2_height_slice(control_gui_region code/controlgui.cpp
    "bool ControlGui::inRegion(" "// One choice of bar membership")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/control_gui_region.inc" CONTENT "${control_gui_region}")
mc2_height_slice(imported_node mclib/assimp_importer.cpp "bool mc2mechanim::GetImportedNodeWorld(" "\nnamespace {\n// Advance")
mc2_height_slice(imported_matrix mclib/assimp_importer.cpp "inline aiMatrix4x4 rowMajorToAi(" "inline void aiToRowMajor(")
mc2_height_slice(imported_los code/mover_combat.cpp "    float height = 15.0f;" "long Mover::clearWeaponFireChunks")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/imported_node.inc" CONTENT "${imported_matrix}${imported_node}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/imported_los.inc" CONTENT "glm::vec3 Mover::getLOSPosition() {\n${imported_los}")
# 242: the real setWatchID / assignAllWatchIDs bodies, compiled against a stand-in manager (test_objmgr_contract_harness.cpp).
mc2_height_slice(objmgr_watch_assign code/objmgr.cpp "void GameObjectManager::setWatchID (GameObjectPtr obj) {" "void GameObjectManager::freeMover")
mc2_height_slice(objmgr_trade code/objmgr.cpp "void GameObjectManager::tradeMover" "TerrainObjectPtr GameObjectManager::getTerrainObject")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/objmgr_watch_assign.inc" CONTENT "${objmgr_watch_assign}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/objmgr_trade.inc" CONTENT "${objmgr_trade}")
set_property(SOURCE test_objmgr_contract_harness.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(imported_sample mclib/assimp_importer.cpp "bool sampleActorClip(" "// Build the GPU per-bone MODEL delta")
mc2_height_slice(imported_duration mclib/assimp_importer.cpp "inline aiMatrix4x4 rowMajorToAi(" "// 1C/P9: per-frame clip choice")
mc2_height_slice(imported_ground mclib/assimp_importer.cpp "void groundActorPose(" "// FOOT-GROUNDING-1 (draw side): extra lift for a fallen clip.")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/imported_sample.inc" CONTENT "${imported_duration}${imported_sample}${imported_ground}")
set_source_files_properties(test_mech_clip_state.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(layout_flat code/logisticsvariant_stats.cpp
    "int\tLogisticsVariant::getComponents( long& count, long* array )"
    "std::expected<void, int> LogisticsVariant::removeComponent")
mc2_height_slice(layout_restore code/logisticsvariant.cpp
    "bool LogisticsVariant::restoreLocationRecord(" "bool LogisticsVariant::addComponent(")
mc2_height_slice(layout_mount_helpers code/logisticsvariant_package.cpp
    "namespace {" "int LogisticsVariant::packageCheck(")
mc2_height_slice(layout_mounts code/logisticsvariant_package.cpp
    "int LogisticsVariant::getPackageMounts(" "LogisticsVariant::LocationPlace LogisticsVariant::packageLocationPlace(")
mc2_height_slice(logistics_package_lookup code/logisticsvariant.cpp
    "const mc2pkg::PackageChassis* LogisticsChassis::getPackage()" "int LogisticsChassis::init(")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/logistics_package_lookup.inc" CONTENT "${logistics_package_lookup}")
set_source_files_properties(test_package_chassis.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(capture_recovery code/mission_update_test.cpp "    const bool recoverCapture =" "    std::vector<mc2::player::SquadIntent> squads")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/capture_recovery.inc" CONTENT "${capture_recovery}")
mc2_height_slice(campaign_hiring code/missionbegin.cpp "\t\t\t\tif ( ld->getCBills() < 100000000 )" "\t\t\t\tauto fg = ld->getForceGroup();")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/campaign_hiring.inc" CONTENT "${campaign_hiring}")
mc2_height_slice(player_eject code/missiongui_uicmd.cpp "\telse if (line.compare(0, 6, \"order \") == 0 &&" "\t\tTeam* pTeam = Team::home;\n\t\tconst long homeCmdr = Commander::home ? Commander::home->getId() : -1;\n\t\tlong sel = 0;")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/player_eject.inc" CONTENT "${player_eject}")
mc2_height_slice(simulation_random mclib/routines.cpp "long RandomNumber (long range)" "bool RollDice (long percent)")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/simulation_random.inc" CONTENT "${simulation_random}")
set_source_files_properties(test_appearance_rng.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(capture_support_safe code/mission_update_test.cpp "        const auto safe =" "        bool purchased =")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/capture_support_safe.inc" CONTENT "${capture_support_safe}")
set_source_files_properties(test_techbrain_layer.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(layout_armor_stats code/logisticsvariant_stats.cpp
    "int LogisticsVariant::getCost(" "const std::string& LogisticsVariant::getMechClass()")
mc2_height_slice(layout_armor_pool code/logisticsvariant_stats.cpp
    "int LogisticsVariant::getArmor(" "bool LogisticsVariant::hasXLEngine() const")
mc2_height_slice(layout_armor_edit code/logisticsvariant.cpp
    "mc2::armor::Allocation LogisticsVariant::armorCapacity()" "// Armor allocation end.")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/layout_deployment.inc"
    CONTENT "${layout_mount_helpers}\n${layout_flat}\n${layout_mounts}\n${layout_restore}\n${layout_armor_stats}\n${layout_armor_pool}\n${layout_armor_edit}")
mc2_height_slice(layout_accept code/logisticsdata_modify.cpp
    "const char* LogisticsData::mechLabSaveRefusal()" "\n\tbool bFound = 0;")
mc2_height_slice(layout_accept_stock code/logisticsvariant.cpp
    "bool LogisticsVariant::operator==( " "int LogisticsVariant::init( CSVFile*")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/layout_accept.inc" CONTENT "${layout_accept_stock}\n${layout_accept}\nreturn {};\n}\n")
mc2_height_slice(layout_stock_mounts code/logisticsvariant.cpp
    "omniMech = mc2pkg::stockOmniMech(authoredName);" "if (!stockMountsKnown)")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/layout_stock_mounts.inc" CONTENT "${layout_stock_mounts}")
set_source_files_properties(test_results_ui_canvas.cpp PROPERTIES COMPILE_DEFINITIONS "MC2_RESULTS_SOURCE_ROOT=\"${MC2_WORKTREE_ROOT}\"")
set_source_files_properties(test_colour_grade.cpp PROPERTIES COMPILE_DEFINITIONS "MC2_COLOUR_SOURCE_ROOT=\"${MC2_WORKTREE_ROOT}\"")
set_source_files_properties(test_missiongui_input_fixes.cpp PROPERTIES COMPILE_DEFINITIONS "MC2_MISSIONGUI_SOURCE_ROOT=\"${MC2_WORKTREE_ROOT}\"")
set_source_files_properties(test_canon_variants.cpp PROPERTIES COMPILE_DEFINITIONS "MC2_CANON_SOURCE_ROOT=\"${MC2_WORKTREE_ROOT}\"")
set_source_files_properties(test_update_apply.cpp PROPERTIES COMPILE_DEFINITIONS "MC2_UPDATE_SOURCE_ROOT=\"${MC2_WORKTREE_ROOT}\"")
set_source_files_properties(test_chassis_layout.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}"
    COMPILE_DEFINITIONS "MC2_LAYOUT_SOURCE_ROOT=\"${MC2_WORKTREE_ROOT}\"")
mc2_height_slice(prop_lod_range GameOS/gameos/gos_static_prop_registry_internal.h
    "struct RecipeRange {" "// Registry gates")
mc2_height_slice(prop_lod_register GameOS/gameos/gos_static_prop_registry.cpp
    "int32_t registerRecipe(" "void markVisible(")
mc2_height_slice(prop_lod_invalidate GameOS/gameos/gos_static_prop_registry.cpp
    "void invalidate(int32_t regIdx)" "// 2b Stage 2: monotonic dirty signal")
mc2_height_slice(prop_lod_store GameOS/gameos/gos_static_prop_batcher_seam.cpp
    "void GpuStaticPropBatcher::clearPersistentStatic()" "bool GpuStaticPropBatcher::buildRecipeFromShape(")
mc2_height_slice(prop_lod_forget GameOS/gameos/gos_static_prop_batcher_shadow.cpp
    "static uint64_t propLodKey(" "void mc2_static_prop_retype_far_tier(")
mc2_height_slice(prop_lod_unload GameOS/gameos/gos_static_prop_batcher_mapload.cpp
    "void GpuStaticPropBatcher::onMapUnload()" "//\n// Packet enumeration:")
mc2_height_slice(prop_lod_publish GameOS/gameos/gos_static_prop_batcher_mapload.cpp
    "// Publishes a LOD group" "// Publish end.")
foreach(part range register invalidate store forget unload publish)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/prop_lod_${part}.inc" CONTENT "${prop_lod_${part}}")
endforeach()
set_source_files_properties(test_prop_lod_evaluation.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
set_source_files_properties(test_prop_lod_state.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(prop_geometry_feed GameOS/gameos/gos_static_prop_batcher_shadow.cpp
    "extern \"C\" int mc2_shadow_island_get_geometry_feed(" "// VK-P11 STATIC-PROP COLOR")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/prop_geometry_feed.inc" CONTENT "${prop_geometry_feed}")
mc2_height_slice(water_rocks shaders/vulkan/water_geom.frag.slang "float4 waterRocks(" "#include \"terrain/edge_haze.slang\"")
string(REPLACE "if (dot(d, d) < reach * reach) hits" "hits" water_rocks_all "${water_rocks}")   # the same without its distance test
if(water_rocks_all STREQUAL water_rocks)
    message(FATAL_ERROR "waterRocks: its distance test has changed")
endif()
string(REPLACE "float4 waterRocks(" "float4 waterRocksAll(" water_rocks_all "${water_rocks_all}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/water_rocks.inc" CONTENT "${water_rocks}${water_rocks_all}")
set_source_files_properties(test_water_reactive.cpp test_shore_surf.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(prop_lod_retype GameOS/gameos/gos_static_prop_batcher_shadow.cpp
    "void mc2_static_prop_retype_far_tier(" "bool mc2_static_prop_has_gpu_tree_lods")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/prop_lod_retype.inc" CONTENT "${prop_lod_retype}")
set_source_files_properties(test_prop_lod_retype.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(tree_register_shapes mclib/bdactor_type.cpp
    "void TreeAppearanceType::registerRenderShapes()" "void TreeAppearanceType::destroy (void)")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/tree_register_shapes.inc" CONTENT "${tree_register_shapes}")
set_source_files_properties(test_tree_far_level.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(carbon_leg_armor code/mech.cpp "\t\tcurLeg =" "\n\t\tarmorEffect = armorHead")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/carbon_leg_armor.inc" CONTENT "${carbon_leg_armor}")
mc2_height_slice(carbon_difficulty code/mover_attack.cpp "\tif (!MPlayer)\n\t\tattackChance = applyDifficultySkill(" "\n\tconst auto pilotRange")
mc2_height_slice(carbon_difficulty code/mover_attack.cpp "\tif (!MPlayer)\n\t\tattackChance = applyDifficultySkill" "\n\n\tconst auto pilotRange")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/carbon_difficulty.inc" CONTENT "${carbon_difficulty}")
target_sources(mc2_tests PRIVATE test_carbon_correctness.cpp)
set_source_files_properties(test_carbon_correctness.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(radio_init code/radio.cpp "long Radio::init (char *fileName" "constexpr int NO_PLAY")
mc2_height_slice(radio_destructor code/radio.h "\t\t~Radio (void)" "\t\tlong init (char *fileName")
mc2_height_slice(radio_purge code/gamesound.cpp "\tfor (long i=0;i<MAX_RADIOS;i++)" "\tradioNoiseFile.reset();")
mc2_height_slice(radio_warrior_init code/warrior.cpp "\t\tradio = new Radio;" "\tresult = warriorFile->readIdInt(\"PaintScheme\"")
mc2_height_slice(radio_warrior_destroy code/warrior.cpp "MechWarrior::~MechWarrior (void)" "\tif (brain) {")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/radio_init.inc" CONTENT "${radio_init}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/radio_destructor.inc" CONTENT "${radio_destructor}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/radio_purge.inc" CONTENT "${radio_purge}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/radio_warrior.inc" CONTENT "${radio_warrior_destroy}\n}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/radio_warrior_init.inc" CONTENT "${radio_warrior_init}")
target_sources(mc2_tests PRIVATE test_radio_ownership.cpp)
set_source_files_properties(test_radio_ownership.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(best_target code/ablmc2_camera.cpp "GameObjectPtr calcBestTarget (" "// ABL runs on the sim worker;")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/best_target.inc" CONTENT "${best_target}")
mc2_height_slice(order_move_to_object code/ablmc2_orders.cpp "void execOrderMoveToObject (void) {" "void execOrderMoveToContact (void) {")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/order_move_to_object.inc" CONTENT "${order_move_to_object}")
target_sources(mc2_tests PRIVATE test_abl_order_move_object.cpp)
set_source_files_properties(test_abl_order_move_object.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
# Exercise the production variant ownership bodies with counted chassis lifetimes.
mc2_height_slice(variant_destroy code/logisticsvariant.cpp "void LogisticsVariant::releaseChassisRef()" "LogisticsVariant::LogisticsVariant( const LogisticsVariant& src )")
mc2_height_slice(variant_assign code/logisticsvariant.cpp "LogisticsVariant& LogisticsVariant::operator=" "bool LogisticsVariant::operator==")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/variant_lifetime.inc" CONTENT "${variant_destroy}\n${variant_assign}")
set_source_files_properties(test_logistics_csv_harness.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
# Trigger paths: Gates/gate_rows_0.inc, code/{mover_attack,mech_weapons,gvehicl_weapons}.cpp.
mc2_height_slice(called_floors code/mover_attack.cpp "float headMod = HeadShotModifier;" "if (pilot && pilot->isSharpShooter())")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/called_floors.inc" CONTENT "${called_floors}")
foreach(shooter mech gvehicl)
    mc2_height_slice(called_hit code/${shooter}_weapons.cpp "if (calledMode == called_shot::kFloors && (aimLocation != -1))" "\n\t\t\t\t}\n\t\t\t\telse {\n\t\t\t\t\tweaponFX->connect(this, *targetPoint")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/called_${shooter}.inc" CONTENT "${called_hit}")
endforeach()
set_source_files_properties(test_gate.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
# Trigger paths: code/weaponbolt*, code/object_slot_codec.h, code/objmgr_io.cpp.
mc2_height_slice(aimed_impact code/weaponbolt.cpp "bool WeaponBolt::deliverAimedAreaHit" "void WeaponBolt::finishNow")
string(REPLACE "WeaponBolt::deliverAimedAreaHit" "impact" aimed_impact "${aimed_impact}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/aimed_impact.inc" CONTENT "${aimed_impact}")
set_source_files_properties(test_object_value_codec.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
# Trigger paths: code/controlgui_init.cpp and tests/unit/test_hud_frame.cpp.
mc2_height_slice(hud_frame_bake code/controlgui_init.cpp
    "void ControlGui::bakeFrame()" "void ControlGui::publishHudMask()")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/hud_frame_bake.inc" CONTENT "${hud_frame_bake}")
target_sources(mc2_tests PRIVATE test_hud_frame.cpp)
set_source_files_properties(test_hud_frame.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(objectives_canvas GameOS/gameos/gameos_graphics_params.cpp
    "static bool computeUiCanvas(" "bool __stdcall gos_ComputeUiCanvasBox(")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/objectives_canvas.inc" CONTENT "${objectives_canvas}")
file(READ "${MC2_WORKTREE_ROOT}/GameOS/gameos/gameos_graphics_debug.cpp" debug_keys_source)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/debug_keys.inc" CONTENT "${debug_keys_source}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MC2_WORKTREE_ROOT}/GameOS/gameos/gameos_graphics_debug.cpp")
set_source_files_properties(test_gos_debug_keys.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(camera_screen_xy mclib/camera.h
    "float rhw = 1.0f;" "screen.w = fabs(rhw);")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/camera_screen_xy.inc" CONTENT "${camera_screen_xy}")
set_source_files_properties(test_camera_frustum_harness.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(objectives_batch GameOS/gameos/gameos_graphics_hud.cpp
    "void gosRenderer::endHudPanel(" "static int get_next_break(")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/objectives_batch.inc" CONTENT "${objectives_batch}")
set_source_files_properties(test_objectives_panel.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(camera_world_lights mclib/camera.h
    "long addWorldLight (" "glm::vec3 getScreenRes (")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/camera_world_lights.inc" CONTENT "${camera_world_lights}")
mc2_height_slice(camera_lighting mclib/camera.cpp
    "mc2::lighting::LightingState Camera::lightMembers() const" "void Camera::flatLight(")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/camera_lighting.inc" CONTENT "${camera_lighting}")
mc2_height_slice(camera_save_colors mclib/camera.cpp
    "file->writeIdUChar( \"LightRed\"" "\tif (terrainShadowColorEnabled)")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/camera_save_colors.inc" CONTENT "${camera_save_colors}")
mc2_height_slice(camera_sun_direction mclib/camera_update.cpp
    "glm::vec3 Camera::sunDirectionFor (" "long Camera::update (")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/camera_sun_direction.inc" CONTENT "${camera_sun_direction}")
mc2_height_slice(camera_daylight mclib/camera_daylight.cpp
    "float Camera::setDaylightFraction (" "void Camera::updateLetterboxAndFade (")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/camera_daylight.inc" CONTENT "${camera_daylight}")
mc2_height_slice(camera_tod_init mclib/camera.cpp
    "void Camera::initTimeOfDay(" "mc2::lighting::LightingState Camera::lightMembers() const")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/camera_tod_init.inc" CONTENT "${camera_tod_init}")
mc2_height_slice(camera_clock_save mclib/camera.cpp
    "struct ClockSave {" "\tif (todCurve && mc2_diag::tagRequested(\"TOD\"))")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/camera_clock_save.inc" CONTENT "${camera_clock_save}")
set_source_files_properties(test_lighting_state.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(camera_release_object code/simplecamera.cpp
    "void SimpleCamera::releaseObject()" "SimpleCamera::~SimpleCamera()")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/camera_release_object.inc" CONTENT "${camera_release_object}")
mc2_height_slice(missing_mech_type code/simplecamera.cpp
    "if ( !appearanceType || appearanceType->baseShapeLoadFailed )" "\t// Credit the selected asset")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/missing_mech_type.inc" CONTENT "${missing_mech_type}")
mc2_height_slice(missing_mech_shape code/simplecamera.cpp
    "auto* shape = static_cast<Mech3DAppearance*>(pObject.get())->previewShape();" "\t{\n\t\tconst auto lo")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/missing_mech_shape.inc" CONTENT "${missing_mech_shape}")
mc2_height_slice(missing_vehicle_type code/simplecamera.cpp
    "if (!appearanceType || appearanceType->baseShapeLoadFailed)" "pObject = std::make_unique<GVAppearance>();")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/missing_vehicle_type.inc" CONTENT "${missing_vehicle_type}")
mc2_height_slice(missing_vehicle_shape code/simplecamera.cpp
    "if (previewModelMissing(appearanceType, static_cast<GVAppearance*>(pObject.get())->previewShape()))" "\tsetPosition(position);\n\tZoomTight();")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/missing_vehicle_shape.inc" CONTENT "${missing_vehicle_shape}")
target_sources(mc2_tests PRIVATE test_world_light_tags.cpp ${MC2_WORKTREE_ROOT}/mclib/spotlight_diag.cpp)
set_source_files_properties(test_world_light_tags.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
# Trigger paths: gui/aedit.cpp, code/preview_choice.h, GuiRuntime/PlayerFrontEnd.cpp.
mc2_height_slice(edit_scroll gui/aedit.cpp "void\taEdit::makeCursorVisible()" "int\t\taEdit::findChar(")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/edit_scroll.inc" CONTENT "${edit_scroll}")
mc2_height_slice(import_job GuiRuntime/PlayerFrontEnd.cpp "using ImportLaunchResult =" "} importJob;")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/import_job.inc" CONTENT "${import_job}};")
mc2_height_slice(variant_dialog_instance code/logisticsdialog.cpp
    "LogisticsVariantDialog::LogisticsVariantDialog(" "// The variant name lives in the v2 page edit box")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/variant_dialog_instance.inc" CONTENT "${variant_dialog_instance}")
target_sources(mc2_tests PRIVATE test_movie_skip_gate.cpp)
target_sources(mc2_tests PRIVATE test_logistics_ui.cpp)
# Game UI functions compiled against small stand-ins in the test file named after each group.
# test_logistics_ui.cpp
mc2_height_slice(component_rows code/simplecomponentlistbox.cpp
    "void ComponentListBox::setComponents(" "// end of file ( SimpleComponentListBox.cpp )")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/component_rows.inc" CONTENT "${component_rows}\n")
# test_weapon_events.cpp
mc2_height_slice(control_gui_button code/controlgui.cpp
    "ControlButton*\t\tControlGui::getButton(" "void ControlButton::makeUVs(")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/control_gui_button.inc" CONTENT "${control_gui_button}")
# test_component_rules.cpp
mc2_height_slice(component_form_lookup code/logisticscomponent.cpp
    "    int i = 0;" "	// The author's name:")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/component_form_lookup.inc" CONTENT "${component_form_lookup}")
# The skill keys are data only; extract the production definition for the host test.
file(READ "${MC2_WORKTREE_ROOT}/code/warrior.cpp" skill_source)
string(REGEX MATCH "const char [*]SpecialtySkillsTable[^;]+;" skill_table "${skill_source}")
if(NOT skill_table)
    message(FATAL_ERROR "Specialty skill table boundary changed")
endif()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/specialty_skill_table.inc" CONTENT "${skill_table}\n")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MC2_WORKTREE_ROOT}/code/warrior.cpp")
set_source_files_properties(test_warrior_pilot_codec.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
# test_icon_atlas_harness.cpp
mc2_height_slice(mech_icon_colors code/mechicon.cpp "constexpr DWORD damageColors[4][3]" "}  // namespace")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/mech_icon_colors.inc" CONTENT "${mech_icon_colors}")
# test_world_light_tags.cpp
mc2_height_slice(camera_eye_scope code/simplecamera.cpp "class EyeScope" "}  // namespace")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/camera_eye_scope.inc" CONTENT "${camera_eye_scope}")
set_source_files_properties(test_component_rules.cpp test_icon_atlas_harness.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
set_source_files_properties(test_logistics_ui.cpp "${MC2_WORKTREE_ROOT}/Platform/win32/ImportJobTest.cpp" PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(preview_panel_guard code/simplecamera.cpp
    "void SimpleCamera::drawPreviewToPanel(" "#ifdef MC2_IMGUI\n    const uint64_t tex=")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/preview_panel_guard.inc" CONTENT "${preview_panel_guard}++composites; }")
mc2_height_slice(overlay_static_upload GameOS/gameos/vulkan_terrain_island_overlay.cpp
    "bool ovl_prepare_static(" "bool ovl_init(")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/overlay_static_upload.inc" CONTENT "${overlay_static_upload}")
mc2_height_slice(hud_warm_variants GameOS/gameos/engine_present_vk.cpp
    "struct WarmVariant {" "for (const auto& variant : variants)")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/hud_warm_variants.inc" CONTENT "${hud_warm_variants}")
mc2_height_slice(cursor_reload mclib/userinput.cpp
    "void UserInput::initMouseCursors (" "void UserInput::setMouseScale (")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cursor_reload.inc" CONTENT "${cursor_reload}")
set_source_files_properties(test_cursor_map.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(overlay_road_inputs GameOS/gameos/gos_terrain_indirect_cement.cpp
    "static bool TileIsRoadArt(" "void PopulateRecipeCementWords()")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/overlay_road_inputs.inc" CONTENT "${overlay_road_inputs}")
target_sources(mc2_tests PRIVATE test_overlay_prestage.cpp)
set_source_files_properties(test_overlay_prestage.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
# FloatHelp::getTextStringLength is the last function of its file, so its slice runs to the end.
file(READ "${MC2_WORKTREE_ROOT}/mclib/floathelp.cpp" floathelp_source)
string(FIND "${floathelp_source}" "void FloatHelp::getTextStringLength (" floathelp_first)
string(SUBSTRING "${floathelp_source}" ${floathelp_first} -1 floathelp_text_size)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/floathelp_text_size.inc" CONTENT "${floathelp_text_size}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MC2_WORKTREE_ROOT}/mclib/floathelp.cpp")
target_sources(mc2_tests PRIVATE test_floathelp_text_size.cpp test_dstd_types.cpp)
set_source_files_properties(test_floathelp_text_size.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(light_lists_stage GameOS/gameos/vk_light_lists.h
    "    bool stage(" "    // The frame's one dispatch, split")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/light_lists_stage.inc" CONTENT "${light_lists_stage}")
mc2_height_slice(terrain_light_stage GameOS/gameos/vulkan_terrain_island_run.cpp
    "bool stage_light_pool(" "// Fill one TerrainFrameUBO")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/terrain_light_stage.inc" CONTENT "${terrain_light_stage}")
target_sources(mc2_tests PRIVATE test_light_list_recovery.cpp)
mc2_height_slice(froxel_shaft_cone GameOS/gameos/vulkan_post_fog_native.cpp
    "struct ShaftCone {" "struct FroxelParams {")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/froxel_shaft_cone.inc" CONTENT "${froxel_shaft_cone}")
mc2_height_slice(froxel_tile_mask GameOS/gameos/vulkan_post_fog_native.cpp
    "constexpr int kShaftTilePx" "// The coned pool lights whose reach meets the view")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/froxel_tile_mask.inc" CONTENT "${froxel_tile_mask}")
target_sources(mc2_tests PRIVATE test_froxel_tile_mask.cpp)
set_source_files_properties(test_froxel_tile_mask.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}"
    COMPILE_DEFINITIONS "MC2_FROXEL_SOURCE_ROOT=\"${MC2_WORKTREE_ROOT}\"")
set_source_files_properties(test_light_list_recovery.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
if(TARGET glm::glm)
    mc2_height_slice(height_index mclib/mapdata.cpp
        "float MapData::terrainElevation( long indexY, long indexX )" "void MapData::setTerrain(")
    mc2_height_slice(height_world mclib/mapdata.cpp
        "static void cpu_rgb2hsv(" "void MapData::unselectAll()")
    mc2_height_slice(height_valid mclib/terrain_raycast.cpp
        "bool Terrain::IsValidTerrainPosition (" "bool Terrain::IsEditorSelectTerrainPosition (")
    mc2_height_slice(height_runtime mclib/terrain_runtime.cpp
        "float sampleGameplayHeight(" "int sampleMaterialId(")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/terrain_height_queries.inc"
        CONTENT "${height_index}\n${height_world}")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/terrain_height_valid.inc"
        CONTENT "${height_valid}")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/terrain_height_runtime.inc"
        CONTENT "${height_runtime}")
    mc2_height_slice(angle_query_a mclib/mapdata.cpp
        "float MapData::terrainAngle (" "float MapData::terrainLight (")
    mc2_height_slice(angle_query_b mclib/mapdata.cpp
        "glm::vec3 MapData::terrainNormal (" "//--- CPU-side terrain displacement helpers")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/terrain_angle_queries.inc"
        CONTENT "${angle_query_a}
${angle_query_b}")
    target_sources(mc2_tests PRIVATE test_terrain_angle_cache.cpp)
    set_source_files_properties(test_terrain_angle_cache.cpp PROPERTIES
        INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}"
        COMPILE_OPTIONS "$<$<BOOL:${MSVC}>:/fp:precise>")
    target_sources(mc2_tests PRIVATE test_terrain_height_compat.cpp)
    set_source_files_properties(test_terrain_height_compat.cpp PROPERTIES
        INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}"
        COMPILE_OPTIONS "$<$<BOOL:${MSVC}>:/fp:precise>")
endif()

mc2_height_slice(water_depth_slice mclib/mapdata.cpp
    "long lowElevation = 255;" "float MapData::getTopLeftElevation")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/water_depth_slice.inc" CONTENT "${water_depth_slice}")
target_sources(mc2_tests PRIVATE test_water_depth.cpp)
set_source_files_properties(test_water_depth.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(mc2_tests PRIVATE test_tgl_registry.cpp)
target_sources(mc2_tests PRIVATE test_content_error.cpp ${MC2_WORKTREE_ROOT}/mclib/content_error.cpp)
target_sources(mc2_tests PRIVATE test_mission_scope.cpp)
target_sources(mc2_tests PRIVATE test_content_limit.cpp) # limit(): in range, below, above, message; counts read through FitIniFile::open(buffer, length)

# Repair deployment: use the production slot acquisition and sensor removal,
# with only the engine services replaced by device-free seams.
mc2_height_slice(repair_vehicle_acquire code/objmgr.cpp
    "GroundVehiclePtr GameObjectManager::newVehicle (void)" "void GameObjectManager::setWatchID (")
mc2_height_slice(repair_sensor_remove code/contact.cpp
    "void TeamSensorSystem::removeSensor (SensorSystemPtr sensor)" "void TeamSensorSystem::update (void)")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/repair_vehicle_acquire.inc" CONTENT "${repair_vehicle_acquire}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/repair_sensor_remove.inc" CONTENT "${repair_sensor_remove}")
mc2_height_slice(repair_sensor_pool code/contact.cpp
    "SensorSystemPtr SensorSystemManager::newSensor (void)" "void SensorSystemManager::destroy (void)")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/repair_sensor_pool.inc" CONTENT "${repair_sensor_pool}")
mc2_height_slice(sensor_team_contacts code/contact.cpp
    "long SensorSystem::getTeamContacts (" "//***************************************************************************
// TEAM SENSOR SYSTEM class")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/sensor_team_contacts.inc" CONTENT "${sensor_team_contacts}")
set_source_files_properties(test_contact_transitions.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(mc2_tests PRIVATE test_repair_deploy.cpp)
set_source_files_properties(test_repair_deploy.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(radio_playback code/gamesound.cpp
    "void GameSoundSystem::playNoiseClip (void)" "// End of radio playback")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/radio_playback.inc" CONTENT "${radio_playback}")
mc2_height_slice(radio_admission code/gamesound.cpp
    "bool GameSoundSystem::checkMessage (" "void GameSoundSystem::moveFromQueueToPlaying(void)")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/radio_admission.inc" CONTENT "${radio_admission}")
mc2_height_slice(voiceover_playback mclib/soundsys.cpp
    "bool SoundSystem::isPlayingVoiceOver (void)" "bool SoundSystem::isDigitalMusicPlaying (void)")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/voiceover_playback.inc" CONTENT "${voiceover_playback}")
mc2_height_slice(vehicle_recovery code/logisticsdata_save.cpp
    "void LogisticsData::recoverDeployedVehicle(" "// A pilot already flying a live mech")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/vehicle_recovery.inc" CONTENT "${vehicle_recovery}")
set_source_files_properties(test_file_inifile.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(mc2_tests PRIVATE test_radio_playback.cpp)
set_source_files_properties(test_radio_playback.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
# Mission-load exclusive accounting (standalone header).
target_sources(mc2_tests PRIVATE test_load_scope.cpp)
target_sources(mc2_tests PRIVATE test_tree_texture_bindings.cpp)
mc2_height_slice(gv_get_hit_node mclib/gvactor_geometry.cpp
    "glm::vec3 GVAppearance::getHitNode (void)" "// The tick's entry to the sim half")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/gv_get_hit_node.inc" CONTENT "${gv_get_hit_node}")
target_sources(mc2_tests PRIVATE test_gv_hit_node.cpp)
set_source_files_properties(test_gv_hit_node.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(tree_dynamic_default mclib/bdactor_internal.h
    "template <mc2::gate::Name n>" "inline constexpr float SPINRATE")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/tree_dynamic_default.inc" CONTENT "${tree_dynamic_default}")
mc2_height_slice(tree_recovery_gate mclib/bdactor_render.cpp
    "static const bool s_forceDynamicTrees =" "if (s_forceDynamicTrees)")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/tree_recovery_gate.inc" CONTENT "${tree_recovery_gate}")
target_sources(mc2_tests PRIVATE test_tree_bake_recovery.cpp)
set_source_files_properties(test_tree_bake_recovery.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
# Astra HIGH 12-19: the real source text of each fixed block, compiled against a fake context (test_astra_high_1219.cpp).
mc2_height_slice(astra_mech_desc GameOS/gameos/vulkan_shadow_mech_casters.cpp
    "    const VkBuffer oldInst = instBuf_[parity].get(), oldBone = boneBuf_[parity].get();" "    { ZoneScopedN(\"MechStage.BoneUpload\")")
mc2_height_slice(astra_pool_retire GameOS/gameos/vulkan_terrain_island_run.cpp
    "    // A reload reuses the parked island:" "    if (!s->colorRes || !s->normalRes || !s->depthRes) return;")
mc2_height_slice(astra_tree_lod mclib/bdactor_tree.cpp
    "	if (_wantLOD != activeLOD) {" "		if (!staticReg[activeLOD].registered)\n			needsFullBakeNextFrame = true;")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/astra_mech_desc.inc" CONTENT "${astra_mech_desc}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/astra_pool_retire.inc" CONTENT "${astra_pool_retire}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/astra_tree_lod.inc" CONTENT "${astra_tree_lod}")
set_source_files_properties(test_astra_high_1219.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(hotkey_set code/missiongui_debugkeys.cpp "int MissionInterfaceManager::setHotKey(" "int MissionInterfaceManager::getHotKey(")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/hotkey_set.inc" CONTENT "${hotkey_set}")
set_source_files_properties(test_hotkey_twin.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(mc2_tests PRIVATE test_hotkey_twin.cpp)
mc2_height_slice(terrain_anim_access mclib/appear.h "    mc2::sim::UnitAnimState& unitAnim(" "    auto simulationAnimation()")
mc2_height_slice(terrain_tick mclib/bdactor_update.cpp "    if (!simPresentationPass || !simulationOwned()) {" "        if (simulationOwned() || mc2::overlap::onSimWorker())")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/terrain_anim_access.inc" CONTENT "${terrain_anim_access}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/terrain_tick.inc" CONTENT "${terrain_tick}\n} return TRUE;")
mc2_height_slice(terrain_gesture_status mclib/bdactor.cpp "\t// Check if object destroyed.  If so, no animation!" "\tif (gestureId ==")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/terrain_gesture_status.inc" CONTENT "${terrain_gesture_status}")
set_source_files_properties(test_terrain_dirty_queue.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
# Header-only economy rule helpers (code/economy_rules.h); before the selected-tier snapshot below so `--only` can select it.
# Header-only AI rules (code/warrior_ai_rules.h) and the game's own objective Status() bodies, sliced from code/objective.cpp.
mc2_height_slice(objective_mover_state code/objective.cpp "static bool MoverIsDeadOrDisabled(const MoverPtr pMover)" "static bool MoverIsCaptured(const long pMoverWID")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/objective_mover_state.inc" CONTENT "${objective_mover_state}")
mc2_height_slice(objective_mover_target code/objective.cpp "static bool MoverCanBeObjectiveTarget(const MoverPtr pMover)" "objective_status_type CDestroyAllEnemyUnits::Status()")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/objective_mover_target.inc" CONTENT "${objective_mover_target}")
mc2_height_slice(objective_deadorfled code/objective.cpp "objective_status_type CDeadOrFledAllEnemyUnits::Status()" "objective_status_type CDeadOrFledSpecificEnemyUnit::Status()")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/objective_deadorfled.inc" CONTENT "${objective_deadorfled}")
mc2_height_slice(objective_capnum code/objective.cpp "objective_status_type CCaptureOrDestroyNumberOfEnemyUnits::Status()" "bool CCaptureOrDestroySpecificEnemyUnit::Read")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/objective_capnum.inc" CONTENT "${objective_capnum}")
mc2_height_slice(objective_mover_marks code/mover.h "unsigned char saveMarkBits (void) const {" "// MC2_DIAG_TAGS=CONTACT_VIS")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/objective_mover_marks.inc" CONTENT "${objective_mover_marks}")
target_sources(mc2_tests PRIVATE test_warrior_ai_rules.cpp test_unit_order_desk.cpp test_brain_abl_objective_guards.cpp test_withdraw_rule.cpp test_techbrain_group.cpp test_techbrain_hunt.cpp test_unit_ai_fight.cpp test_techbrain_duel.cpp test_techbrain_allied.cpp)
target_sources(mc2_tests PRIVATE test_techbrain_agent.cpp)
target_sources(mc2_tests PRIVATE test_warrior_ai_rules.cpp test_unit_order_desk.cpp test_brain_abl_objective_guards.cpp test_withdraw_rule.cpp test_techbrain_group.cpp test_techbrain_hunt.cpp test_unit_ai_fight.cpp)
target_sources(mc2_tests PRIVATE test_agent_seat.cpp)
set_source_files_properties(test_brain_abl_objective_guards.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(mc2_tests PRIVATE test_mission_results_gate.cpp test_pilot_camera.cpp test_pilot_drive_core.cpp test_static_footprint.cpp test_lod_pop_census.cpp test_pilot_weapon_groups.cpp test_pilot_targeting.cpp test_economy_rules.cpp test_campaign_economy.cpp test_screen_layer_order.cpp test_techbrain_layer.cpp test_techbrain_style.cpp test_difficulty_estimate.cpp test_attack_goal_rules.cpp test_wasd_layout.cpp test_battle_result.cpp)

# Each GameOS topic header compiled alone: one translation unit per header that includes only it.
file(GLOB mc2_gameos_topic_headers RELATIVE "${MC2_WORKTREE_ROOT}/GameOS/include/gameos" CONFIGURE_DEPENDS "${MC2_WORKTREE_ROOT}/GameOS/include/gameos/*.hpp")
foreach(topic_header ${mc2_gameos_topic_headers})
    string(REPLACE ".hpp" "" topic_name "${topic_header}")
    set(topic_tu "${CMAKE_CURRENT_BINARY_DIR}/generated/gameos_alone_${topic_name}.cpp")
    file(GENERATE OUTPUT "${topic_tu}" CONTENT "#include \"gameos/${topic_header}\"\n")
    target_sources(mc2_tests PRIVATE "${topic_tu}")
endforeach()
target_sources(mc2_tests PRIVATE test_gameos_headers_alone.cpp)
target_sources(mc2_tests PRIVATE test_techbrain_tables.cpp)

# Campaign supply and vehicle salvage seams: verbatim slices of the production decisions (regenerated on source change); the
# test's doubles supply only the logistics inventory.
mc2_height_slice(weapon_supply code/logisticsdata_modify.cpp
    "namespace {\nstd::map<long, long> weaponCounts(" "\n\n\nconst std::string& LogisticsData::getCurrentMission()")
mc2_height_slice(vehicle_salvage code/logisticsdata_mission_end.cpp
    "\tmissionInfo->weaponSupply.bought.clear(); // a completed mission replenishes the purchase allowance"
    "\n\t// Recover surviving pilots and their vehicles for the next mission.")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/weapon_supply.inc" CONTENT "${weapon_supply}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/vehicle_salvage.inc" CONTENT "${vehicle_salvage}")
set_source_files_properties(test_campaign_supply_seam.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(mc2_tests PRIVATE test_campaign_supply_seam.cpp)
# Foot infantry in an old save: kept in the file, never listed, piloted or deployed (verbatim slices; test_foot_infantry_seam.cpp).
mc2_height_slice(foot_hidden code/logisticsdata_inventory.cpp
    "bool LogisticsData::footHidden( const LogisticsVariant* pVar ) const" "\nint LogisticsData::getPurchasableMechs(")
mc2_height_slice(foot_campaign_sells code/logisticsdata_inventory.cpp "bool LogisticsData::campaignSells(" "\nbool LogisticsData::footHidden(")
mc2_height_slice(foot_inventory_view code/logisticsdata_inventory.cpp "\tsnapshot.reserve( inventory.size() );" "\treturn snapshot;")
mc2_height_slice(foot_load_mech code/logisticsdata_load.cpp "\t\tinventory.push_back( std::move(mech) );" "\t\tif ( pilotKey )")
mc2_height_slice(foot_pilot_loop code/logisticsdata_load.cpp "\t\t\telse for ( auto pIter = pilots.begin()" "\n\t\t}\n\n\t\t// it could have had no pilot")
mc2_height_slice(foot_load_report code/logisticsdata_load.cpp
    "\tif ( const auto hidden = std::ranges::count_if( inventory" "\tif ( mc2::inventory_restore::needsNotice( restoreReport ) )")
mc2_height_slice(foot_migration code/logisticsdata_load.cpp
    "\t// A save from before the stockpile held its salvaged vehicles in the inventory" "\n\t// A migrated variant that dropped components")
mc2_height_slice(foot_add_inventory code/logisticsdata_inventory.cpp
    "\t\tpMech->setColors( baseColor, highlight1, highlight2 );\n\t\t// Foot infantry the campaign does not sell" "\t}\n\telse\n\t{\n\t\tgosASSERT(!\"couldn't add the mech")
mc2_height_slice(foot_save_inventory code/logisticsdata_save.cpp "\tint mechCount = 0;" "\n\tif ( !saveExtra( file ) ) return BAD_WRITE_ERR;")
foreach(slice foot_hidden foot_campaign_sells foot_inventory_view foot_load_mech foot_pilot_loop foot_load_report foot_save_inventory foot_migration foot_add_inventory)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${slice}.inc" CONTENT "${${slice}}")
endforeach()
set_source_files_properties(test_foot_infantry_seam.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(mc2_tests PRIVATE test_foot_infantry_seam.cpp)
# A vehicle chassis' foot marks and strip cell read from its object fit (verbatim slice; test_vehicle_marks_seam.cpp).
mc2_height_slice(vehicle_marks code/logisticsvariant_stats.cpp "bool LogisticsChassis::readFoot(" "void LogisticsVehicle::init(")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/vehicle_marks.inc" CONTENT "${vehicle_marks}")
set_source_files_properties(test_vehicle_marks_seam.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(mc2_tests PRIVATE test_vehicle_marks_seam.cpp)

# Refused campaign loads: compile the actual load/preflight/save decisions against
# a catalog and campaign double. Keep the harness usable with origin/main sources
# too: the new name/snapshot helpers are absent there, so their slices are empty.
mc2_height_slice(refused_load code/logisticsdata_load.cpp
    "\tif (auto validated = validateCampaignSave(file); !validated)\n\t\treturn validated;\n\n\t// A save keeps the chassis it owns (a compat-kit mech"
    "\n\tmc2::rules::publish(mc2::rules::readFit(file,")
mc2_height_slice(refused_preflight code/logisticsdata_load.cpp
    "std::expected<void, long> LogisticsData::preflightModCampaignSave(" "std::expected<void, long> LogisticsData::readSavedVariant(\n")
mc2_height_slice(refused_reader code/logisticsdata_load.cpp
    "static bool variantCountInRange(" "std::expected<void, long> LogisticsData::probeSavedVariants(")
mc2_height_slice(refused_save code/logisticsdata_save.cpp
    "\t// A roster the loader refuses (a count past the cap)" "\tfile.writeBlock( \"Version\" );")
mc2_height_slice(refused_rules code/mechbayscreen_update.cpp
    "\t\t\t\t\tbool written =" "\n\t\t\t\t}\n\t\t\t}\n\t\t}\n\t\treturn;")
mc2_height_slice(refused_validate code/logisticsdata_load.cpp
    "\t// An oversized roster count is refused here, before any caller" "std::expected<void, long> LogisticsData::load( FitIniFile& file )")
file(READ "${MC2_WORKTREE_ROOT}/code/logisticsdata_load.cpp" refused_source)
set(refused_names "")
if(refused_source MATCHES "static std::expected<std::vector<std::string>, long> savedChassisNames")
    mc2_height_slice(refused_names code/logisticsdata_load.cpp
        "static std::expected<std::vector<std::string>, long> savedChassisNames(" "static bool savedPurchaseAll(")
endif()
file(READ "${MC2_WORKTREE_ROOT}/code/package_chassis_registry.cpp" refused_registry_source)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MC2_WORKTREE_ROOT}/code/package_chassis_registry.cpp")
set(refused_registry "")
if(refused_registry_source MATCHES "PackageChassisRegistrySnapshot packageChassisSnapshotRegistry")
    mc2_height_slice(refused_registry code/package_chassis_registry.cpp
        "PackageChassisRegistrySnapshot packageChassisSnapshotRegistry()" "const std::vector<mc2pkg::PackageChassis>& packageChassisAll()")
endif()
file(READ "${MC2_WORKTREE_ROOT}/code/equipment_registry_engine.cpp" refused_equipment_source)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MC2_WORKTREE_ROOT}/code/equipment_registry_engine.cpp")
set(refused_equipment "")
if(refused_equipment_source MATCHES "EquipmentAddFillSnapshot equipmentSnapshotAddFill")
    mc2_height_slice(refused_equipment code/equipment_registry_engine.cpp
        "EquipmentAddFillSnapshot equipmentSnapshotAddFill()" "const EquipmentRegistry& getEquipmentRegistry()")
endif()
foreach(part load preflight reader save rules validate names registry equipment)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/refused_${part}.inc" CONTENT "${refused_${part}}")
endforeach()
set_source_files_properties(test_inventory_restore.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")

# Campaign guards: LogisticsMissionInfo init rejection and null-groups accessors (the class TUs, game-free).
target_sources(mc2_tests PRIVATE
    test_dropweight_save.cpp
    test_campaign_state_line.cpp
    test_campaign_load_state.cpp  # Astra HIGH 12-19 #63 #64 #65 #147 #47 #48: campaign load restores selection, balance, completions, awards
    test_logistics_mission_info_guards.cpp
    test_game_rules.cpp
    ${MC2_WORKTREE_ROOT}/code/logisticsmissioninfo.cpp
    ${MC2_WORKTREE_ROOT}/code/logisticsmissioninfo_progress.cpp
    ${MC2_WORKTREE_ROOT}/code/logisticsmissioninfo_query.cpp
)

mc2_height_slice(review_save code/saveload_load.cpp
    "\tLogisticsData::instance->publishRules(); // first point" "\n\tlogisticsFile.close();")
mc2_height_slice(review_launch code/mission_init.cpp
    "\tif (loadType == MISSION_LOAD_SP_QUICKSTART" "\tf.missionFileView =")
mc2_height_slice(review_beacon GameOS/gameos/gos_terrain_lighting.cpp
    "void gos_terrain_lighting::QueueBeaconLight" "// Step 7")
mc2_height_slice(review_decide code/brain_execution_policy.cpp
    "void decide(" "}  // namespace mc2::brainpolicy")
mc2_height_slice(review_campaign code/logisticsdata.h
    "\tbool                hasCampaignRules()" "\tvoid\t\t\t\tsetRules(")
foreach(part save launch beacon decide campaign)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/review_${part}.inc" CONTENT "${review_${part}}")
endforeach()
target_sources(mc2_tests PRIVATE test_review_rules.cpp)
set_source_files_properties(test_review_rules.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
mc2_height_slice(target_team code/ablmc2_misc.cpp "void execIsTeamTargeting (void)" "void execIsTeamCapturing (void)")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/target_team.inc" CONTENT "${target_team}")
mc2_height_slice(target_calc code/warrior_target.cpp "int32_t TargetPriorityList::calcAction (" "void MechWarrior::updateAttackerStatus (")
mc2_height_slice(target_repair code/ablmc2_misc.cpp "void execGetFixed (void)" "void execGetRepairState (void)")
mc2_height_slice(target_team_query code/team.cpp "bool Team::isTargeting (" "bool Team::isCapturing (")
mc2_height_slice(target_priority_types code/warrior_types.h "inline constexpr int MAX_TARGET_PRIORITIES" "enum OrderStateType")
mc2_height_slice(target_priority_record code/warrior.h "struct _TargetPriority {" "class TargetPriorityList {")
mc2_height_slice(target_contact_types code/dcontact.h "enum ContactCriteria {" "class ContactInfo;")
mc2_height_slice(target_team_limit mclib/dstd.h "inline constexpr int MAX_TEAMS" "inline constexpr int NO_ERR")
mc2_height_slice(target_order_types code/tacordr.h "enum class TacticalOrderCode" "struct LocationNode {")
mc2_height_slice(target_combat_order code/tacordr.cpp "bool TacticalOrder::isCombatOrder (void)" "bool TacticalOrder::isMoveOrder (void)")
mc2_height_slice(target_priority_codec code/warrior_pilot_codec.h "    void field(TargetPriority& v)" "    void field(WayPath& v)")
foreach(slice IN ITEMS target_calc target_repair target_team_query target_priority_types target_priority_record target_contact_types target_team_limit target_order_types target_combat_order target_priority_codec)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${slice}.inc" CONTENT "${${slice}}")
endforeach()
target_sources(mc2_tests PRIVATE test_target_priority_rules.cpp)
set_source_files_properties(test_target_priority_rules.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")

target_sources(mc2_tests PRIVATE test_ground_last.cpp)

# 1987: the real TechScript reader (messages, strictness, block reader, variantOf) without the order code around it.
mc2_height_slice(techscript_find code/brain_special_dispatch.cpp "static bool s_brainAliasGate()" "static bool s_dispatchCallGate()")
mc2_height_slice(techscript_messages code/brain_special_dispatch.cpp "static std::vector<std::string>& techScriptMessageList()" "// Run-time unknown word")
mc2_height_slice(techscript_aliases code/brain_special_dispatch.cpp "struct AliasEntry {" "// Re-seed the registry")
mc2_height_slice(techscript_resolve code/brain_special_dispatch.cpp "// resolveVerbAliasToken — first-token" "// bodyHasPowerdown\n")
mc2_height_slice(techscript_words code/brain_special_dispatch.cpp "static const char* const kRecognizedVerbs[]" "static bool isRecognizedVerb(")
mc2_height_slice(techscript_reader code/brain_special_dispatch.cpp "// THE READER." "// BRAINSPECIAL-FLOW-WAIT-1 helpers.")
mc2_height_slice(techscript_callkey code/brain_special_dispatch.cpp "static bool parseCallVerbKey(" "bool ModOwnerHasCapability(std::string_view dataPath")
mc2_height_slice(techscript_scan code/brain_special_dispatch.cpp "static const int kMaxLineLen" "// Legacy FitIniFile-based loader.")
mc2_height_slice(techscript_variants code/brain_special_dispatch.cpp "static bool s_brainVariantOfGate()" "// Append non-colliding global")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/techscript_scan.inc"
    CONTENT "${techscript_find}\n${techscript_messages}\n${techscript_aliases}\n${techscript_words}\n${techscript_resolve}\n${techscript_callkey}\n${techscript_reader}\n${techscript_scan}\n${techscript_variants}")
target_sources(mc2_tests PRIVATE test_techscript_scan.cpp)
set_source_files_properties(test_techscript_scan.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")

# 2237: the manifest rows against the real dispatcher (linked only in a selected build: see the block at mc2_tests_selected).
target_sources(mc2_tests PRIVATE test_brain_dispatch_rows.cpp brain_dispatch_stubs.cpp)

# Every test file is named above the next block: one below it cannot be built alone (--only).
target_sources(mc2_tests PRIVATE test_veg_population_cache.cpp)


target_sources(mc2_tests PRIVATE test_hard_field.cpp)

target_sources(mc2_tests PRIVATE test_brain_value_count.cpp)

# PERF-54: exercise the production pure predicate and depth recipe overrides offline.
mc2_height_slice(terrain_prepass_predicate GameOS/gameos/vulkan_terrain_island_internal.h
    "constexpr bool terrainPrepassActive(" "struct TerrainPipelineRecipe {")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/terrain_prepass_predicate.inc" CONTENT "${terrain_prepass_predicate}")
mc2_height_slice(cliff_pipelines GameOS/gameos/vulkan_terrain_island_internal.h
    "struct CliffPipelines {" "// The island state.")
mc2_height_slice(cliff_recipes GameOS/gameos/vulkan_terrain_island_island.cpp
    "static void cliffPipelines(" "bool terrain_use_slang(")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cliff_recipes.inc" CONTENT "${cliff_pipelines}${cliff_recipes}")
mc2_height_slice(terrain_depth_overrides GameOS/gameos/vulkan_terrain_island_island.cpp
    "    if (r.depthOnly) {" "    unsigned n = 0;")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/terrain_depth_overrides.inc" CONTENT "${terrain_depth_overrides}")
target_sources(mc2_tests PRIVATE test_terrain_depth_prepass.cpp)
set_source_files_properties(test_terrain_depth_prepass.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
set_source_files_properties(test_terrain_skirt_edges.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")

# Keep all production objects in the full tier; scoped links extract only needed
# objects from the same archive. Stubs (including allocation overrides) are
# object-linked so the CRT cannot silently replace the allocation probe.
get_target_property(mc2_unit_sources mc2_tests SOURCES)
add_library(mc2_unit_compile INTERFACE)
foreach(prop INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS COMPILE_FEATURES)
    get_target_property(value mc2_tests ${prop})
    if(value)
        set_property(TARGET mc2_unit_compile PROPERTY INTERFACE_${prop} "${value}")
    endif()
endforeach()
get_target_property(mc2_unit_libraries mc2_tests LINK_LIBRARIES)
add_library(mc2_unit_config INTERFACE)
target_link_libraries(mc2_unit_config INTERFACE mc2_unit_compile ${mc2_unit_libraries})
set(mc2_unit_cases)
set(mc2_unit_support_sources)
set(mc2_unit_stub_sources test_main.cpp heap_shim.cpp abl_exec_shim.cpp alloc_probe_new.cpp session_stubs.cpp shape_stubs.cpp)
foreach(source IN LISTS mc2_unit_sources)
    if(source IN_LIST mc2_unit_stub_sources)
        continue()
    endif()
    get_filename_component(name "${source}" NAME)
    if(name MATCHES "^test_.*[.]cpp$")
        list(APPEND mc2_unit_cases "${source}")
    else()
        list(APPEND mc2_unit_support_sources "${source}")
    endif()
endforeach()
add_library(mc2_unit_stubs OBJECT ${mc2_unit_stub_sources})
add_library(mc2_unit_support OBJECT ${mc2_unit_support_sources})
add_dependencies(mc2_unit_support mc2_unit_sim_identity)
foreach(target mc2_unit_stubs mc2_unit_support)
    target_link_libraries(${target} PRIVATE mc2_unit_config)
endforeach()
set_source_files_properties(session_stubs.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${MC2_WORKTREE_ROOT}/gui;${MC2_WORKTREE_ROOT}/netlib;${MC2_WORKTREE_ROOT}/3rdparty/tracy")
add_library(mc2_unit_archive STATIC $<TARGET_OBJECTS:mc2_unit_support>)
target_link_libraries(mc2_unit_archive PUBLIC mc2_unit_config)
set_property(TARGET mc2_tests PROPERTY SOURCES "${mc2_unit_cases}")
target_link_libraries(mc2_tests PRIVATE mc2_unit_stubs mc2_unit_support)

# The offline career check: one program over the same archive of engine objects, without the doctest main.
add_executable(mc2_career_check EXCLUDE_FROM_ALL ${MC2_WORKTREE_ROOT}/code/career_catalog_check.cpp
    heap_shim.cpp abl_exec_shim.cpp alloc_probe_new.cpp shape_stubs.cpp)
target_link_libraries(mc2_career_check PRIVATE mc2_unit_archive)

# Selected header-only cases need doctest but no engine objects or stubs.
if(MC2_UNIT_STANDALONE)
    add_library(mc2_unit_main OBJECT EXCLUDE_FROM_ALL test_main.cpp)
    target_link_libraries(mc2_unit_main PUBLIC mc2_unit_compile)
    foreach(source IN LISTS MC2_UNIT_STANDALONE)
        if(NOT source IN_LIST mc2_unit_cases)
            message(FATAL_ERROR "Standalone unit source is absent from the full tier: ${source}")
        endif()
        get_filename_component(stem "${source}" NAME_WE)
        add_executable(mc2_${stem} EXCLUDE_FROM_ALL ${source})
        target_link_libraries(mc2_${stem} PRIVATE mc2_unit_main)
        if(stem STREQUAL "test_vk_rt_scene")   # the Vulkan-free half of the RT scene it tests
            target_sources(mc2_${stem} PRIVATE ${MC2_WORKTREE_ROOT}/GameOS/gameos/vk_rt_scene_math.cpp)
        endif()
    endforeach()
endif()

set(MC2_UNIT_ONLY_SOURCES "" CACHE STRING "Unit test sources for mc2_tests_selected")
if(MC2_UNIT_ONLY_SOURCES)
    foreach(source IN LISTS MC2_UNIT_ONLY_SOURCES)
        if(NOT source IN_LIST mc2_unit_cases)
            message(FATAL_ERROR "Selected unit source is absent from the full tier: ${source}")
        endif()
    endforeach()
    if("test_dropweight_save.cpp" IN_LIST MC2_UNIT_ONLY_SOURCES OR "test_game_rules.cpp" IN_LIST MC2_UNIT_ONLY_SOURCES OR "test_playmovie_deferral.cpp" IN_LIST MC2_UNIT_ONLY_SOURCES OR "test_logistics_mission_info_guards.cpp" IN_LIST MC2_UNIT_ONLY_SOURCES OR "test_campaign_load_state.cpp" IN_LIST MC2_UNIT_ONLY_SOURCES OR "test_review_rules.cpp" IN_LIST MC2_UNIT_ONLY_SOURCES OR "test_old_saves.cpp" IN_LIST MC2_UNIT_ONLY_SOURCES)
        # Campaign persistence uses the same engine stubs as these neighboring cases;
        # test_preferences.cpp defines gos_UnattendedRunRequested, which the archive's prefs_io needs.
        list(APPEND MC2_UNIT_ONLY_SOURCES test_logistics_mission_info_guards.cpp test_preferences.cpp test_resource_strings.cpp test_playmovie_deferral.cpp test_tick_commit.cpp)
        list(REMOVE_DUPLICATES MC2_UNIT_ONLY_SOURCES)
    endif()
    if("test_save_other_systems.cpp" IN_LIST MC2_UNIT_ONLY_SOURCES OR "test_old_saves.cpp" IN_LIST MC2_UNIT_ONLY_SOURCES)
        list(APPEND MC2_UNIT_ONLY_SOURCES test_object_value_codec.cpp)   # it holds the mover init stubs the record codecs link against
    endif()
    if("test_object_value_codec.cpp" IN_LIST MC2_UNIT_ONLY_SOURCES)
        # The codec archive pulls tick_commit; its device-free texture seam lives here.
        list(APPEND MC2_UNIT_ONLY_SOURCES test_tick_commit.cpp)
        list(REMOVE_DUPLICATES MC2_UNIT_ONLY_SOURCES)
    endif()
    add_executable(mc2_tests_selected ${MC2_UNIT_ONLY_SOURCES})
    if("test_brain_dispatch_rows.cpp" IN_LIST MC2_UNIT_ONLY_SOURCES)
        # The real dispatcher beside recorders of the game's order functions; the full program holds other definitions of the same symbols.
        target_sources(mc2_tests_selected PRIVATE brain_dispatch_stubs.cpp
            ${MC2_WORKTREE_ROOT}/code/brain_special_dispatch.cpp ${MC2_WORKTREE_ROOT}/code/brain_special_apply.cpp
            ${MC2_WORKTREE_ROOT}/code/brain_special_fsm_scan.cpp ${MC2_WORKTREE_ROOT}/code/brain_special_vars.cpp
            ${MC2_WORKTREE_ROOT}/code/brain_symbol_resolve.cpp ${MC2_WORKTREE_ROOT}/code/fitblockwriter.cpp
            ${MC2_WORKTREE_ROOT}/code/techscript_mission.cpp)
        set_source_files_properties(test_brain_dispatch_rows.cpp brain_dispatch_stubs.cpp PROPERTIES COMPILE_DEFINITIONS MC2_BRAIN_ROWS)
    endif()
    target_link_libraries(mc2_tests_selected PRIVATE mc2_unit_stubs mc2_unit_archive)
    if("test_vfx_frozen_driver.cpp" IN_LIST MC2_UNIT_ONLY_SOURCES)
        add_dependencies(mc2_tests_selected vfx_lifecycle_tests vfx_combat_trace_tests)
    endif()
    get_target_property(mc2_unit_link_options mc2_tests LINK_OPTIONS)
    if(mc2_unit_link_options)
        target_link_options(mc2_tests_selected PRIVATE ${mc2_unit_link_options})
    endif()
    if(WIN32)
        add_custom_command(TARGET mc2_tests_selected POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:SDL3::SDL3>" "$<TARGET_FILE:SDL3_mixer::SDL3_mixer>"
                "$<TARGET_FILE_DIR:mc2_tests_selected>")
    endif()
    mc2_asan_runtime(mc2_tests_selected)
endif()

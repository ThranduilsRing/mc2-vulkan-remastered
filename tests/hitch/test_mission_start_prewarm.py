"""Mission-start hitch guard: pipelines the first drawn frames used to compile must be built by the load prewarm.

Frame 2-5 after mission start used to create rt_terrain_sun_bake.comp, water_fft.comp, water_wave_packets.comp, light_lists.comp
(and, at the first smoke or weapon fire, the plain vfx_particle graphics pipelines) inside the draw phase. Each was moved into a
prewarm entry point; this contract fails if one of those entry points stops building its pipeline, or the prewarm call is dropped.
"""
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[2] / "GameOS" / "gameos"


def src(name: str) -> str:
    return (ROOT / name).read_text(encoding="utf-8", errors="replace")


def body(text: str, signature: str) -> str:
    """Text from the function signature to the next top-level closing brace."""
    start = text.index(signature)
    end = text.index("\n}\n", start)
    return text[start:end]


def test_terrain_prewarm_builds_sun_bake_and_light_lists():
    fn = body(src("vulkan_terrain_island_run.cpp"), 'extern "C" int mc2_vk_terrain_island_prewarm')
    assert "prewarmTerrainSun()" in fn
    assert "lightLists.prewarm(" in fn


def test_sun_bake_prewarm_creates_pipeline_and_every_slot_set():
    text = src("vk_rt_scene.cpp")
    helper = body(text, "static bool ensureSunBakeSlot(")
    assert "rt_terrain_sun_bake.comp.spv" in helper and "slot.set.create(" in helper
    warm = body(text, "bool prewarmTerrainSun()")
    assert re.search(r"for \(auto& slot : bake\.slots\)", warm) and "ensureSunBakeSlot" in warm
    # The draw path shares the helper, so the prewarmed objects are the ones it finds.
    assert "ensureSunBakeSlot(*ctx, bake, slot)" in body(text, "void bakeTerrainSun(")


def test_water_prewarm_builds_fft_and_wave_packets():
    fn = body(src("vulkan_water_island_run.cpp"), 'extern "C" int mc2_vk_water_island_prewarm')
    assert "ensure_shore_fft(s)" in fn
    assert "prepare_wave_packets(" in fn
    assert "ensure_wave_field(" in fn and "water_wave_field.comp.spv" in src("vulkan_water_wave_field.cpp")
    assert "ensure_shore_fft(s)" in body(src("vulkan_water_island_images.cpp"), "bool prepare_shore_fft(")


def test_light_lists_prewarm_matches_stage_pipeline():
    text = src("vk_light_lists.h")
    assert text.count("shaders/vulkan/light_lists.comp.spv") == 2   # stage() and prewarm() build the same pipeline
    assert "bool prewarm(VulkanContext& ctx)" in text


def test_vfx_plain_pipes_built_at_load_on_every_device():
    text = src("vulkan_vfx_island.cpp")
    assert "if (!s->indexed && !ensure_plain_pipes(s))" not in text
    assert re.search(r"if \(!ensure_plain_pipes\(s\)\)", text)


def test_record_command_buffer_warm_covers_every_recording_worker():
    """Each recording worker owns a lane whose first vkBeginCommandBuffer is a 5-9 ms driver allocation: the load warm must run on them all."""
    text = src("vulkan_context.cpp")
    fn = body(text, "void VulkanContext::warmRecordCommandBuffers()")
    assert "recordExecutor_.run(" in fn and "recordExecutor_.threads()" in fn
    assert "warmLane()" in fn
    assert "[] { return mc2::jobs::workerCount() + 1; }" in src("gameosmain.cpp")


def test_rt_scene_builds_blas_for_every_tree_lod_at_load():
    """A tree LOD switch must republish only the TLAS: the LOD leaves' types get their BLAS in the load-time build."""
    scene = src("vk_rt_scene.cpp")
    assert "getRtPropWarmInstances(warm)" in scene
    assert scene.count("for (const auto* list : {&inst, &warm})") == 2   # sway padding and the types-to-build list
    reg = src("gos_static_prop_registry.cpp")
    fn = body(reg, "void getRtPropWarmInstances(")
    assert "GpuStaticPropPopulation::Tree" in fn and "rng.noShadow" in fn


def test_composite_command_buffers_are_begun_once_at_creation():
    """The composite cbuf's first vkBeginCommandBuffer cost ~7 ms inside the first mission frame (comp.begin): create-time warm."""
    text = src("engine_present_vk.cpp")
    start = text.index("vkAllocateCommandBuffers(composite) failed")
    window = text[start:start + 900]
    assert "vkBeginCommandBuffer(s.compositeCbufs[i]" in window and "vkResetCommandPool(s.dev, s.compositeCmdPool[i]" in window


def test_mission_start_frames_are_rendered_behind_the_loading_screen_with_the_sim_paused():
    """Warm-up frames: armed at mission_ready, loading draw painted over them, no logic pass, never counted as player frames."""
    main = src("gameosmain.cpp")
    assert "mc2::warmup::arm(g_loadingDraw" in main
    assert main.count("mc2::warmup::g_overlay()") == 1
    assert "!SmokeMode::state().headless" in body(main, 'extern "C" void mission_phase_report')   # determinism harness never warms
    frame = src("gameosmain_frame.cpp")
    assert frame.index("if (mc2::warmup::warming()) { graphics::pump_window_events(); return; }") < frame.index("Environment.DoGameLogic()")
    assert "mc2::warmup::warming() && s_loadFrameSeen" in src("gos_smoke.cpp")
    hdr = src("mission_warmup.h")
    assert "kMinFrames = 5" in hdr and "kMaxFrames = 12" in hdr and "kMaxSeconds = 1.5" in hdr and "2.0 * g_minMs" in hdr
    assert "g_frames >= kMinFrames" in hdr   # every frame-in-flight slot has drawn the real view before the done test can pass
    assert "g_savedFrameCounter" not in hdr   # the frame counter is never rewound: GPU handle retirement reads it
    assert 'mission_phase_mark("mission_destroy");' in src("../../code/mission.cpp") and "mc2::warmup::reset();" in main
    assert "if (mc2::warmup::warming()) return;" in src("sim_overlap.cpp")


def test_warmup_frames_draw_the_real_start_view():
    """With no tick run (turn 0) the extract and the camera draw skipped every object, so the warm frames cost ~1 ms against 5-8 ms real ones."""
    rv = src("../../code/render_view.cpp")
    assert "turn > 1 || mc2::warmup::drawsWorld()" in rv   # drawsWorld persists after Done: no unrendered frames before the first real turn
    assert "turn > 1 || mc2::warmup::drawsWorld()" in src("../../code/gamecam.cpp")
    # A warm frame neither fills the beam light pool nor drains the impact queue.
    assert rv.index("if (turn > 1 && !mc2::warmup::warming()) {") < rv.index("appendFrameLights()") < rv.index("impact_presentation::extract()")


def test_dirty_bake_height_copies_exist_for_every_slot_at_load():
    """The third slot's first height-grid copy was made in the third mission frame and cost 80-100 ms: ensureIncremental makes all of them."""
    text = src("vulkan_shadow_bake.cpp")
    fn = body(text, "bool ShadowBake::ensureIncremental()")
    assert "for (uint32_t par = 0; par < mc2vk::kMaxFramesInFlight; ++par)" in fn and "uploadIncHeights(par)" in fn


def test_a_spare_host_memory_block_is_made_and_mapped_behind_the_loading_screen():
    """A new 256 MB host-visible block (alloc + first map, 50-90 ms) was made by the first small buffer after the old blocks filled."""
    fn = body(src("vulkan_context.cpp"), "void VulkanContext::reserveSpareHostBlock()")
    assert "VMA_ALLOCATION_CREATE_MAPPED_BIT" in fn and "spareHostPin_[i].create(" in fn
    assert "reserveSpareHostBlock()" in body(src("gameosmain.cpp"), 'extern "C" void mission_phase_report')


def test_the_spare_block_pins_are_budget_checked_and_released_with_the_mission():
    fn = body(src("vulkan_context.cpp"), "void VulkanContext::reserveSpareHostBlock()")
    assert "vmaGetHeapBudgets" in fn and "vmaFindMemoryTypeIndexForBufferInfo" in fn and "6 * kBytes" in fn
    assert "void VulkanContext::releaseSpareHostBlock()" in src("vulkan_context.cpp")


def test_the_shadow_bake_start_hold_is_per_map():
    assert "startHold_ = startHeldOnce_ = false;" in body(src("vulkan_shadow_bake.cpp"), "void ShadowBake::invalidate()")


def test_rt_prop_build_gives_up_warm_types_before_refusing():
    """Both refusal points (headroom estimate, an allocation the estimate missed) drop the warm types and retry once before refusing."""
    scene = src("vk_rt_scene.cpp")
    assert "if (!s.warmSkip && !s.warmDone) GpuStaticPropRegistry::getRtPropWarmInstances(warm);" in scene
    fn = body(scene, "static void updatePropsNow(")
    assert fn.index("auto retryWithoutWarm") < fn.index('refuse("headroom");') < fn.index('refuse("build");')
    assert fn.count("if (retryWithoutWarm()) return;") == 2
    # The retry runs before the refusal at both points, so a refused build is only the second failure.
    assert fn.index("if (retryWithoutWarm()) return;") < fn.index('refuse("headroom");')
    assert fn.rindex("if (retryWithoutWarm()) return;") < fn.index('refuse("build");')
    # The retry must see the live types the first pass cleared, and must not run nested inside the first pass's rt.rows span.
    assert "s.liveTypesWanted = liveWanted;" in fn and "const std::vector<uint32_t> liveWanted = s.liveTypesWanted;" in fn
    head = fn[fn.index("if (need > mc2vk::infra::headroom()) {"):]
    assert head.index("hsRows.end();") < head.index("retryWithoutWarm()")
    assert "s.warmSkip = s.warmDone = false;" in body(scene, "void invalidateProps()")
    # The retry is bounded (it sets the skip flag before it recurses), runs only when the warm list added a type, and runs at both failure points.
    retry = fn[fn.index("auto retryWithoutWarm"):fn.index("if (need > mc2vk::infra::headroom()) {")]
    assert retry.index("if (s.warmSkip || !warmAdded) return false;") < retry.index("s.warmSkip = true;") < retry.index("updatePropsNow(propVbo);")
    assert "warmAdded |= list == &warm;" in fn
    assert fn.index("hsRows.end();") < fn.index("if (retryWithoutWarm()) return;")
    # A new map's VBO resets the per-map flags with everything else built from the old VBO.
    assert "invalidateProps();" in fn[:fn.index("getRtPropGeneration()")]


def test_rt_warm_types_are_collected_once_per_map():
    """A tree LOD switch rebuilds the prop snapshot on the main thread: it must not copy every inactive LOD leaf again once their BLASes exist."""
    fn = body(src("vk_rt_scene.cpp"), "static void updatePropsNow(")
    assert "if (!warm.empty()) s.warmDone = true;" in fn
    assert fn.index("if (!warm.empty()) s.warmDone = true;") > fn.index("s.propGen = gen;")   # only after the build published


def test_dirty_bake_height_upload_keeps_the_old_copy_on_failure():
    fn = body(src("vulkan_shadow_bake.cpp"), "bool ShadowBake::uploadIncHeights(")
    assert "OwnedBuffer fresh;" in fn and "makeGpuReadBuffer(fresh," in fn
    fresh = fn[fn.index("OwnedBuffer fresh;"):]   # the first-use / size-change path; an equal-size change rewrites the copy in place (PERF-03.3 S2)
    assert fresh.index("return false;") < fresh.index("incHeights_[par] = std::move(fresh);") < fresh.index("incHeightsGen_[par] = heightsGen_;")
    inplace = fn[:fn.index("OwnedBuffer fresh;")]
    assert "incHeightsBytes_[par] == bytes" in inplace and inplace.index("if (!incHeights_[par].upload(") < inplace.index("incHeightsGen_[par] = heightsGen_;")   # the generation advances only after the write
    assert "makeGpuReadBuffer(incHeights_[par]" not in fn   # never reset the live copy before the new one exists


def test_a_minimized_window_does_not_satisfy_the_warm_up_floor():
    hdr = src("mission_warmup.h")
    fn = body(hdr, "inline bool frameDone(")
    assert "bool drew = true" in fn and fn.index("if (g_skipLoadFrame)") < fn.index("if (!drew)") < fn.index("++g_frames;")   # the load frame is consumed first, minimized or not
    assert "return elapsedSeconds >= kMaxSeconds;" in fn[fn.index("if (!drew)"):fn.index("++g_frames;")]
    assert "mc2::warmup::g_frames ? mc2::warmup::g_minMs : 0.0" in src("gameosmain.cpp")   # a minimized timeout reports no best frame, not the 1e30 sentinel
    assert "SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN" in src("gameosmain.cpp") and "frameDone(dt, wallMs / 1000.0, drew)" in src("gameosmain.cpp")


def test_the_last_warm_frame_is_sampled_as_a_warm_frame_and_first60_is_per_process():
    """samplePerf runs in frameSwapWindow, before the end-of-frame warm-up verdict flips the state: the final warm frame never reaches the player window.
    markMissionReady fires once per process, so s_loadFrameSeen (also once) and the FIRST60 window describe the first mission only, by design."""
    main = src("gameosmain.cpp")
    assert main.index("frameSwapWindow(win);") < main.index("mc2::warmup::frameDone(")
    assert "SmokeMode::samplePerf(ms);" in body(src("gameosmain_frame.cpp"), "void frameSwapWindow(")
    smoke = src("gos_smoke.cpp")
    assert "void markMissionReady() {\n    if (!g_missionReadyT) {" in smoke
    assert smoke.count("uint64_t g_missionReadyT = 0;") == 1 and smoke.count("g_missionReadyT = ") == 2   # the initializer and the one set

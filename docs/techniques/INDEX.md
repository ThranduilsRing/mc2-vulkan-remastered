<!-- doc-status: current | reviewed:2027-01-01 -->
# GPU pass index

One row per distinct name the GPU profiler can print, read from the code of origin/main 61ef55b30d. `~` in the shader column: a stem named in the recording file, not split per pass. NOT CHECKED: not read. Shaders are `shaders/vulkan/<stem>.slang` (the one GLSL file keeps its own name). Pages: [terrain](terrain.md), [post](post.md), [water](water.md), [props](props.md), [shadows](shadows.md), [vegetation](vegetation.md), [mechs](mechs.md), [vfx](vfx.md), [other](other.md). Table check: [PASS-TABLE-DRIFT.md](PASS-TABLE-DRIFT.md).

Scope is declared at GameOS/gameos/vk_gpu_profile.h:57 and the macros at :81-83. Command that lists the call sites again (names behind `? :` and name arrays are expanded by hand, see the end):

```
rg -n "MC2_VK_GPU_SCOPE(_TRIS)?\(|gpuprof::Scope\s+\w+\(" -g '*.cpp' -g '*.h' -g '*.inl' GameOS Platform
```

| pass name | group | recorded at (file:line) | shader files | switch |
|---|---|---|---|---|
| VKIsl.SceneClear | terrain | GameOS/gameos/vulkan_terrain_island_run.cpp:1858 | NOT CHECKED | NOT CHECKED |
| VKIsl.Terrain.CullCompute | terrain | GameOS/gameos/vk_native_producers.cpp:378 | ~terrain_lighting.comp, ~water_cull_pack.comp, ~water_draw_args.comp | NOT CHECKED |
| VKIsl.LightLists | terrain | GameOS/gameos/vulkan_terrain_island_run.cpp:821; GameOS/gameos/vulkan_terrain_island_overlay.cpp:519 | ~terrain_lighting.comp | MC2_LIGHT_GRID read at GameOS/gameos/vulkan_terrain_island_run.cpp:379 (effect NOT CHECKED) |
| VKIsl.Terrain.CacheBake | terrain | GameOS/gameos/vulkan_terrain_cache.cpp:401 | terrain_cache_bake.vert.slang | MC2_TERRAIN_CACHE mode, GameOS/gameos/vulkan_terrain_cache.cpp:67 |
| VKIsl.Terrain.DepthPrepass | terrain | GameOS/gameos/vulkan_terrain_island_run.cpp:865 | NOT CHECKED | MC2_TERRAIN_DEPTH_PREPASS, comment at GameOS/gameos/vulkan_terrain_island_run.cpp:732 (default NOT CHECKED) |
| VKIsl.Terrain | terrain | GameOS/gameos/vulkan_terrain_island_run.cpp:837 | NOT CHECKED | MC2_GROUND_LAST 0/1/2 moves the colour to Terrain.Late, GameOS/gameos/vulkan_terrain_island_run.cpp:1733 |
| VKIsl.Terrain.Refl | terrain | GameOS/gameos/vulkan_terrain_island_run.cpp:837 | NOT CHECKED | same site as VKIsl.Terrain, p.embedded (reflection view) |
| VKIsl.Terrain.Patches | terrain | GameOS/gameos/vulkan_terrain_island_run.cpp:790 | NOT CHECKED | NOT CHECKED |
| VKIsl.Terrain.Refl.Patches | terrain | GameOS/gameos/vulkan_terrain_island_run.cpp:790 | NOT CHECKED | same site as Terrain.Patches, p.embedded |
| VKIsl.Terrain.Skirts | terrain | GameOS/gameos/vulkan_terrain_island_run.cpp:794 | NOT CHECKED | NOT CHECKED |
| VKIsl.Terrain.Stones | terrain | GameOS/gameos/vulkan_terrain_stones_pass.inl:420 | terrain_stones.vert.slang, terrain_stones.frag.slang, terrain_stones_rt.frag.slang | MC2_TERRAIN_STONES=1 turns it on, off by default, GameOS/gameos/vulkan_terrain_stones_pass.inl:1 |
| VKIsl.Terrain.Late | terrain | GameOS/gameos/vulkan_terrain_island_run.cpp:802 | NOT CHECKED | MC2_GROUND_LAST, GameOS/gameos/vulkan_terrain_island_run.cpp:799 |
| VKIsl.Terrain.Overlay | terrain | GameOS/gameos/vulkan_terrain_island_overlay.cpp:522 | terrain_overlay_tier1.vert.slang, terrain_overlay_tier1.frag.slang, terrain_overlay_tier1_rt.frag.slang, terrain_decal_tier1.vert.slang, terrain_decal_tier1.frag.slang, terrain_decal_tier1_rt.frag.slang | NOT CHECKED |
| VKIsl.Sky | other | GameOS/gameos/vulkan_sky_island.cpp:411 | hdri_sky.vert.slang, hdri_sky.frag.slang | MC2_GROUND_LAST read at GameOS/gameos/vulkan_sky_island.cpp:424 (effect NOT CHECKED) |
| VKIsl.ActorCull | other | GameOS/gameos/vk_actor_cull_native.cpp:157 | vk_actor_cull.comp.slang | NOT CHECKED |
| VKIsl.Props.Cull | props | GameOS/gameos/vulkan_color_prop_island.cpp:2188 | color_prop_cull.comp.slang | skipped in direct mode (HZB off), GameOS/gameos/vulkan_color_prop_island.cpp:2172,2187 |
| VKIsl.Props.Refl.Cull | props | GameOS/gameos/vulkan_color_prop_island.cpp:2188 | color_prop_cull.comp.slang | same site as Props.Cull, plan.embedded |
| VKIsl.Props.SmallTri | props | GameOS/gameos/vulkan_color_prop_island.cpp:2206 | tree_smalltri_cull.comp.slang | MC2_TREE_SMALLTRI_CULL, GameOS/gameos/vulkan_color_prop_island.cpp:1458 |
| VKIsl.Props | props | GameOS/gameos/vulkan_color_prop_island.cpp:2224 | color_prop_tier1.vert.slang, color_prop_tier1.frag.slang, color_prop_tier1_rt.frag.slang | MC2_VK_PROP_* gates are read in the file (e.g. :157, :292); effect NOT CHECKED |
| VKIsl.Props.Refl | props | GameOS/gameos/vulkan_color_prop_island.cpp:2224 | color_prop_tier1.vert.slang, color_prop_tier1.frag.slang | same site as VKIsl.Props, plan.embedded |
| VKIsl.Props.Opaque | props | GameOS/gameos/vulkan_color_prop_island.cpp:2257 | color_prop_tier1.vert.slang, color_prop_tier1.frag.slang | NOT CHECKED |
| VKIsl.Props.Core | props | GameOS/gameos/vulkan_color_prop_island.cpp:2265 | color_prop_tier1.vert.slang, color_prop_tier1.frag.slang | NOT CHECKED |
| VKIsl.Props.Refl.Core | props | GameOS/gameos/vulkan_color_prop_island.cpp:2265 | color_prop_tier1.vert.slang, color_prop_tier1.frag.slang | same site as Props.Core, plan.embedded |
| VKIsl.Props.Core.Depth | props | GameOS/gameos/vulkan_color_prop_island.cpp:2267 | color_prop_tier1.vert.slang, color_prop_tier1.frag.slang | NOT CHECKED |
| VKIsl.Props.Core.Q0 | props | GameOS/gameos/vulkan_color_prop_island.cpp:2279 | color_prop_tier1.vert.slang, color_prop_tier1.frag.slang | only when plan.coreStats is set, GameOS/gameos/vulkan_color_prop_island.cpp:2275 |
| VKIsl.Props.Core.Q1 | props | GameOS/gameos/vulkan_color_prop_island.cpp:2279 | color_prop_tier1.vert.slang, color_prop_tier1.frag.slang | only when plan.coreStats is set, GameOS/gameos/vulkan_color_prop_island.cpp:2275 |
| VKIsl.Props.Core.Q2 | props | GameOS/gameos/vulkan_color_prop_island.cpp:2279 | color_prop_tier1.vert.slang, color_prop_tier1.frag.slang | only when plan.coreStats is set, GameOS/gameos/vulkan_color_prop_island.cpp:2275 |
| VKIsl.Props.Core.Q3 | props | GameOS/gameos/vulkan_color_prop_island.cpp:2279 | color_prop_tier1.vert.slang, color_prop_tier1.frag.slang | only when plan.coreStats is set, GameOS/gameos/vulkan_color_prop_island.cpp:2275 |
| VKIsl.Props.Fringe | props | GameOS/gameos/vulkan_color_prop_island.cpp:2320 | color_prop_tier1.vert.slang, color_prop_tier1.frag.slang | NOT CHECKED |
| VKIsl.Props.Late | props | GameOS/gameos/vulkan_color_prop_island.cpp:3230 | color_prop_tier1.vert.slang, color_prop_tier1.frag.slang | NOT CHECKED |
| VKIsl.Legacy | props | GameOS/gameos/vulkan_legacy_shape_island.cpp:644 | legacy_shape_tier1.vert.slang, legacy_shape_tier1.frag.slang | MC2_LEGACY_* gates read at GameOS/gameos/vulkan_legacy_shape_island.cpp:80-105; effect NOT CHECKED |
| VKIsl.Mech.Skin | mechs | GameOS/gameos/vulkan_mech_island.cpp:916 | NOT CHECKED | only if p.skin.active, GameOS/gameos/vulkan_mech_island.cpp:916 |
| VKIsl.Mech | mechs | GameOS/gameos/vulkan_mech_island.cpp:926 | mech_tier1.vert.slang, mech_tier1.frag.slang, mech_depth.vert.slang, mech_depth.frag.slang, mech_tier1_pull.vert.slang, mech_depth_pull.vert.slang | MC2_MECH_VERTEX_PULL read at GameOS/gameos/vulkan_mech_island.cpp:207 (effect NOT CHECKED) |
| VKIsl.MechPreview | mechs | GameOS/gameos/vulkan_mech_island.cpp:1326 | mech_preview.frag.slang, mech_backdrop.vert.slang, mech_backdrop.frag.slang | NOT CHECKED |
| VKIsl.Water.WaveField | water | GameOS/gameos/vulkan_water_wave_field.cpp:134 | water_wave_field.comp.slang, water_wave_fft.comp.slang | NOT CHECKED |
| VKIsl.Water.WaveField.Direct | water | GameOS/gameos/vulkan_water_wave_field.cpp:145 | water_wave_field.comp.slang | NOT CHECKED |
| VKIsl.Water.WaveField.Rows | water | GameOS/gameos/vulkan_water_wave_field.cpp:153 | water_wave_fft.comp.slang | NOT CHECKED |
| VKIsl.Water.WaveField.Columns | water | GameOS/gameos/vulkan_water_wave_field.cpp:161 | water_wave_fft.comp.slang | NOT CHECKED |
| VKIsl.Water.FFT | water | GameOS/gameos/vulkan_water_island_images.cpp:67 | water_fft.comp.slang | NOT CHECKED |
| VKIsl.Water.Bake | water | GameOS/gameos/vulkan_water_reflect_bake.cpp:272 | water_reflect_bake_mips.comp.slang | NOT CHECKED |
| VKIsl.Water.Reflection | water | GameOS/gameos/vulkan_water_island_run.cpp:98 | NOT CHECKED | MC2_WATER_REFLECTION_HOLD read at GameOS/gameos/vulkan_water_island_run.cpp:790 (effect NOT CHECKED) |
| VKIsl.Water.Reflection.Coverage | water | GameOS/gameos/vulkan_water_island_run.cpp:106 | NOT CHECKED | MC2_VK_WATER_MASK, GameOS/gameos/vulkan_water_island_run.cpp:94 |
| VKIsl.Water.Reflection.Mask | water | GameOS/gameos/vulkan_water_island_run.cpp:127 | water_reflection_mask.comp.slang, water_reflection_mask_fast.comp | MC2_VK_WATER_MASK picks the stages, 0 is the legacy chain, GameOS/gameos/vulkan_water_island_run.cpp:132 |
| VKIsl.Water.Reflection.DepthCopy | water | GameOS/gameos/vulkan_water_island_run.cpp:268 | NOT CHECKED | NOT CHECKED |
| VKIsl.Water.Reflection.Mips | water | GameOS/gameos/vulkan_water_island_run.cpp:306 | water_reflect_bake_mips.comp.slang | NOT CHECKED |
| VKIsl.Water | water | GameOS/gameos/vulkan_water_island_run.cpp:995 | water_shore_surface.comp.slang, water_wave_packets.comp.slang | MC2_WATER_WAKE mode, GameOS/gameos/vulkan_water_island_run.cpp:809 |
| VKIsl.Water.Mode0 | water | GameOS/gameos/vulkan_water_island_run.cpp:998 | NOT CHECKED | chosen when profileMode == 0; source of profileMode NOT CHECKED |
| VKIsl.Water.Mode1 | water | GameOS/gameos/vulkan_water_island_run.cpp:998 | NOT CHECKED | chosen when profileMode == 1; source of profileMode NOT CHECKED |
| VKIsl.Water.Mode2 | water | GameOS/gameos/vulkan_water_island_run.cpp:998 | NOT CHECKED | chosen when profileMode == 2; source of profileMode NOT CHECKED |
| VKIsl.Water.Mode3 | water | GameOS/gameos/vulkan_water_island_run.cpp:998 | NOT CHECKED | chosen when profileMode == 3; source of profileMode NOT CHECKED |
| VKIsl.Water.Mode4 | water | GameOS/gameos/vulkan_water_island_run.cpp:998 | NOT CHECKED | chosen when profileMode == 4; source of profileMode NOT CHECKED |
| VKIsl.Water.Mode5 | water | GameOS/gameos/vulkan_water_island_run.cpp:998 | NOT CHECKED | chosen when profileMode == 5; source of profileMode NOT CHECKED |
| VKIsl.Water.Mode6 | water | GameOS/gameos/vulkan_water_island_run.cpp:998 | NOT CHECKED | chosen when profileMode == 6; source of profileMode NOT CHECKED |
| VKIsl.Water.Mode7 | water | GameOS/gameos/vulkan_water_island_run.cpp:998 | NOT CHECKED | chosen when profileMode == 7; source of profileMode NOT CHECKED |
| VKIsl.Water.Idle | water | GameOS/gameos/vulkan_water_island_run.cpp:998 | NOT CHECKED | used when profileMode < 0 |
| VKIsl.Water.Absorb | water | GameOS/gameos/vulkan_water_island_run.cpp:1044 | NOT CHECKED | NOT CHECKED |
| VKIsl.Vegetation | vegetation | GameOS/gameos/vulkan_vfx_island_vegetation.cpp:118 | grass_tuft.vert.slang, grass_tuft.frag.slang, grass_tuft_rt.frag.slang | MC2_VEGETATION_CARDS named in the pass table only (RenderCore/RenderPassContract.h:305); recording file NOT CHECKED |
| VKIsl.Vegetation.Shadow | vegetation | GameOS/gameos/vulkan_vfx_island_vegetation.cpp:142 | grass_shadow.vert.slang, grass_shadow.frag.slang, grass_shadow_rt.frag.slang | NOT CHECKED |
| VKIsl.Vegetation.ShadowApply | vegetation | GameOS/gameos/vulkan_vfx_island_vegetation.cpp:152 | NOT CHECKED | NOT CHECKED |
| VKIsl.Vegetation.Depth | vegetation | GameOS/gameos/vulkan_vfx_island_vegetation.cpp:159 | NOT CHECKED | NOT CHECKED |
| VKIsl.Vegetation.Shade | vegetation | GameOS/gameos/vulkan_vfx_island_vegetation.cpp:168 | grass_tuft.frag.slang | NOT CHECKED |
| VKIsl.VegCull | vegetation | GameOS/gameos/vk_vegetation_state.cpp:259 | vegetation_region.comp.slang, vegetation_cull.comp.slang, vegetation_compact.comp.slang | NOT CHECKED |
| VKIsl.VegetationPrep | vegetation | GameOS/gameos/vk_vegetation_state.cpp:354 | grass_prep.comp.slang | NOT CHECKED |
| VKIsl.Canopy.Clear | vegetation | GameOS/gameos/vulkan_canopy_pass.inl:603 | ~canopy_* (per pass split NOT CHECKED) | MC2_GROUND_LAST read at GameOS/gameos/vulkan_canopy_pass.inl:169 (effect NOT CHECKED) |
| VKIsl.Canopy.Leaf | vegetation | GameOS/gameos/vulkan_canopy_pass.inl:611 | canopy_leaf.comp.slang | NOT CHECKED |
| VKIsl.Canopy.Tree | vegetation | GameOS/gameos/vulkan_canopy_pass.inl:626 | canopy_tree.frag.slang | NOT CHECKED |
| VKIsl.Canopy.Seed | vegetation | GameOS/gameos/vulkan_canopy_pass.inl:683 | canopy_seed.frag.slang | NOT CHECKED |
| VKIsl.Canopy.Numbers | vegetation | GameOS/gameos/vulkan_canopy_pass.inl:702 | ~canopy_* (per pass split NOT CHECKED) | NOT CHECKED |
| VKIsl.Canopy.Merge | vegetation | GameOS/gameos/vulkan_canopy_pass.inl:711 | canopy_merge.frag.slang | NOT CHECKED |
| VKIsl.Canopy.Shade | vegetation | GameOS/gameos/vulkan_color_prop_island.cpp:2298 | canopy_resolve.frag.slang, canopy_resolve_one.frag.slang | NOT CHECKED |
| VKIsl.Canopy.Rim | vegetation | GameOS/gameos/vulkan_color_prop_island.cpp:2317 | canopy_resolve.frag.slang, canopy_resolve_one.frag.slang | NOT CHECKED |
| VKIsl.Shadow.Bake | shadows | GameOS/gameos/vulkan_shadow_bake.cpp:1002 | shadow_bake_terrain_march.comp.slang, shadow_bake_pcss.comp.slang, shadow_bake_resolve.comp.slang, shadow_bake_bc4.comp.slang, shadow_prop.vert.slang, shadow_prop_alpha.frag.slang, shadow_terrain_static.vert.slang | MC2_SHADOW_ENABLE, GameOS/gameos/vulkan_shadow_bake.cpp:293 |
| VKIsl.Shadow.BakeDirty | shadows | GameOS/gameos/vulkan_shadow_bake.cpp:1407 | ~shadow_bake_* (per pass split NOT CHECKED) | MC2_SHADOW_ENABLE, GameOS/gameos/vulkan_shadow_bake.cpp:293 |
| VKIsl.Shadow.BakeObjectMap | shadows | GameOS/gameos/vulkan_shadow_bake.cpp:1827 | ~shadow_bake_* (per pass split NOT CHECKED) | MC2_SHADOW_ENABLE, GameOS/gameos/vulkan_shadow_bake.cpp:293 |
| VKIsl.Shadow.Dyn | shadows | GameOS/gameos/vulkan_shadow_island_live.cpp:862 | shadow_prop.vert.slang, shadow_prop_alpha.frag.slang | MC2_SHADOW_ENABLE, GameOS/gameos/vulkan_shadow_island_live.cpp:774 |
| VKIsl.Shadow.LocalBake | shadows | GameOS/gameos/vulkan_shadow_island_live.cpp:1062 | shadow_prop.vert.slang, shadow_prop_alpha.frag.slang | MC2_SHADOW_ENABLE, GameOS/gameos/vulkan_shadow_island_live.cpp:774 |
| VKIsl.Shadow.LocalLive | shadows | GameOS/gameos/vulkan_shadow_island_live.cpp:1128 | shadow_prop.vert.slang, shadow_prop_alpha.frag.slang | MC2_SHADOW_ENABLE, GameOS/gameos/vulkan_shadow_island_live.cpp:774 |
| VKIsl.Shadow.Skin | shadows | GameOS/gameos/vulkan_shadow_mech_casters.cpp:274 | shadow_mech.vert.slang | NOT CHECKED |
| RT.TerrainSun.Bake | shadows | GameOS/gameos/vk_rt_scene.cpp:1696 | rt_terrain_sun_bake.comp.slang | MC2_VK_SUN_CACHE_PX read at GameOS/gameos/vk_rt_scene.cpp:1687 (effect NOT CHECKED) |
| VKIsl.RT.MoverBLAS | shadows | GameOS/gameos/vk_rt_scene.cpp:2745 | NOT CHECKED | MC2_PERF_AS_SKIP read at GameOS/gameos/vk_rt_scene.cpp:231 (effect NOT CHECKED) |
| VKIsl.RT.MoverTLAS | shadows | GameOS/gameos/vk_rt_scene.cpp:2822 | NOT CHECKED | MC2_PERF_AS_SKIP read at GameOS/gameos/vk_rt_scene.cpp:231 (effect NOT CHECKED) |
| VKIsl.Post.ShadowResolve | shadows | GameOS/gameos/vulkan_post_screenfx_native.cpp:922; GameOS/gameos/vulkan_post_screenfx_native.cpp:936 | fullscreen_tri.vert.slang, screen_shadow_csm.frag.slang, screen_shadow_rt.frag.slang | MC2_VK_POST_SCREENFX_SHADOW, GameOS/gameos/vulkan_post_screenfx_native.cpp:769 |
| VKIsl.Post.ShadowSoften | shadows | GameOS/gameos/vulkan_post_screenfx_native.cpp:940 | screen_shadow_soften.frag.slang | MC2_VK_POST_SCREENFX_SHADOW, GameOS/gameos/vulkan_post_screenfx_native.cpp:769 |
| VKIsl.Vfx.SalvoExpand | vfx | GameOS/gameos/vulkan_vfx_island.cpp:884 | salvo_expand.comp.slang | NOT CHECKED |
| VKIsl.Vfx | vfx | GameOS/gameos/vulkan_vfx_island.cpp:1211 | vfx_particle.vert.slang, vfx_particle.frag.slang, vfx_indexed.vert.slang, vfx_indexed.frag.slang | MC2_VFX_DEFER_STATIC_SHADOW read at GameOS/gameos/vulkan_vfx_island.cpp:395 (effect NOT CHECKED) |
| VKIsl.ImpactDecals | vfx | GameOS/gameos/vulkan_impact_decals.cpp:456 | impact_decal.vert.slang, impact_decal.frag.slang | NOT CHECKED |
| VKIsl.Post.HzbBuild | post | GameOS/gameos/vulkan_post_hzb_native.cpp:799 | hzb_reduce.comp.slang | NOT CHECKED |
| VKIsl.Post.HzbCull | post | GameOS/gameos/vulkan_post_hzb_native.cpp:854 | hzb_cull.comp.slang | NOT CHECKED |
| VKIsl.Post.HzbHandoff | post | GameOS/gameos/vulkan_post_hzb_native.cpp:875 | NOT CHECKED | NOT CHECKED |
| VKIsl.Post.FroxelInject | post | GameOS/gameos/vulkan_post_fog_native.cpp:1156 | volumetric_fog.comp.slang | NOT CHECKED |
| VKIsl.Post.AtmosphereLuts | post | GameOS/gameos/vulkan_post_fog_native.cpp:1187 | atmosphere_luts.comp.slang, atmosphere_luts.frag.slang | NOT CHECKED |
| VKIsl.Post.Fog | post | GameOS/gameos/vulkan_post_fog_native.cpp:1230 | fullscreen_tri.vert.slang, edge_fog.frag.slang, fog_oob.frag.slang | NOT CHECKED |
| VKIsl.Post.AtmosphereComposite | post | GameOS/gameos/vulkan_post_fog_native.cpp:1232 | NOT CHECKED | NOT CHECKED |
| VKIsl.Post.FroxelComposite | post | GameOS/gameos/vulkan_post_fog_native.cpp:1238 | volumetric_fog.frag.slang | NOT CHECKED |
| VKIsl.Post.ValleyFog | post | GameOS/gameos/vulkan_post_fog_native.cpp:1247 | valley_fog.frag.slang, valley_fog_rt.frag.slang | NOT CHECKED |
| VKIsl.Post.CloudShore | post | GameOS/gameos/vulkan_post_screenfx_native.cpp:1073 | fullscreen_tri.vert.slang, cloud_shadow.frag.slang | MC2_VK_POST_SCREENFX_CLOUD, GameOS/gameos/vulkan_post_screenfx_native.cpp:768 |
| VKIsl.Post.MotionVectors | post | GameOS/gameos/vulkan_motion_vectors.cpp:225 | fullscreen_tri.vert.slang, motion_vectors.frag.slang | NOT CHECKED |
| VKIsl.Post.FsrAA | post | Platform/win32/FsrProvider.cpp:191 | NOT CHECKED | none found; MC2_TEST_FSR_FAIL_FRAME at Platform/win32/FsrProvider.cpp:169 is a test hook |
| VKIsl.AA.Off | post | GameOS/gameos/vulkan_spatial_aa.cpp:431 | NOT CHECKED | chosen by AA mode 0, GameOS/gameos/vulkan_spatial_aa.cpp:430 |
| VKIsl.AA.SMAA1x | post | GameOS/gameos/vulkan_spatial_aa.cpp:431 | fullscreen_tri.vert.slang, aa_smaa_edges.frag.slang, aa_smaa_weights.frag.slang, aa_smaa_blend.frag.slang | chosen by AA mode 1, GameOS/gameos/vulkan_spatial_aa.cpp:430 |
| VKIsl.AA.FXAA | post | GameOS/gameos/vulkan_spatial_aa.cpp:431 | fullscreen_tri.vert.slang, aa_fxaa.frag.slang | chosen by AA mode 2, GameOS/gameos/vulkan_spatial_aa.cpp:430 |
| VKIsl.AA.CMAA2 | post | GameOS/gameos/vulkan_spatial_aa.cpp:431 | ~comp stem built at GameOS/gameos/vulkan_spatial_aa.cpp:302 | chosen by AA mode 3, GameOS/gameos/vulkan_spatial_aa.cpp:430 |
| VKIsl.Present.Hud | other | GameOS/gameos/engine_present_vk.cpp:1791 | hud_color.vert.slang, hud_color.frag.slang, hud_tex.vert.slang, hud_tex.frag.slang | NOT CHECKED |
| VKIsl.Present.Compass | other | GameOS/gameos/engine_present_vk.cpp:1874 | NOT CHECKED | NOT CHECKED |
| VKIsl.Present.Composite | other | GameOS/gameos/engine_present_vk.cpp:2304 | fullscreen_tri.vert.slang, postprocess_visual.frag.slang, present_encode.frag.slang | MC2_HDR_FORCE read at GameOS/gameos/engine_present_vk.cpp:307 (effect NOT CHECKED) |
| VKIsl.Present.Upscale | other | GameOS/gameos/engine_present_vk.cpp:2389 | NOT CHECKED | MC2_RENDER_SCALE read at GameOS/gameos/engine_present_vk.cpp:2134 (effect NOT CHECKED) |
| VKIsl.Present.ShadowDebug | other | GameOS/gameos/engine_present_vk.cpp:2995 | shadow_debug_overlay.frag.slang | debug overlay; MC2_SHADOW_DEBUG_MODE read at GameOS/gameos/vulkan_terrain_island_run.cpp:545 |
| VKIsl.Present.ImGui | other | GameOS/gameos/engine_present_vk_imgui.cpp:303 | NOT CHECKED | NOT CHECKED |
| VKIsl.Present.Cockpit | other | GameOS/gameos/vulkan_cockpit_interior.cpp:345 | ~vert/frag stems at GameOS/gameos/vulkan_cockpit_interior.cpp:142 | NOT CHECKED |
| VKIsl.Present.MotionVectorsDebug | other | GameOS/gameos/vulkan_motion_vectors.cpp:282 | motion_vectors_debug.frag.slang | NOT CHECKED |
| RT.BLAS.Build | other | GameOS/gameos/vk_rt_acceleration.cpp:351 | NOT CHECKED | NOT CHECKED |
| RT.TLAS.Build | other | GameOS/gameos/vk_rt_acceleration.cpp:472; GameOS/gameos/vk_rt_acceleration.cpp:489 | NOT CHECKED | NOT CHECKED |

Unresolved call sites: none. Conditional names expanded from: vulkan_color_prop_island.cpp:2188,2224,2265,2279; vulkan_terrain_island_run.cpp:790,837; vulkan_spatial_aa.cpp:430-431; vulkan_water_island_run.cpp:996-999 (all under GameOS/gameos/). Which of the Q0-Q3, Mode0-7 and Refl names appear in one run depends on those conditions. Same name at two sites (LightLists, Post.ShadowResolve, RT.TLAS.Build): one row, both sites listed.

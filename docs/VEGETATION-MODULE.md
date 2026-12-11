<!-- doc-status: design v3 + R3 closure (section 12a, 2026-12-10) | reviewed:2026-12-07 (R1 Opus + R1 Astra; R2 Opus + R2 Astra) | lane:veg-module-3 | base:d7780a56d (claude/play-012b) | supersedes v2 bfc78e8d3, v1 e77d01a88 -->
# Vegetation as an engine module (design v3)

Owner words (2026-12-07): "since vegetation is currently out, can we make it a 'module?' as in, an engine module" /
"give it an opus / astra review. we want to plan this one much better" / "kick it off without me, 2-3x reviews should be
fine. we do then want to turn it back on, but we have to be smarter about the looks. I did not like the look of it. it
needs to match warno/mw5 better".

v3 answers the second review round. R2 Opus said "accept with changes" and R2 Astra said "revise before
implementation". Astra read only the document, so every Astra claim was checked against code here. Several were
already answered by the code itself, for example the batcher already dither-fades across its LOD band. Section 12 holds
the R2 table, with every point from both reviewers, and Appendix A keeps the R1 table. This is still a docs-only
milestone.

**Base.** Line numbers are at `claude/play-012b` `d7780a56d` unless a branch is named. Branches that touch this area
and are not on that base: `claude/tree-look-9` `539a2756f` (133 behind, 14 ahead), `claude/tree-impostor-relit-1`
`8a364ce0a` (1258 behind, 14 ahead, none of its commits on the base per `git cherry`), and `claude/rock-scatter-1`
`a6f096718` (455 behind, 15 ahead). Re-grep a symbol before acting on its line number.

**Implementation already running.** The lane `claude/veg-t1-1` (created at `d7780a56d`, no commits yet when v3 was
written) implements T1 and T0a tonight from R2 Opus changes 1 and 6. Sections 4 and 9 define T1 and T0a to match that
scope exactly: T1 = pin the tree sim radius to the stock shape (a mirror of `397053dff`), T0a = the tree-sway freeze
plus a D-vs-R `[SIMID v1]` equality proof. Nothing in v3 widens that lane. Anything else that lane does is a bonus that
the orchestrator checks at handback (section 9.3).

Reading order for the busy: section 1 (what changed), section 4 (T1), section 6.1 (one load sequence), section 9
(steps and schedule), section 11 (owner questions), section 12 (R2 table).

## 1. What changed from v2, in one screen

1. **T1 is now a mirror of the building fix `397053dff`** (2026-10-24, "keep building gameplay on original shapes").
   v2's premise was false: no tree GPU cull record exists (`emitGpuCullRecord` runs only for mechs, vehicles and
   turrets, `objmgr_update.cpp:988-998`). Pinning the tree sim radius to the stock shape therefore breaks no cull. v2's
   `getRenderRadius()` and its `objmgr_update`/`pilot_drive` edits are dropped. The proof is a unit test plus a D-vs-R
   `[SIMID v1]` equality run. Config M splits into M-classic and M-remastered, and M-classic names the one intended sim
   change. Section 4.
2. **Two LOD selectors, not one.** `TreeAppearance::selectActiveLOD` (`bdactor_tree.cpp:724-770`) selects per actor by
   world distance with a fixed 800-unit switch and +-8% hysteresis. It also drives `setRtTreeRecipe` and the recipe
   marked visible. The batcher route (`gos_static_prop_batcher_shadow.cpp:183-300`) is the second selector. The tree
   `x5` distance push (`bdactor_type.cpp:737-738`) is read only on the Classic branch of `selectActiveLOD`
   (`:746-750`), and it is applied only under Remastered, so it is dead. Sections 3.5 and 6.2, and step T6.
3. **The dither fade already exists.** Static-store trees inside the +-8% band are submitted at both LODs with
   complementary dither coverage (`gos_static_prop_batcher_shadow.cpp:205-252`, `fogRGB.w`;
   `color_prop_tier1.frag:203-213`). So the fade band is 16% of the switch distance today, and the static path has no
   hysteresis. `ViewLodParams` shrinks to four fields with defined units, and `lodScale` and `lodFadeFraction` are gone.
   Section 6.2.
4. **One ordered `MissionLoadSequence`** replaces v2's nine hooks. Fresh load, quickload and the editor run the same
   barriers in the same order. Today quickload never runs `bakeForestOcclusion` (only `mission_init_load.cpp:1078` and
   `EditorData_terrain.cpp:406` call it), so forest occlusion is probably lost after a quickload. T0b proves it with a
   bake hash and fixes it in one line. Section 6.1.
5. **T5 is rescoped.** Ground cover and rocks keep two generators and two GPU passes. They share lifecycle, placement
   inputs (classify, hard surface, occupancy, forest mask, seed), per-view parameters and one options group. The pure
   library already exists as `GameAdapters/vegetation_{budget,clumps,hardsurface,noise,population_cache}.h` (namespace
   `mc2::vegetation`, tests `test_veg_hardsurface`, `test_veg_population_cache`), and rocks already include two of its
   headers. v2's "always build High, select a subset for Low" was a behaviour change; it moves to the look track as a
   named change. Section 5.3, step T5.
6. **Reconfigure is honest.** There is a requested config (options) and an active config (latched at mission load).
   Each field has its own apply class. Trees are tri-state, including mod tree records that apply even in Classic. Ground
   cover on/off applies at the next mission load, and VFX pipeline creation moves to that load. Section 6.4.
7. **Measurable gates.** L1 and L3 measure trees as arm deltas (Classic, Remastered, Remastered with trees excluded at
   the feed), with a fixed median-of-runs method plus RGP. Trees and ground cover have separate gates and flip
   independently. L4 adds a non-eager light-bake check. The pixel self-floor gets a ceiling and an epsilon, and T0a
   freezes tree sway so that the self-floor is meaningful. Sections 8 and 10.5.
8. **`tree-impostor-relit-1` is not merged.** It is 1258 commits behind, and `f882f31d0` moves tree LOD routing into
   `color_prop_cull.comp`, which is incompatible with today's CPU route. It stays as a reference. Look lane L2a runs a
   bake-off (64-tri proxy vs relit impostors at P2/P5/P8) and ports the impostor only if it wins. Section 10.4.
9. **A schedule a Sonnet lane fleet can run**, with hot-file ownership and no dependency cycle against `tree-look-14`
   and `rock-scatter-1`. Section 9.
10. **Owner questions cut from 9 to 4.** Each has a default the orchestrator takes. Section 11.

## 2. What "vegetation" means here (three systems, plus one sibling)

| System | What it is | Default at `d7780a56d` | Draw path |
|---|---|---|---|
| **A. Trees** | Mission tree objects (`TerrainObject` subtype `TERROBJ_TREE` + `TreeAppearance`), drawn stock (ASE) or "Remastered" (tree-maker pack: 4-shape chains; or a single-GLB `model_overrides` record with up to 5 LOD slots) | Classic (`RenderOptions::updatedTrees=false`, `Gates/render_options.h:33`; panel row "Applies on mission load", `GuiRuntime/GraphicsPanelModel.h:49`; row hidden with no pack, `code/optionsarea.cpp:852`). Owner 12-07 16:50: Remastered NOT default until the far LOD and shadow look is fixed | static-prop batcher (`GpuStaticPropBatcher`), the same path as buildings |
| **A'. Tree-like buildings** | `BldgAppearanceType` objects whose override record has `overrideClass=="tree"` (`mclib/bdactor_type.cpp:618-635`, `MAX_TREE_RENDER_LODS` slots, `registerLodGroup(..., treeRecord)`); pilot class `TREEBUILDING` (`code/pilot_drive.cpp:1145`); mods ship these (`mods/modern-tree-pack-v1`) | follows the override records | batcher |
| **A''. Render-only decoration trees** | `data/missions/<m>.beauty/tree_decorations.json` adds a copy of each tree's instances when Remastered is on (`mclib/bdactor_tree_static.cpp:366-400`, function-local statics). Not GameObjects, no LOS cells, no collision | only with Remastered + a file (mc2_03 ships one, `scripts/deploy_payload.py:510`) | batcher |
| **B. Ground-cover scatter** | GPU grass/shrub/meadow cards on green terrain (`GameAdapters/VegetationAdapter.cpp`, `GameOS/gameos/gos_vegetation.cpp`, `vk_vegetation_state.cpp`, `shaders/vulkan/vegetation_{region,cull,compact}.comp`, `vfx_vegetation.*`) | off (`GosVegetation::isEnabled()` = `!lowCost && MC2_VEGETATION_CARDS`, `gos_vegetation.cpp:163`) | its own GPU-driven pipeline inside `vulkan_vfx_island.cpp` (101 vegetation references) |
| *Sibling: rocks* | `claude/rock-scatter-1` (unmerged, 15 commits): `RockScatterAdapter`, `rock_scatter.h`, `rock_scatter.{vert,frag}`, +128 lines in the VFX island, the same four hook sites as B, a `GroundRocks` option (off/low/high, default low) | owner 12-06 10:58: "add instead of vegetation some random rock scatter" | VFX island |

The owner's word "vegetation" covers A, A', A'' and B. Rocks are not vegetation, but they are the same *kind* of engine
feature as B, which shapes the boundary (section 5). The look study also wants rocks at trunk bases for ground contact.

## 3. Audit (corrected again)

### 3.1 Load sequences today (three callers, four orders)

| Barrier | Fresh load `mission_init_load.cpp` | Quickload `saveload_load.cpp` | Editor PCV `EditorData_terrain.cpp` | Editor TGA `EditorData_terrain.cpp` |
|---|---|---|---|---|
| objects registered | object load: `TreeAppearanceType::init` (pack resolve, render-shape import, distances), `TreeAppearance::init` (render clone `bdactor_tree.cpp:68`, `OBBRadius` from it `:97-141`), `setObjectParameters` (chain pick, `OBBRadius` raise `:291`), `registerRenderShapes` | restore of saved objects | `registerStaticPropsForMissionLoad` (`:369`) + `primeAllBuildingAppearanceTypes` (`:381`) | `registerStaticPropsForMissionLoad` + `primeAll...` (`:1566-1567`) |
| forest mask producer | `objmgr_io.cpp:274-283` | (same object path) | `EditorObjectMgr_render.cpp:420-427` | same |
| B1 finalize geometry | `:1040` static, `:1042` mech | `:855-856` | `:391` (`finalizeMissionGeometry`) | `:1568` |
| B2 light prewarm | `:1055-1056` | `:859-860` | `:393` | `:1569` |
| B3 static shadow casters | `:1059` | `:861` | editor's own set (`EditorObjectMgr_render.cpp:447`) | same |
| B4 ground scatter | `:1067` | `:862` | `:395` | `:1570` |
| B5 sun baseline + forest bake | `:1074-1078` (sky number, terrain light dir, `bakeForestOcclusion`) | **missing** | `:398-407` | **missing** |
| per frame | `gamecam.cpp:900` flush; batcher LOD route; `selectActiveLOD` in tree update | same | `EditorCamera.h:341` | same |
| unload | `mission.cpp:1156` | (reload path) | `EditorData.cpp:128` | same |

`bakeForestOcclusion` writes per-tree values into recipe flags 8..31 (`gos_static_prop_registry.cpp:837-841`). Quickload
re-finalizes geometry, so its tree recipes probably come back without those values. That is a likely look bug after
every quickload ("probably", because nobody has dumped it yet; T0b measures it). `rock-scatter-1` adds its own calls at
the B4 sites of `gamecam`, `mission`, `mission_init_load` and `saveload_load`.

### 3.2 Scatter call sites (8)

`code/gamecam.cpp:900` (flush), `code/mission.cpp:1156` (unload), `code/mission_init_load.cpp:1067`,
`code/saveload_load.cpp:862`, `editor/EditorCamera.h:341` (flush), `editor/EditorData.cpp:128` (unload),
`editor/EditorData_terrain.cpp:395` and `:1570` (load). Non-adapter readers of the scatter state:
`vulkan_terrain_island_run.cpp:339-341` (ground mottle and `vegetationEnabled` read `GosVegetation::isEnabled()` and
`instanceCount()`), and `vulkan_vfx_island.cpp:512-590` (sampler, shader and pipeline creation are skipped unless
`GosVegetation::isEnabled()`, which is `!lowCost && MC2_VEGETATION_CARDS`, `gos_vegetation.cpp:163`).

### 3.3 Corrections to v1 facts (kept from v2)

| v1 said | Truth at `2cb05fad3` |
|---|---|
| trees deactivate the sun at `mclib/bdactor.cpp:538` | that is the building-destroyed lights-out. Tree sun-off window: `bdactor_tree.cpp:461-462` (`eye->getWorldLight(0)->active=false`), restored `:566` |
| scatter pass registers via `RendererFeatureRegistry.h` | that header is "INVENTORY ONLY -- no feature decisions" (lines 3-8); no pass-registration facility exists |
| perf gate on the forest benchmark in `docs/battle-benchmark.md` | that doc has no forest content (0 matches) |
| records are the "registry's declared v2 generation-stamped records" | not built: `gos_static_prop_registry.h:77` says "Generation-handle invalidation is v2" (only a whole-registry generation counter exists, `:282`) |
| LOD count 4 vs `kMaxPropLods=5` (mixed) | tree-maker chain = 4 shapes (`bdactor.h:589-593`, l3 = far proxy); single-GLB override path = 5 slots (`MAX_TREE_RENDER_LODS=5`, `daprtype.h:46`); batcher `kMaxPropLods=5` (`gos_static_prop_batcher_internal.h:295`) |
| far proxy = 4-triangle crossed card | true on main (`cook.py` budget `(20000,5000,1000,4)`); on `tree-look-9`, 64 triangles, built as 2 nodes (`280cbfb3c`) so the batcher pairs it with LOD0's 2 nodes, fixed distance 1200 with no override |
| forest mask producer = `gos_terrain_lod_chunk_upload.cpp:110` | that is the consumer; producers are `objmgr_io.cpp:274-283` and `EditorObjectMgr_render.cpp:420-427` |
| `bdactor_type.cpp:737`, `:851` | `:738`, `:848` |
| cockpit sees trees "from ~2 m" | pilot cockpit eye = mech `cockpit` node or 6.5 m (`pilot_drive.cpp:59,195-199`); chase eye 12 m up, 30 m back, spring arm never closer than 8 m to the mech (`pilot_camera.h:26-35`). Near-canopy views still happen (a mech beside or under a tree, the arm pulled into a crown) |

### 3.4 Couplings (v2 list, owners updated for v3)

| # | Coupling | Site | v3 owner |
|---|---|---|---|
| C1 | render shape -> tree sim radius (LOS extent radius for tree targets) | init clone `bdactor_tree.cpp:68` + `OBBRadius` from it `:97-141`; re-clone `:222`; raise `:291`; `getRadius` `bdactor.h:829-833`; `getAppearRadius` `terrobj.h:264-266` -> `gameobj.cpp:1949/1975/1999`, `warrior_target.cpp:651/664`, `contact.cpp:327-347/675`, `team_los.cpp:259`, `turret.cpp:1344-1346`, `warrior_move.cpp:66-124` | T1 (section 4) |
| C2 | ~~same radius feeds GPU cull~~ **retracted**: no tree cull record exists (`objmgr_update.cpp:988-998`); the tree CPU angular cull reads the render `treeShape->GetExtentRadius()` (`bdactor_tree.cpp:345-347`), which T1 does not touch | - | none |
| C3 | pilot chase-camera blockers read the instance `treeShape` box | `pilot_drive.cpp:1143-1153` (`treeBoundsM`) | camera, unaffected by T1 (it reads the box, not `getRadius`) |
| C4 | tree-class building override records (`TREEBUILDING`) | `bdactor_type.cpp:618-635`; sim radius already pinned by `397053dff` (`BldgAppearance::getRadius`, `bdactor.h:484-494`) | policy row set from both registration sites (T2) |
| C5 | render-only decoration trees | `bdactor_tree_static.cpp:366-400` | content data; look lever with limits (Q4) |
| C6 | CPU vertex lighting inside the tree sun-off window | `bdactor_tree.cpp:461-462/:566`; `docs/gate-history.md:672`; `MC2_LIGHT_ROW_PURE` off | descriptive `sunPolicy` only; the ARCH light chokepoint owns the mutation |
| C7 | forest occlusion bake | `gos_static_prop_registry.cpp:837-854` | `MissionLoadSequence` B5, all three callers (6.1) |
| C8 | per-tree paint randomisation | `gos_static_prop_batcher_submit.cpp:470-485` | policy field `paintVariation`; the look lane's hue/value jitter lever |
| C9 | tree-free object shadow view + `uTreeObjectMap` | `vulkan_post_screenfx_native.cpp:769-774`, `vulkan_color_prop_island.cpp` | engine-side consumer of `castsTreeObjectShadow` |
| C10 | RT tree shadows off while GPU tree LODs exist | `vk_rt_scene.cpp:1078-1079`, `vulkan_shadow_island_live.cpp:785` | look track; also makes `selectActiveLOD`'s RT-recipe output unused under Remastered today (3.5) |
| C11 | terrain mottle keys off scatter | `vulkan_terrain_island_run.cpp:339-341` | reads `groundCoverActive()` (active config, 6.4) |
| C12 | scatter inputs | `VegetationAdapter.cpp:650-664` (block LOD), `:668-681` (movers), `:352-377` (occupancy), seed `mapSeed`, biome schemas | shared placement inputs (5.3) |
| C13 | `vk_vegetation_ground.h` shared ground-lighting layout | 5 islands | must not move |
| C14 | stock-atlas exclusions, shader tree detection, bit 64 two meanings on `tree-look-9` | `texture_assets.cpp:321`, `color_prop_tier1.vert`, `.frag:349` vs `.vert:159` | engine-side policy fields (6.5) |
| C15 | editor forest tool + helpers | `editor/forest.cpp`, `EditForestDlg.*`, `spawn_tree_clear.h`, `tree_texture_bindings.h`, `mc2PeekStaticPropTreeCanopy` | allowed engine edges (T8) |
| C16 | **editor picking reads `getRadius()`** (new in v3; neither R2 review named it) | `editor/EditorObjectMgr_pick.cpp:28,76,88,171` | T1 names it: Remastered trees pick by the stock radius in the editor, exactly as buildings have since `397053dff` (`pickFloor` still applies) |
| C17 | mod tree records apply in Classic | `model_override_registry.cpp:330` suppresses only `data/model_overrides` tree records when Updated Trees is off; mod records (`mods/modern-tree-pack-v1`) apply | T1 config M-classic; tri-state trees (6.4) |
| C18 | the tree-maker `Pack` never reloads | function-local `static const Pack` (`model_override_registry.cpp:354`); `reloadForModLayers` (`:466`, called from `mainmenu.cpp:110`) resets only the registry | content reload in `MissionLoadSequence` B0 (6.1, T7) |

The `.vpb` scatter cache key includes the exe build identity (`VegetationAdapter.cpp:158-172`, used at `:280-284`), so
proofs compare decoded population bytes, never the cache key. Owner 12-05 22:40: `data/vegetation` ships, tree models
and `.vpb` caches do not.

### 3.5 The two tree LOD selectors (new in v3)

| | Actor selector `TreeAppearance::selectActiveLOD` | Batcher route |
|---|---|---|
| Site | `bdactor_tree.cpp:724-770`, run from tree `update()` and `touch()` (`:407`) | `gos_static_prop_batcher_shadow.cpp:183-300` (`VKIsl.Props.MainFeed.LODRoute`) |
| Metric | world distance from the eye to the tree position | projected distance: clip w over the clip-y row length, scaled to a 2160-line reference (`:196-201`, `propLodProjectedDistance`); zoom- and resolution-normalised |
| Classic | stock `.fit` `lodDistance[]` per LOD (`:746-750`) | trees not in an LOD group |
| Remastered | 0 or the last registered LOD, switch at `s_impostorDist=800` with +-8% hysteresis (`:733-755`) | per group distances; static store: no hysteresis, dual submission with dither inside +-8% (`kBand`, `:195`), else `exactTier`; dynamic submissions: `propLodAdvance` with hysteresis |
| Output | `activeLOD` -> the recipe marked visible (`markVisible(staticReg[activeLOD])`) and `setRtTreeRecipe` | the typeID each instance is drawn with; shadows use the group's shadow member (`mapload.cpp:579-581`, `min(2, count-1)`) |
| Dead parts | the `x5` push (`bdactor_type.cpp:737-738`) applies only under Updated Trees, but `lodDistance[]` is read only on the Classic branch (`:749`), so it never takes effect. Buildings' own `x5` (`:237`) is live and out of scope | - |

How the two interact under Remastered (which recipe reaches the batcher when `activeLOD` is not 0) is not settled by
reading. T0b dumps it (`activeLOD` histogram beside `[TREE_LOD_STATS]` on a scripted path), and T6 decides the
authority from that dump.

## 4. T1: pin the tree sim radius to the stock shape (mirror of `397053dff`)

**Scope matches the running lane `claude/veg-t1-1`** (R2 Opus change 1). Files: `mclib/bdactor.h`,
`mclib/bdactor_tree.cpp`, a new unit test, `tests/callers_allowlist.json` entries, and a short `docs/stock-tree-gameplay.md`
(or a "Trees" section in `docs/stock-building-gameplay.md`). Nothing in `objmgr_update.cpp`, `pilot_drive.cpp`,
`terrobj.h` or the batcher changes.

**Finding (verified at `d7780a56d`).** With any tree render override (a tree-maker chain, a `data/model_overrides`
tree record, or a mod tree record), three places put render geometry into the sim radius:
1. `TreeAppearance::init` clones the render shape (`getTreeRenderShape(0)->CreateFrom()`, `bdactor_tree.cpp:68`) and
   computes `OBBRadius` from that clone's box (`:97-141`);
2. `setObjStatus` re-clones the render shape (`:222`);
3. `setObjectParameters` raises `OBBRadius` to the chosen chain's extent (`:291`).

`getRadius()` = max(`OBBRadius`, `treeShape` extent) (`bdactor.h:829-833`) reaches every LOS call through
`getAppearRadius()` (C1). So the graphics option, and in Classic any mod tree pack (C17), changes a sim input.

**Change (mirror of buildings).**

| Building fix `397053dff` | Tree mirror |
|---|---|
| `BldgAppearance::init` computes `OBBRadius` from a temporary `getBldgCollisionShape(0)->CreateFrom()` when a render override exists (`bdactor.cpp:380-384`) | `TreeAppearance::init` computes `OBBRadius` from a temporary `getTreeCollisionShape(0)->CreateFrom()` (`bdactor.h:673`) when a render override or chain exists; otherwise the code path is untouched |
| `BldgAppearance::getRadius` reads `getBldgCollisionShape(0)` (or `bldgDmgShape` when destroyed) when an override exists (`bdactor.h:484-494`) | `TreeAppearance::getRadius` reads `getTreeCollisionShape(0)` (or the stock `treeDmgShape` when destroyed or disabled and the type has one) when an override or chain exists; the no-override formula is unchanged |
| render clone stays render | `treeShape` (the instance clone) stays the render shape for raster, the CPU angular cull (`:345-347`), registration and the pilot camera; a comment at the member and a `tests/callers_allowlist.json` rule say that sim code never reads it |
| - | delete the `OBBRadius` raise at `:291` (the chain pick stays) |
| `docs/stock-building-gameplay.md` consumer table | the same table for trees: LOS readers (C1), editor picking (C16, intended), CPU cull and pilot camera (render, unchanged), `markLOS` (`:638`, already stock) |

**Proof (all deterministic; no pixels needed for the sim claim).**
1. Unit test `test_tree_sim_bounds` on synthetic stock and render shapes: `getRadius()` equals the stock-derived value
   with no override, with a chain, with a single-GLB record, and destroyed; the render clone's extent is unchanged.
2. **D vs R `[SIMID v1]` stream equality** (`code/sim_identity.cpp:404-424`): the same mission and a scripted attack
   order on a tree (force fire at a tree), run in D (Classic, no pack) and R (Remastered + pack). After T1 the streams
   are byte-equal. Before T1 they are expected to differ; the lane records the first differing frame as evidence that
   the probe can see the leak. If no scripted force-fire-at-tree path exists, the lane adds a `[TREE_LOS v1]` probe
   (target id, extent radius passed to `lineOfSight`) gated by a diag tag and compares that instead.
3. **Config split.** **M-remastered** = R + `mods/modern-tree-pack-v1`: SIMID equal to D. **M-classic** = D +
   `mods/modern-tree-pack-v1`: this is the one **intended sim change**. Today the mod's render extent reaches LOS in
   Classic; after T1 it does not. The handback names it and shows M-classic SIMID equal to D (no mod) after the step.
   This follows the building precedent ("explicit mod override records keep their render-only contract",
   `docs/stock-building-gameplay.md`).
4. D pixels: no change is expected (with no override the code path is untouched); one capture per pose at the T0c
   self-floor, once T0c exists, or one owner-install capture before then (non-sim render path unchanged).

## 5. The boundary (decision kept from v2, narrowed)

### 5.1 Decision

```
                 owner-facing "Vegetation": one options group, one content story, one manifest
                                     |
   +---------------------------------+---------------------------------------------+
   | mc2_vegetation (CPU-only static lib; grows from GameAdapters/vegetation_*.h)   |
   |   trees: pack readers (legacy formats), species groups, variant pick,          |
   |          semantic policy values, render variation rules, slot-layout validation |
   |   ground: placement math shared by cover and rocks (noise, clumps, budget,     |
   |          hard surface, population cache digest)  -- exists today               |
   |   includes: RenderCore contracts + std only. Unit-tested headless.             |
   +-------------------------------------------------------------------------------+
        ^ data in, values out                                ^ pure helpers
        |                                                    |
   tree adapter (mclib, stays):                        GroundScatter (engine feature):
   GLB import, scale to stock, SlotMetrics,            shared lifecycle + inputs + per-view params;
   maps semantic values to batcher fields/bits;        TWO generators (cover cards, rock meshes),
   TreeAppearance = the actor                          TWO GPU passes in vulkan_vfx_island.cpp
        |
   GpuStaticPropBatcher (unchanged mechanism; reads named fields, not "is tree")
```

### 5.2 Why (changes from v2 in bold)

- ARCH-VERDICT (2026-07-30, consistent with, not cited as current): unify data, policy and kill-switches; never unify
  dispatch or shading.
- Vulkan stays out of the library. The scatter GPU state and pipelines stay in the VFX island.
- **The library produces semantic values, not renderer bits** (R2 Astra). `castsRtShadow` (bool), `materialClass`
  (enum), `remasterMaterial` (bool) come out of the library. The adapter maps them to `kMaskTree`, instance bit 64 and
  `finalize_textures` classes. Renderer bit layouts never cross into the library.
- **The library never sees a GLB.** The adapter imports the mesh and passes post-import `SlotMetrics` to a pure
  `validateSlotLayout()` (6.3).
- **Ground cover content stays with GroundScatter, not in the tree library.** v2's `GroundCoverContent` in the library
  re-tangled trees and scatter (R2 Astra). Trees and cover share only the biome palette data files, which both read.
- GLB import stays in the adapter; the actor stays an actor; trees get no `cull`/`submit` no-ops.

### 5.3 Surfaces

```cpp
// Vegetation/ (target mc2_vegetation, namespace mc2::vegetation; GameAdapters/vegetation_*.h move here in T5)
namespace mc2::vegetation {
enum class TreeSource : uint8_t { Stock, ModRecordsOnly, Remastered };   // active, latched at load (6.4)
enum class SlotKind   : uint8_t { Mesh, Proxy, Impostor, Unused };
struct SlotMetrics { SlotKind kind; uint16_t shapeNodes; uint32_t tris; float switchDistPwu; };
struct SlotVerdict { bool ok; int firstBadSlot; const char* reason; };
SlotVerdict validateSlotLayout(std::span<const SlotMetrics>);           // pure; 6.3

class TreeContent {                                // one per content load; reloaded by MissionLoadSequence B0
public:
    explicit TreeContent(const ContentView&);      // merged VFS layers (mount order), read-only
    TreeSource source(bool remasteredRequested) const;
    SpeciesGroup resolveSpeciesGroup(StockTreeKey, MissionId) const;
    const Variant& pickVariant(const SpeciesGroup&, float x, float y) const;   // bit-exact with chooseTreeMaker
    TreePolicyValues policyFor(const Variant&, int slot) const;                // semantic values (6.5)
    RenderVariation variationFor(const Variant&, float x, float y) const;      // identity until the look track
};
}
```

GroundScatter (engine, `GameAdapters/`) owns: `load(const ActiveConfig&, const PlacementInputs&)`, `flush(view)`,
`unload()`. `PlacementInputs` is built once per load: terrain classify, hard-surface coverage, MissionMap occupancy,
forest mask, `mapSeed(terrainName)`. The cover generator and the rock generator both read it. LOD math stays in
`RenderCore/PropLodState.h`. There is no `activeLod()`.

## 6. Mechanics

### 6.1 One `MissionLoadSequence`

One function, called by `Mission::init`, the quickload restore and both editor load paths. Each caller supplies only
its object step. The barriers run in one order everywhere:

```
MissionLoadSequence::run(caller, objectStep)
  B0 begin      latch ActiveConfig from the requested options (6.4); reload tree content if the mod layers changed (C18)
     objects    caller-specific: object load / save restore / editor object load + primeAll
                (TreeAppearanceType::init, registration, forest-mask producer: unchanged sites)
  B1 geometry   GameAdapters::StaticProp::finalizeGeometry(); GpuMechBatcher::finalizeGeometry()
                assert: no tree registration after this point
  B2 lights     eye->primeActiveLightsForPrewarm(); prewarmStaticPropLightBakes
  B3 casters    static shadow caster set (game: buildStaticShadowCasterSet; editor: its own set builder)
  B4 ground     GroundScatter::load(active, inputs)  -- cover + rocks; VFX pipelines ensured here if cover/rocks active
  B5 sun        sky number; gos_SetTerrainLightDir(sun); GpuStaticPropRegistry::bakeForestOcclusion(sun)
  end           T0b dumps: [VEG_REG v1], forest-bake hash, population hash, activeLOD histogram seed
per frame       GroundScatter::flush(view); batcher LOD route; cut detection (6.2)
unload          GroundScatter::unload(); mission-scoped state dies here
```

- `onContent` and `onTreeTypeInit` from v2 are plain calls inside the object step, not hooks.
- Caller differences are data. The editor passes `nullptr` for `GameMap` (biome view), as today.
- **Quickload gap.** B5 is missing from quickload and from the editor TGA path today (3.1). T0b adds the bake call to
  quickload as a one-line fix, proven by the bake hash (fresh load == quickload of a save made at that load). T4 then
  folds every caller into the sequence.

### 6.2 Per-view LOD parameters, units, cut detection, the two selectors

Units used everywhere in this doc and the code it asks for:
- **wu**: MC2 world units (the `position` space of `TerrainObject`).
- **pwu**: projected world units, the batcher's tree LOD metric (`propLodProjectedDistance`: the distance at which a
  90-degree lens at 2160 lines would show the same pixels per wu). Tree switch distances are pwu.
- **px**: pixels at the capture resolution, used only by look metrics.

```
struct ViewLodParams {            // per ViewClass {Tactical, Chase, Cockpit}; the Tactical row reproduces today exactly
    float   coverMaxDistWu;       // ground cover drawn within this radius (Tactical: unused; tactical keeps the s_blockMeta rule)
    float   coverDensity;         // fraction of the LOADED population drawn, by stable per-instance hash (Tactical 1.0)
    float   farRepMinDistPwu;     // a Proxy/Impostor slot is never chosen nearer than this (0 = no clamp; Tactical 0)
    uint8_t shadowFromLod;        // shadow slot = max(slot, shadowFromLod) (Tactical 2 == mapload :579)
};
```

Removed from v2, with the reason:
- `lodScale`: the metric is already zoom- and resolution-normalised (`:196-201`); a per-view scale is mostly
  redundant, and a tree-only scale would re-add tree branching to `PropLodState`.
- `lodFadeFraction`: the fade exists (`kBand=0.08`, so a 16% band, dual submission with complementary dither). The look
  study's target ">= 15% of the switch distance" is met for static-store trees today. Dynamic submissions have no
  fade, which is named, not changed.
- The `x5` push: dead for trees (3.5). T6 deletes it, with a `[VEG_REG]` dump that is byte-equal before and after in
  D and R.
- `kTreeFarProxyDistance=1200` (`tree-look-9`): becomes the authored distance of the slot whose kind is Proxy (pack
  data, 6.3), not a view parameter.

Scatter in tactical keeps today's `Terrain::s_blockMeta[i].lodLevel <= 1` rule. Only Chase and Cockpit rows use
`coverMaxDistWu`. So config S tactical pixels do not change in T6, and T6 runs S to show it.

**Camera cuts** are detected from the view packets, not from a list of event sites: a cut is a change of `ViewClass`
between frames, or an eye jump larger than a threshold (provisional 200 wu per frame) in the main view packet. On a cut,
T6 resets the actor `activeLOD` deadband and bumps the `s_lodState` revision for dynamic submissions. The static store
has no hysteresis, so it needs no reset. Ground scatter has no temporal survivor state, so v2's "survivor reset" is
dropped.

**LOD view designation** is unchanged from v2: the main view selects; shadow cascades and any future PiP read its
choice.

**Authority between the selectors (T6).** Default plan, to be confirmed by the T0b `activeLOD` dump: the batcher is
the render authority for groups; the actor selector keeps its Classic branch (stock `.fit` distances) and the RT recipe
choice. When C10 lifts (RT tree shadows with GPU LODs) the RT recipe follows the batcher's choice, and the actor
selector is deleted with a dump proof. T6 does not delete anything the dump shows is live.

### 6.3 Slot layout with kinds

| Slot | Tree-maker chain (4 used) | Single-GLB record (up to 5) | Kind | Budget (`cook.py`, `tree-look-9`) |
|---|---|---|---|---|
| 0 | LOD0 | LOD0 | Mesh | 20000 tris |
| 1 | LOD1 | LOD1 | Mesh | 5000 |
| 2 | LOD2 | LOD2 | Mesh | 1000; default `shadowFromLod` |
| 3 | far rep: 64-tri 2-node proxy (`tree-look-9`), or an impostor if L2a picks it | LOD3 | Proxy (or Impostor) / Mesh | 64 |
| 4 | unused | far proxy if authored | Unused / Proxy | |

`validateSlotLayout(SlotMetrics[])` (pure, unit-tested) runs at cook time (Python mirror in `cook.py`, one rule table)
and at registration (the adapter builds `SlotMetrics` after import):
- Slot 0 is Mesh. **Every Mesh or Proxy slot that joins the batcher group has slot 0's shape-node count** (the
  batcher's pairing rule, `gos_static_prop_batcher_mapload.cpp:564-568`, which today logs `[TREE_LOD] error ...
  unusable` and ends the chain).
- An Impostor slot is not a batcher group member (it has its own draw on the impostor branch), so the node rule does
  not apply to it.
- Distances strictly increase. At most one far rep (Proxy or Impostor), and it is the last used slot.
- The kind comes from metadata, never from position: tree-maker `models.json` LOD entries and `model_overrides` `lods`
  get an optional `kind` (default Mesh). A 2-3 LOD single-GLB mod with no proxy (`modern-tree-pack-v1`) is valid and
  gets no far-rep clamp.
- Failure falls back atomically to stock for that species, with one log line.

### 6.4 Reconfigure: requested vs active config

```
RequestedConfig  (options; persisted; what the UI shows)
   trees: Classic | Remastered      groundCover: Off | Low | High      rocks: Off | Low | High      rtTreeShadows: bool
ActiveConfig     (latched at MissionLoadSequence B0; what all code reads; never changes mid-mission except Live fields)
   treeSource: Stock | ModRecordsOnly | Remastered      groundCoverLevel      rocksLevel      rtTreeShadows
```

`treeSource` is tri-state because mod tree records apply even in Classic (C17):
- Stock: Classic and no mod tree record mounted.
- ModRecordsOnly: Classic, and a mounted mod supplies tree records (today's behaviour, kept; render only after T1).
- Remastered: Remastered requested and the pack or `data/model_overrides` tree records are present
  (`updatedTreesActive()`, `model_override_registry.cpp`). The Trees row stays hidden with no pack
  (`optionsarea.cpp:852`).

| Field | Apply | Why |
|---|---|---|
| trees | NextMissionLoad | the tree VBO is immutable after B1; the row already says "Applies on mission load"; a quickload is a mission load and re-latches |
| groundCover on/off | NextMissionLoad | the population is placed at B4, and VFX pipelines are created only when cover is active (`vulkan_vfx_island.cpp:512-590`); T7 moves that creation gate from the session-wide `isEnabled()` to "active at B4" (create if missing, keep once created) |
| groundCoverLevel | NextMissionLoad | `placementStep` depends on density and `MC2_VEGETATION_MAX` (`VegetationAdapter.cpp:182-191`), whose presets differ (5M vs 10M, `QualityPresets.h:22-25`); "build High, subset for Low" is a look-track change (5.3, L-track) |
| rocks / rocksLevel | NextMissionLoad | same as cover |
| rtTreeShadows | Live if T7 shows its gate is read per frame; else NextMissionLoad | the RT gate is evaluated per frame today (`vk_rt_scene.cpp:1078-1079`); T7 proves it with a toggle test |
| per-view params | Live | parameters only |

`reconfigure(const RequestedConfig&)` returns one `Apply` **per field**. The options UI shows "applies on next mission"
per row from it. `treesEnabled()` and `groundCoverActive()` read the active config only, so nothing flips mid-mission
while Classic meshes sit in the VBO. `lowCost` keeps forcing cover off, as today.

Content reload: B0 rebuilds `TreeContent` when the mod layer set changed since the last load (C18). This replaces the
function-local `static const Pack`.

### 6.5 Named policy fields (engine-side struct; the library supplies semantic values)

| Field | Replaces or covers | Library value |
|---|---|---|
| `lodGroupKind` | `PropLodGroup.tree` | species is a tree |
| `canopy[3]` | `treeCanopy` | pack canopy dims |
| `twoSidedCards` | `isSelfLitTwoSidedCard` | material says cards |
| `textureClass` | tone/mip rules in `finalize_textures.cpp` | `materialClass` |
| `shadowFromLod` | shadow tier | per species, default 2 |
| `rtMask` | `kMaskTree` | `castsRtShadow` |
| `paintVariation` | C8 | variation rule id |
| `castsTreeObjectShadow` | C9 | bool |
| `stockAtlasSuppressed` | C14 | bool |
| `remasterMaterial` | bit 64 for trees | bool |
| `sunPolicy` | C6, descriptive only | none (engine) |

Look lanes that add a tree special case add it as a field here or leave a `// VEG-POLICY:` marker that T2 converts.

### 6.6 Cockpit and chase requirements

Kept from v2 section 6.5: the four real pilot-mode proof poses (`MC2_PILOT_MODE`, cockpit eye = mech `cockpit` node or
6.5 m, chase arm >= 8 m from the mech), bookmarks `tests/visual/bookmarks/veg_pilot_*.json`, 4096x2160, still and in
motion, plus tactical pulled-back, low angle (10-20 deg elevation) and oblique default. Named gaps for the look track:
destroyed trees draw the stock damage shape; raster prop shadows do not sway; RT tree shadows off with GPU tree LODs;
decoration trees have no collision; two-sided cards cost overdraw near the eye.

### 6.7 Budget

Owner priority (11-09): <1 ms CPU and <1 ms GPU per frame on the owner PC (XTX, 4096x2160). Provisional vegetation
ceiling: **0.5 ms GPU for trees + cover + rocks together at any pose** (Q1). Per-pose shares (trees <= 0.15-0.25 ms,
scatter <= 0.08-0.12 ms, CPU <= 0.05 ms) are working targets until L1 reports real numbers; the per-pose split is set
from L1 data, not guessed further. The known risk is cockpit-in-forest overdraw at 4K. No number in this doc is a
measurement.

## 7. Content and mods

- **No new `pack.json` yet** (Opus Q3 and Astra 6, adopted). The tree maker is still changing (`tree-look-9`'s last
  commit: `--shrink` mips). The library reads the current formats: `data/tree_maker/{models,mapping}.json`,
  `data/model_overrides/{models,conditions}.json` "tree" class, and mod copies. All are merged by the existing mount order
  (`modelOverrideMountOrder`). A unified format is written once the maker is stable, with a converter, and only if the
  owner's "How Do I add a tree" page needs it.
- What any future format must carry (from Astra 6): `conditions.json` rules, weighted mixes (72/19/9 conifer mix),
  `positiveYUp`, pivot and stock-height scale, canopy tone, card atlas and density. Add from the look study: the
  per-species variation ranges (hue, value, scale, lean) and the fir/pine mix.
- Untrusted mod content: paths are sandboxed (no `..`, no absolute paths), GLB and KTX2 decode sizes are bounded, and the
  release-guard budgets (tris, edge, bytes; `scripts/release_asset_guard.py:87-183`) run as one shared library check in
  the engine, the guard and CI.
- Determinism: `pickVariant` stays **bit-exact** with today's float-bit hash (`chooseTreeMaker`). A "safer" quantized
  hash would reshuffle every Remastered forest, which is a look change. Tree XY come from mission data, so they reload
  bit-exact. A test pins the picks for a table of (shape, mission, XY). `variationFor` uses its own hash on the same XY,
  so adding variation never changes a species pick. Render-vs-stock bounds are checked at cook time as a warning (a
  trunk wider than the stock collision radius reads as clipping in the cockpit).
- Ground-cover cache: the decoded population must be a function of (map, content set, mod stack, density level). The
  T5 proof checks that a mod-stack change misses the cache. Today the key folds in the exe identity, so it always misses
  across builds; that is wasteful but safe.

v3 changes to the list above: `variationFor` is new code, so its hash **quantizes** XY (to 1/16 wu, with -0.0
canonicalised) and is pinned by a table test; `pickVariant` stays bit-exact with today's float-bit hash (rejecting a
quantized pick hash, Appendix A, A-7b). Release-guard budgets move into one data file, `data/vegetation/budgets.json`,
read by the engine check, `release_asset_guard.py` and CI (R2 Astra m1). The ground-cover cache test is a T5 proof.

## 8. Proof kit

| Instrument | What | Pass rule |
|---|---|---|
| Sway freeze (T0a) | `mc2::animationsFrozen()` also zeroes the tree sway clock at both readers: raster `u.sway[0]` (`vulkan_color_prop_island.cpp:2511-2512`) and RT (`vk_rt_scene.cpp:1077`). Today the freeze stops scatter time (`gamecam.cpp:892`) and gait only | two frozen captures of a swaying forest are pixel-identical |
| D-vs-R `[SIMID v1]` (T0a) | the T1 proof harness, kept as a tool | byte-equal streams (L4 runs it again) |
| `[VEG_REG v1]` (T0b) | at the end of `MissionLoadSequence`: `s_lodGroups`, `s_lodMembers` (incl. the shadow member), a **canonical-field** hash of each type's hot blob (fields hashed by name and value, not raw struct bytes; R2 Astra M6), policy fields, RT masks, chain pick per tree XY, `[TREE_LOD]` lines, decoration count | byte-identical (sorted, no pointers or times) |
| Forest-bake hash (T0b) | hash of recipe flags 8..31 over tree recipes after B5 | fresh load == quickload == editor PCV, per mission |
| Population hash (T0b) | decoded scatter population after B4, per generator | byte-identical across a refactor |
| `activeLOD` histogram (T0b) | per-tree `activeLOD` beside `[TREE_LOD_STATS]` on a scripted dolly | input for T6's authority decision |
| Deterministic counters | `[TREE_LOD_STATS]`, batch/draw counts, `VEG_SUMMARY`, `[STATIC_LIGHT_ZERO v1]` | equal; light check below |
| Light check, both modes | (a) eager: `MC2_GPU_CULL_STATIC_EAGER_LIGHT_BAKE=1`, `STATIC_LIGHT_ZERO` reaches 0; (b) **non-eager (the shipping default)**: the steady-state value equals the pre-step value, and zero black trees at P1/P2 after 600 frames | both hold; eager alone hides shipping-default black trees (R2 Astra M6) |
| Pixel A/B with self-floor (T0c) | `tools/visual_verify/ab.py` per bookmark: A-vs-A floor with animations frozen (T0a) | a bookmark is usable only if its floor is under the **ceiling** (FLIP mean <= 0.010, p99 <= 0.10, provisional; T0c sets final values from data); a step passes if mean <= floor_mean x 1.25 + 0.002 and p99 <= floor_p99 x 1.25 + 0.02 |
| Config matrix | **D** Classic, cover off; **R** Remastered + pack; **S** cover on; **K** rocks on (after the rock merge); **M-classic** D + `modern-tree-pack-v1` (sim change named in T1); **M-remastered** R + the same mod | each step runs the configs it can affect, plus D |
| Lifecycle smoke | load -> save -> quickload; A -> B -> A; editor PCV and TGA; option toggled between save and quickload | dumps and bake hash equal where stated; no validation errors |
| Perf (L1, L3, and T2/T5/T6) | section 10.5 method | section 10.5 |
| Look metrics (L-track) | crop-mask luma/saturation with a **tree-ID mask export** (a diag-tagged debug output from the batcher's `GpuStaticPropPopulation::Tree` recipes; built by look lane 1 step 1) | reported per gap; the owner decides |

Dump and probe output is gated by diag tags (`mc2_diag::tagRequested("VEG_REG")` and similar), never by new env
gates.

## 9. Steps and schedule

### 9.1 Steps (each: one commit or one flag, revertable, proof named)

| # | Step | Touches | Proof |
|---|---|---|---|
| **T1** | sim radius pinned to stock (section 4). **Lane `veg-t1-1`, running tonight** | `bdactor.h`, `bdactor_tree.cpp`, unit test, `tests/callers_allowlist.json`, doc | `test_tree_sim_bounds`; D-vs-R SIMID equal; M-remastered equal to D; M-classic change named; D pixels unchanged |
| **T0a** | tree sway freeze (raster + RT) + the D-vs-R SIMID harness. **Same lane, tonight** (R2 Opus change 6) | `vulkan_color_prop_island.cpp` (sway clock, 2 lines), `vk_rt_scene.cpp` (sway clock, 2 lines), SIMID script/tool | two frozen captures identical; SIMID tool self-test (D vs D equal) |
| T0b | log-only dumps (`[VEG_REG]`, forest-bake hash, population hash, `activeLOD` histogram) + **quickload `bakeForestOcclusion` one-line fix** | batcher mapload (log), registry (log), `VegetationAdapter` (log), `bdactor_tree.cpp` (log), `saveload_load.cpp` (1 line) | two runs of one build: dumps identical; bake hash fresh != quickload before the fix, == after; R-vs-D dump differs where trees differ (it sees trees) |
| T0c | self-floors: bookmarks (tactical, pilot P4 poses, look P1-P8), floors under D, R, S, ceiling check | `tests/visual/bookmarks/veg_*`, `ab.py` (ceiling + epsilon rule) | floors recorded; any bookmark over the ceiling is fixed or dropped |
| T2a | named policy fields in place, batcher half | `mapload.cpp`, `gos_static_prop_batcher_shadow.cpp`, `_submit.cpp`, `finalize_textures.cpp` | `[VEG_REG]` identical in D, R, M-classic, M-remastered; LOD unit tests unchanged; pixel within floor in D, R; light check both modes |
| T2b | policy fields, stock-atlas + RT half | `texture_assets.cpp`, `vk_rt_scene.cpp`, `bdactor_type.cpp` | as T2a |
| T3 | tree content library (`Vegetation/`, `mc2_vegetation`): pack readers, `resolveSpeciesGroup`/`pickVariant`/`policyFor`/`variationFor` (identity)/`validateSlotLayout`; **a CMake target that links only RenderCore + std from day one** (R2 Astra m4) | new lib, `model_override_registry.cpp` (tree half), `bdactor_type.cpp`, `cook.py` (slot table), `release_asset_guard.py` + `budgets.json` | `test_veg_species_resolve` from the pre-step binary's chain picks in three installs (no pack, pack, pack + mod) incl. single-GLB + `conditions.json`; `test_veg_slot_layout` (incl. a 1-node impostor exempt, a 2-LOD mod valid, a node mismatch rejected); `[VEG_REG]` identical in D, R, M-*; Python tests |
| T4 | `MissionLoadSequence` (6.1), all four callers | `mission_init_load.cpp`, `saveload_load.cpp`, `EditorData_terrain.cpp`, adapters | dumps + bake hash + population hash identical per caller (fresh == quickload == editor PCV); lifecycle smoke; editor smoke |
| T5 | GroundScatter: shared lifecycle and `PlacementInputs`; two generators, two passes; `GameAdapters/vegetation_*.h` move into `Vegetation/` | `VegetationAdapter.cpp`, `RockScatterAdapter.cpp`, `gos_vegetation.cpp`, terrain mottle reader | population hash per generator identical in S and K; `VEG_SUMMARY` + rock stats equal; pixel within floor in S, K, D; scatter + rock GPU zones within noise; mod-stack cache-miss test; existing `test_veg_*`, `test_rock_scatter` |
| T6 | per-view params (6.2), cut detection, selector authority, slot validation live, delete dead `x5` | batcher route, `bdactor_tree.cpp` (`selectActiveLOD`), `bdactor_type.cpp:737-738`, GroundScatter flush | unit tests (synthetic Tactical/Chase/Cockpit packets; cut reset; slot verdicts); Tactical `[TREE_LOD_STATS]` + pixels within floor in D, R, S; `[VEG_REG]` identical across the `x5` deletion; chase/cockpit captures to the owner with per-view LOD histograms (non-sim look change) |
| T7 | requested vs active config, per-field apply, tri-state trees, option rows ("Trees", "Ground cover", "Rocks"), VFX pipeline creation at B4, content reload at B0; `MC2_VEGETATION_*` stay dev overrides; **defaults unchanged** | `Gates`, `GraphicsPanelModel.h`, `QualityPresets.h`, options apply, `vulkan_vfx_island.cpp` (creation gate) | `test_graphics_panel_model`, `test_preferences`, `test_quality_presets`, `test_render_options_pin.py`; cover off->on->next load draws (no fallback); option toggled between save and quickload matches a fresh load; `[VEG_REG]` identical in D |
| T8 | boundary checker as an error | scripts, CI | green; a planted bad include fails it |

Stop conditions (unchanged): a dump not identical where the step says so, a pixel diff over the floor rule, a black
tree in either light mode, a counter change, a mod regression, or a lifecycle failure stops the extraction at that
step; earlier steps stand.

### 9.2 Lanes and order (Sonnet fleet; no cycles)

Hot-file owners (one lane at a time per row):

| Hot files | Owner until it merges |
|---|---|
| `bdactor.h`, `bdactor_tree.cpp` (sim radius) | `veg-t1-1` |
| `bdactor_type.cpp`, `tree_maker/cook.py`, tree shaders, `release_asset_guard.py` | `tree-look-14` |
| B4 call sites in `gamecam`/`mission`/`mission_init_load`/`saveload_load`, VFX island rock pass | `rock-scatter-1` refresh |
| batcher route/mapload | T2a, then T6 |

```
WAVE 0 (tonight, parallel)
  veg-t1-1  : T1 + T0a                          [running]
  veg-t0b   : T0b dumps + quickload bake fix     (log-only + 1 line; no hot file above except a log line in bdactor_tree.cpp
                                                  -> starts after veg-t1-1 merges, or rebases a 1-line log hunk)
  tree-look-14 : look lane 1 (10.4)             (depends on no T step)
  rock-scatter-1 refresh + merge decision       (depends on no T step)
WAVE 1
  veg-t0c   : T0c self-floors                    after T0a
  veg-l1    : L1 perf measurement                after T1 (needs the trees-excluded arm, 10.5)
WAVE 2
  T2a                                            after tree-look-14 merges
  L2a far-LOD bake-off (scratch, no merge)      after tree-look-14 merges; parallel with T2a
  T4  MissionLoadSequence                        after T0b AND the rock merge
WAVE 3
  T2b, then T3                                   after T2a
  T5                                             after T4
WAVE 4
  T6                                             after T2b AND L2a (far rep chosen)
  L2b scatter look (cover + rocks at bases/edges) after T5
  T7                                             after T3 AND T4
WAVE 5
  T8                                             after T3, T5, T7
  default flips (10.5)                           per system, when its gates hold
```

Dependency check: `tree-look-14` and `rock-scatter-1` wait on no T step. Every T step waits only on earlier waves or on
those two. L2a only measures (scratch build with the impostor branch as reference); if impostors win, an impostor port
lane runs after T6 on the CPU route's terms, never by merging `f882f31d0`. That breaks R2 Astra's C4 cycle: look lane 1
does not need `variationFor` (its hue/value jitter goes into the existing paint-variation site C8 behind a `VEG-POLICY`
marker), and look lane 2 needs neither T6 (the fade exists) nor T5 for the far-LOD half (L2a); only its scatter half
(L2b) waits for T5.

Each lane brief names: its step, its configs, its proofs, the hot files it owns, and the `check_conflict` call at
launch (tonight `shader-trim-props-1` also edits shader-side prop files; T0a's sway edits are two lines at the clock
sites and must be checked against it).

### 9.3 The running lane, explicitly

`claude/veg-t1-1` is expected to hand back T1 + T0a with the proofs in section 4 and the first two rows of section 8.
If it also landed Opus's log-only dumps, the orchestrator checks them against the T0b rows and shrinks `veg-t0b` to
the remainder (the quickload fix and any missing dump). If its scope differs from section 4 (for example it touched
`objmgr_update.cpp` or added a `getRenderRadius()`), that is a v2 leftover and the handback is sent back.

## 10. Turning it back on (the look track)

The extraction changes no pixels, except the named quickload forest-bake fix. Turning vegetation back on is a separate,
owner-gated track. Its levers are the module's fields, variation tables and per-view parameters. Its source is
`G:/mc2-tmp/veg-review/LOOK-STUDY.md`, copied into the repo as the vegetation look-target doc (docs/vegetation-look-target, to be added) by look lane 1.

### 10.1 Honesty first: what is sourced and what is a guess

The study found **no published tech-art breakdown** of WARNO forests or MW5 foliage. What it calls sourced is general
forest-art practice: the Eastshade forest notes, UE4 Two-Sided Foliage shading threads, and a Nexus MW5 vegetation mod
whose notes imply vanilla MW5 uses mesh LODs out to sprite/billboard LODs. **All WARNO and MW5 specifics, and every
numeric target below, are the study's GUESSES.** They are hypotheses to tune with the owner and to validate against
reference frames he points at, not requirements to hit blind. No WARNO or MW5 assets are copied or published. The owner's
MW5 shader extract at `G:/mw5_shaders` (owner 12-07 00:15) is available for inspiration only, as for the laser lane.

The study's reading of the targets (guesses):
- **WARNO.** Forests are the gameplay object (concealment), so they are drawn as dense, dark, clumped masses with a ragged
  silhouette. Edges are lighter, yellower and sun-struck. Interiors are shadowed, and the ground under the trees is darker.
  Far forests are volumetric blobs, never X cards. Per-tree seasonal colour varies. At tactical zoom the read is "the
  texture of a forest", not individual trees.
- **MW5.** Eye-level trees are real meshes with back-lit translucency. Heavy undergrowth hides the trunk bases, with
  contact AO at the bases. Distance haze desaturates far trees and lifts them toward the sky colour, which hides
  far-LOD pops. Each biome has its own palette.
- **Both.** Tree value is close to the terrain's and slightly darker, with saturation at or below the terrain's.

### 10.2 Look proof poses

Each pose is captured at 4096x2160 for the final proof (1080p while iterating), by day and at night. Each proof is a
**CLASSIC | CURRENT | NEW** triptych with the crop-mask luma and saturation numbers:

| # | Study pose | What it checks | Bookmark / source |
|---|---|---|---|
| P1 | Low-oblique tactical, 20-30 deg elevation, 80-150 m, forest edge + open field (mc2_10 conifers, mc2_01 grove) | silhouette, value pattern, edge rim, shadow clumping | new `veg_look_p1_*.json` |
| P2 | Pulled-back high, 70-90 deg, max zoom-out | massing, no X shapes, no single dark smear, LOD handoff | the existing pulled-back bookmark the study used (`mc2_01 ... 154148`, `G:/mc2-proofs/tree-look-9/out/v1_pulled*`); saved as `veg_look_p2.json` |
| P3 | Close low-angle at trunk bases and a clump (the `v2_closepalm` pose + a conifer twin) | contact AO, undergrowth, bark detail, back-light | debug/tactical camera at its lowest; new bookmarks |
| P4 | Pilot eye height walking through a forest | trunks, undergrowth hiding bases, canopy occlusion, scatter density | **real pilot mode** (6.6 poses 1 and 4; the cockpit eye is 6.5 m or the `cockpit` node, not the study's assumed 3-5 m) |
| P5 | Motion pair: 90 deg orbit + slow zoom, 3 frames each | LOD pops, shimmer, sway, no ghosting | `run_frame_sequence` on P1 |
| P6 | Night / low sun / snow (mc2_10 night, snow) | value separation, fog lift | P1/P2 variants |
| P7 | Against-sun vs with-sun (azimuth +180 deg) at one pose | translucency | P1 or P3 variant |
| P8 | Mixed distance strip: 30 m -> 150 m -> 600 m in one frame | LOD value match | new bookmark |

Per the owner's camera rule (never top-down), P1, P3, P4, P5 and P8 are the low-angle and cinematic proofs. P2 is not
allowed to stand alone.

### 10.3 Look spec and the module lever for each

All numbers are measured on masked crown pixels against adjacent bare terrain within 10 m, as sRGB luma 0-100 and HSV S.

| Gap (study rank) | Target (guess) | Cheapest technique (study; costs are estimates) | Module lever |
|---|---|---|---|
| 1 uniform dark value, no light pattern | lit-crown luma 60-85% of the terrain's, never < 35%; crown p90/p10 luma >= 2.0 (today ~1.3, estimated) | cook-time crown albedo gradient + baked AO + sky-bent normals (~0 to <0.05 ms) | pack content; `textureClass`, `canopy[3]` |
| 2 no ground contact | trunk base 15-25% darker within 1.5 trunk widths; ground ring under the crown 30-40% at the trunk, 0 at the drip line; ferns, shrubs and rocks within 2 m of bases | baked trunk-base AO; forest-floor mask darkening (~0.05 ms); scatter biased to bases and edges | forest mask (producer `objmgr_io.cpp:274`); cover generator forest-mask bias (L2b, after T5) |
| 3 no atmospheric perspective | far tree S falls to 40-60% of near by 600 m | trees use the SAME fog (distance + height) as terrain; far-LOD desaturation (~0) | shader branch read of a per-view/policy field |
| 4 even, identical massing | 0.7-1.25x scale, 0-4 deg lean, clumps of 2-5, hue +-6 deg, value +-8%, 10-20% visibly yellower/darker; fir/pine mix | placement-side hash (0 GPU) | `variationFor` (render-only, so section 4 / T1 must land first); `paintVariation`; species weights. **Clumps and gaps cannot move sim trees** (mission data, LOS, collision): density changes come only through render-only decoration trees (C5, Q4) or the owner accepting a sim change |
| 5 far LOD and shadow | no X shape from any elevation 10-90 deg; dither cross-fade >= 15% of the switch distance; last-LOD switch below 24 px crown height; luma match within 5% across a switch; clumped forest shadow, no slab | mesh LOD2 to ~400 m, then relit impostor or two-node proxy with dither (impostor ~0.1-0.2 ms at 4K, a guess) | slot kinds and the authored far-rep distance (6.3; L2a bake-off); the existing +-8% dither band (16%, already meets the target for static trees); `farRepMinDistPwu`, `shadowFromLod` (6.2) |
| 6 no translucency | back-lit foliage +25-40% luma with a yellow-green shift | wrap diffuse + transmission term (<0.1 ms); first audit why `tree-look-9`'s transmission flag did not visibly reach the palm | tree shader branch + a `TreePolicy` material field |
| 7 thin, bare trunks | base flare, lower-limb stubs; palm bark detail (owner 12-07) | tiling detail albedo+normal, distance-faded (<0.05 ms) | pack content; `textureClass` |
| 8 colour vs terrain | value/sat relation per biome (too dark against sand today; fine in snow) | palette per biome in the cook | pack content; ground cover reads the same biome palette files (5.2) |
| 9 ground scatter off | 3-8 elements/m^2 within 40 m at eye height, fading to 0 by 80-100 m with dither; rocks on 5-10% of cells | the existing GPU card system re-tuned, rocks from `rock-scatter-1` (target < 0.15 ms) | `coverMaxDistWu`/`coverDensity` per view (6.2); L2b |
| wind | trunk sway <= 0.5 deg; leaf flutter small and high-frequency; gust phase by world position; faded by 120 m; none on the far LOD; no shimmer in motion | vertex sine with cook-time stiffness (~0) | `tree_sway.glsl` parameters as policy fields; deferred by the study |

What the study rules out: per-tree dynamic AO/RTAO/SSAO, temporal accumulation of foliage (owner temporal policy),
tessellation, and per-leaf geometry shaders.

Contradictions with code that the look lanes must handle:
- The study counts on RT tree shadows ("rt-tree-shadows accepted"). At `d7780a56d`, RT tree shadows switch OFF whenever
  GPU tree LODs exist (C10). A Remastered forest gets none until that gate is resolved.
- Raster shadows do not sway (6.6). The study's "clumped shadow" target applies to the static bake and the cascades.
- The study names "no ground contact" as gap 2. Destroyed Remastered trees still fall back to the stock damage shape
  (6.6).

### 10.4 Look lanes

1. **tree-look-14 "forest-read"** (base `claude/tree-look-9`; depends on no T step):
   1. the measurement script for the 10.3 numbers with the tree-ID mask export, baselines at P1-P8, no look change;
   2. cook-side: crown gradient + AO, hue/value jitter (at the C8 site, `VEG-POLICY` marked), trunk-base AO, bark
      detail (owner 12-07: palm bark detail layer), fir/pine mix;
   3. runtime: a live check of back-light translucency, forest-floor darkening + trunk ring, tree fog parity + far
      desaturation;
   4. render-only clumping through decoration trees, within the Q4 limits.
2. **L2a far-LOD bake-off** (after tree-look-14): 64-tri 2-node proxy vs relit octahedral impostors from
   `tree-impostor-relit-1`, at P2, P5 and P8, judged on "no X shapes from any elevation 10-90 deg, no pops, luma match
   within 5% across the switch" plus measured GPU cost. The impostor branch is built in a scratch worktree as a
   reference and **not merged**. If impostors win, a port lane brings them in on the CPU route (Impostor slot kind,
   6.3) after T6.
3. **L2b ground scatter look** (after T5): ferns, shrubs and rocks biased to trunk bases and forest edges through the
   shared forest-mask input; density and fade per view; "build High, subset for Low" as a named, owner-visible change
   if adopted.

Deferred: wind detail, pilot-specific tuning, new species.

### 10.5 Gates, measured per system (trees and ground cover flip independently)

**Perf method (L1, L3).** Owner PC, RX 7900 XTX, 4096x2160, release build, animations frozen (T0a), fixed bookmark.
Warm up 300 frames, then 5 runs of 600 frames. Report the median of the 5 per-run medians and the min-max spread. A
delta counts only if it exceeds max(3x spread, 20 us). One RGP capture per arm at P1 and P4 in RGP's stable-clock
profiling mode gives the per-pass breakdown.

**Arms.** Trees have no GPU scope of their own (they are type runs inside the ColorProp main and shadow passes), so
trees are measured as differences:
- **A** Classic (D). **B** Remastered (R). **C** R with tree recipes excluded at the batcher feed (a dev-only
  diag-tagged switch added by `veg-l1`, deleted at T8 or kept as a perf tool).
- Tree GPU cost = frame GPU(B) - GPU(C), plus RGP's ColorProp and shadow deltas. Remastered-vs-Classic = B - A.
  This includes cascades, `uTreeObjectMap` and RT effects by construction.
- Tree CPU cost = Tracy `VKIsl.Props.MainFeed.LODRoute` + tree `update()`/`touch()` incl. `selectActiveLOD`, B vs C.
- Ground cover: the existing scopes `VKIsl.VegCull`, `VKIsl.Vegetation` (+ `.Depth`, `.Shade`), S on vs off; rocks:
  the rock pass scope, K on vs off.

| Gate | Trees | Ground cover (and rocks) | Evidence |
|---|---|---|---|
| L0 target | LOOK-STUDY adopted as provisional target (done) | same | the vegetation look-target doc (docs/vegetation-look-target, to be added) |
| L1 cost measured | arms A/B/C at P1, P2, P4 and the 6.6 poses | S on/off, K on/off at the same poses | numbers + RGP in the handback |
| L2 looks delivered | metrics reported per gap (1-8) at P1-P8 with triptychs | gap 9 metrics at P3, P4 | captures + metrics + a side-by-side page |
| L3 budget | trees within their share, all vegetation <= 0.5 ms at every pose (Q1), Classic unchanged | cover + rocks within their share | the L1 method on the L2 build |
| L4 robustness | zero black trees in both light modes; lifecycle smoke; mods (M-classic, M-remastered) green; D-vs-R SIMID equal | population hash stable across save/quickload; cover off->on at next load works | section 8 instruments |
| L5 owner sign-off (the real gate) | the owner accepts P1-P4 for trees, in his words | the owner accepts P3/P4 with cover | an owner-directives line |
| L6 release shape | per the owner's 12-05 ruling (no tree models ship) until he re-decides | cover content ships today | `release_asset_guard.py`, `test_deploy_tree_pack_default.py` |

Looks are never traded silently. If L3 needs a look loss, the lane names it, shows it, gives the recovery path, and the
owner decides (rules 11-27, 12-02, 12-05). Each default flip is one revertable commit per system.

## 11. Owner questions (only those that need the owner; the orchestrator takes the default if unanswered)

1. **Vegetation GPU ceiling.** Default: **0.5 ms** for trees + cover + rocks at any pose at 4096x2160 on the XTX,
   per-pose shares set from L1 data. (A cost tradeoff, so it is the owner's call.)
2. **Reference frames.** Default: the lanes use LOOK-STUDY's ranges as provisional targets. When convenient, point at
   3-5 reference screenshots of the WARNO/MW5 look you want, including one low-oblique and one eye-level frame.
3. **Release shape after sign-off.** Default: tree models stay out of the release (your 12-05 ruling); Remastered
   stays a dev/owner-install option until you say otherwise at L5.
4. **Decoration trees as the clumping lever.** They are render-only (no collision), so a cockpit mech walks through
   them. Default: allowed only inside existing forest footprints, faded out near the possessed mech in pilot views,
   reviewed at P4.

Decided without the owner, with the precedent named:
- Sim bounds: stock shape, as buildings since `397053dff`. Mod tree packs in Classic become render-only too (the one
  named sim change, M-classic), matching the building rule for explicit mod records.
- `tree-impostor-relit-1`: not merged; bake-off in L2a; you see the winner at L5.
- Rocks and cover: one options group, shared inputs, two generators; the Rocks row stays.
- Defaults while the look track runs: trees Classic, ground cover off, rocks at the rock lane's accepted default.
- Name: `mc2_vegetation` target, `mc2::vegetation` namespace (already in use).

## 12. R2 objections and resolutions

O2 = R2 Opus, A2 = R2 Astra. "Verified" = checked by this lane at `d7780a56d` (or the named branch).

| ID | R2 point | Resolution | Evidence / where in v3 |
|---|---|---|---|
| O2-F1 | v2's O-R1 premise false: no tree GPU cull record; tree CPU cull reads `treeShape` extent; only non-log reader of tree `getRadius` is `getAppearRadius`; mirror `397053dff` | adopted (verified `objmgr_update.cpp:988-998`, `bdactor_tree.cpp:345-347`); plus one reader both reviews missed: editor picking (C16), named as intended | 1, 3.4 C2/C16, 4 |
| O2-F2 | the leak is also at init clone `:68`, `OBBRadius` `:97-141`, re-clone `:222` | adopted (verified) | 4 |
| O2-F3 | "Classic byte-unchanged" false with mods (`:330`) | adopted (verified) | C17, 4 (M-classic), 6.4 |
| O2-F4 | A-4d partial rejection accepted | noted | Appendix A |
| O2-N1 | second LOD selector `selectActiveLOD`; `x5` dead under Remastered | adopted (verified `:724-770`, `:737-738`, `:746-750`); x5 is in fact dead in both modes for trees | 3.5, 6.2, T6 |
| O2-N2 | the batcher already cross-fades; static path no hysteresis; metric normalised; `lodFadeFraction` "0 == today" wrong; cut reset matters only for `activeLOD` + dynamic | adopted (verified `:195-252`, `.frag:203-213`) | 1, 6.2 |
| O2-N3 | nine hooks too many; three load sequences disagree; quickload lacks the forest bake; a T0 dump at finalize misses it | adopted (verified; found four orders incl. editor TGA, which also lacks B5) | 3.1, 6.1, T0b, T4 |
| O2-N4 | ground scatter + rocks over-promised; pure lib already exists as `vegetation_*.h` | adopted (verified headers, tests, rock includes) | 5, T5 |
| O2-N5 | "always build High, subset for Low" is a behaviour change | adopted; moved to L2b | 6.4, 10.4 |
| O2-N6 | reconfigure: requested vs available mixed, mods ignored, single Apply, cover off->on pipelines, static `Pack` | adopted (verified `:354`, `:466`, VFX `:512-590`) | 6.4, C18, T7 |
| O2-N7 | node rule misapplied to impostor; slots need kinds; units undefined | adopted | 6.2 units, 6.3 |
| O2-N8 | self-floor does not freeze trees; sway reads `scenarioTime` | adopted (verified `gamecam.cpp:892`, `color_prop_island.cpp:2511`, `vk_rt_scene.cpp:1077`) | 8, T0a |
| O2-1 | rewrite sec 4 + T1 as a mirror; drop `getRenderRadius`; SIMID D-vs-R; split M | adopted | 4, 9.1 |
| O2-2 | `selectActiveLOD` in audit, 6.2, T6; authority; cut reset; dead x5 removed with proof | adopted; the authority is decided from the T0b dump, not assumed | 3.5, 6.2, T6 |
| O2-3 | correct 6.2; shrink `ViewLodParams`; detect cuts from view-packet discontinuity | adopted | 6.2 |
| O2-4 | one ordered `MissionLoadSequence`; T0 dumps after the bake, fresh vs quickload | adopted | 6.1, 8, T0b |
| O2-5 | rescope T5; seed lib from existing headers; always-High to L-track; T7 reconciles with `QualityPresets` owning `MC2_VEGETATION_MAX` | adopted | 5.3, 6.4, T5, T7 |
| O2-6 | T0 routes sway through the freeze gate; D-vs-R SIMID in L4 | adopted; this is the tonight lane's T0a | 8, 9.1, 10.5 L4 |
| O2-7 | L1: no tree-only GPU scope; arm deltas x3 + RGP; CPU includes `selectActiveLOD` | adopted, with 5 runs and a fixed noise rule instead of 3 | 10.5 |
| O2-8 | slot kind + per-kind validation; `farRepMinDist` units | adopted | 6.2, 6.3 |
| O2-9 | tri-state trees, per-field Apply, cover NextMissionLoad, Pack reload owned by content load | adopted | 6.4 |
| O2-10 | do not merge `tree-impostor-relit-1`; bake-off | adopted (verified 1258 behind; `git cherry` shows all 14 unique; `f882f31d0`) | 10.4 L2a |
| O2-P | parallelism: T1 + T0a tonight; T0b after freeze; look lane step 1 parallel; T2-T4 after tree-look-14; T5 after rocks | adopted-modified: T0b (dumps) does not need the freeze, only T0c (self-floors) does; T4 also waits for the rock merge (shared B4 sites) | 9.2 |
| O2-G | L1/L3 need change 7; L2 = metric reported per gap; L5 the real gate; 0.5 ms provisional; cockpit-in-forest overdraw risk | adopted | 6.7, 10.5 |
| O2-Q | owner-question answers 1-9 | adopted as orchestrator defaults; Q list cut to 4 | 11 |
| A2-R1a | boundary partial: module encodes `rtMask`, bit 64, `finalize_textures` class | adopted: the library returns semantic values, the adapter maps bits | 5.2, 6.5 |
| A2-R1b | `slotLayout()` cannot check GLB node counts (no loader) | adopted: `SlotMetrics` from the adapter into a pure validator | 5.3, 6.3 |
| A2-R1c | 9 hooks over-corrected | adopted | 6.1 |
| A2-R1d | enables incomplete: no rocks in Config; VFX pipelines gated on `isEnabled()` | adopted (verified `:512-590`) | 6.4, T7 |
| A2-R1e | trees and scatter re-tangled via `GroundCoverContent` | adopted: removed from the library | 5.2 |
| A2-C1 | dither cross-fade impossible on a single-LOD batcher; needs dual submission | **rejected (answered by code)**: the batcher already submits both LODs in the band with complementary dither (`gos_static_prop_batcher_shadow.cpp:244-250`, `fogRGB.w = -/+(2+blend)`; `color_prop_tier1.frag:203-213`); trees do not dissolve into holes | 6.2 |
| A2-C2a | VFX pipelines only when `isEnabled()`, so off->on hits missing pipelines | adopted | 6.4, T7 |
| A2-C2b | always-High wastes load/VRAM; Low streams all High unless prefix-sorted | adopted-modified: always-High is dropped from the extraction (O2-N5); a prefix-sorted population is the named mechanism if L2b adopts it | 6.4, 10.4 |
| A2-C3a | quickload re-runs only `missionLoaded`, not finalize | **rejected as a fact** (`saveload_load.cpp:855-856` calls both finalizes; verified); the real gap is the missing forest bake (O2-N3) | 3.1, 6.1 |
| A2-C3b | one scalar Apply; no requested vs active latch; trees flip mid-mission | adopted | 6.4 |
| A2-C4 | schedule cycle (look lanes need T3/T5/T6; impostor kill/keep first; T1-T3 before tree-look-14) | adopted-modified: the cycle is broken by facts, not by reordering: look lane 1 uses the C8 site instead of `variationFor`, the fade exists so no T6 dependency, far-LOD is a scratch bake-off (L2a); only L2b waits for T5. T2/T3 stay after tree-look-14 because they share hot files | 9.2 |
| A2-C5 | `slotLayout` cannot see GLBs; "last slot = far rep" misclassifies 2-3 LOD mods; node rule rejects 1-node impostors | adopted: explicit kinds in metadata, Impostor exempt, no far rep is valid | 6.3 |
| A2-M1 | budget misses RT tree shadows, cascade isolation, `uTreeObjectMap`, scatter compute; 3 unlocked runs are noise | adopted: arm deltas include all of them by construction; 5 runs, median, spread rule, RGP stable clocks | 10.5 |
| A2-M2a | T1 audit: TREEBUILDING overrides same leak? | **rejected**: `BldgAppearance::getRadius` was pinned by `397053dff` (`bdactor.h:484-494`, verified) | C4 |
| A2-M2b | shadow caster set, CPU frustum cull, picking read `getRadius`/`OBBRadius` | adopted-modified: caster set does not read it (verified `objmgr_io.cpp`); CPU cull reads the render extent and stays; game picking skips trees; **editor picking does read it** (C16, intended) | 3.4, 4 |
| A2-M2c | pilot_drive reads the box; keep an AABB query, not a scalar | adopted: T1 leaves `pilot_drive` untouched | C3, 4 |
| A2-M2d | swapped `treeShape` is a trap for direct sim readers | adopted: member comment + `tests/callers_allowlist.json` rule | 4 |
| A2-M2e | render radius needs a scale envelope for variation | adopted-modified: no render radius exists after the rescope; when `variationFor` scales trees, the CPU angular cull's extent must include it (look-track item) | 6.6 gaps, 10.4 |
| A2-M3 | hooks scattered; `onContent` fails on tree-less missions; editor sites; re-entrancy | adopted: one sequence, content load at B0 regardless of trees, editor callers included | 6.1 |
| A2-M4 | rocks merged into GroundScatter is wrong; share a helper + lifecycle; separate passes | adopted (same as O2-N4) | 5, T5 |
| A2-M5a | `ViewLodParams` cannot express x5 or the fixed 1200 | adopted-modified: x5 is dead for trees (deleted in T6); 1200 becomes Proxy-slot data | 6.2, 6.3 |
| A2-M5b | tree-only `lodScale` re-adds tree branching; mixed units | adopted: `lodScale` dropped; units defined | 6.2 |
| A2-M5c | radial `coverMaxDist` changes tactical scatter pixels; config S missing in T6 | adopted: tactical keeps `s_blockMeta`; T6 runs S | 6.2, T6 |
| A2-M6a | self-floor needs a ceiling + epsilon | adopted (provisional numbers) | 8 |
| A2-M6b | hot-blob raw hash breaks on layout change | adopted: canonical-field hash | 8 |
| A2-M6c | eager light bake hides shipping-default black trees | adopted: both modes | 8, 10.5 L4 |
| A2-M6d | L2 metrics need a tree-ID/depth mask | adopted: built by look lane 1 step 1 | 8, 10.4 |
| A2-M6e | L2/L3/L5 bundle trees + cover | adopted: per-system gates | 10.5 |
| A2-m1 | shared budgets as data | adopted: `data/vegetation/budgets.json` | 7 |
| A2-m2 | `variationFor` hash: quantize, canonical -0.0 | adopted (it is new; `pickVariant` stays bit-exact) | 7 |
| A2-m3 | T3->T5 handoff; split T2 | adopted: cover content left the library; T2a/T2b | 5.2, 9.1 |
| A2-m4 | CMake target isolation from T3; name the dump gate | adopted: target from T3; diag tags | 8, T3 |
| A2-m5 | define or drop the scatter survivor reset | dropped (no temporal scatter state) | 6.2 |

R2 points rejected, in short: A2-C1 (the batcher already dual-submits with dither), A2-C3a (quickload does re-run
finalize), A2-M2a (tree-class buildings were already pinned by `397053dff`). Everything else was adopted, some
modified as shown.

## 12a. R3 closure (VEGETATION-06.1, 2026-12-10)

Status after R3: **design closed, GO**. The R3 Opus review (Astra R3 timed out and was not retried) is preserved verbatim
in Appendix B. The text above is the v3 record of 2026-12-07; its "tonight", "running" and "no commits yet" wording is
**historical**, and sections 9.2 and 9.3 are superseded by this section. The current module scope is **ground rocks and
ground cover** (owner 12-07: "forget TREES. Do the GROUND ROCKS first, then maybe vegetation (grass)"); tree-look work is
parked and appears only where it constrains the boundary.

Evidence classes: **CODE** = on origin/main, file:line checked 2026-12-10 at `41ceed370`; **RECEIPT** = a recovered proof
or review, not rerun here; **OBLIGATION** = runtime proof still owed, assigned. No absent proof is marked passed.

| R3 fix | Disposition | Class | Continues in |
|---|---|---|---|
| 1. veg-t1-1 landed (`022ce5de9`, 13 files); rock refresh must start from the merged tip; hot-file table stale | T1/T0a/T0b-dump code is on main: `objmgr_io.cpp:1595-1649` `[TREE_BOUNDS v1]`/`[TREE_LOS v1]`, `gos_static_prop_batcher_finalize.cpp:774` `[VEG_REG v1]`, `sim_identity.cpp:404` `[SIMID v1]`. Row 1 of the 9.2 hot-file table is retired. Rock work starts from current origin/main, never from `rock-scatter-1` `a6f096718` (reference only; its adapter is absent from main). B4 call sites (`saveload_load.cpp`, `mission_init_load.cpp`) belong to VEGETATION-06.2 until it merges | CODE | VEGETATION-06.2 |
| 2. tree-look-14 is not "tonight"; waits on tree-look-13 and a clean conflict check vs shader-trim-props-1 | Obsolete as scheduling: tree look lanes are parked by the 12-07 scope. If revived: launch only after tree-look-13 hands back and `check_conflict` vs any lane on `color_prop_tier1.*` is clean. 9.2 WAVE 0 is historical | doc | tree look track (parked) |
| 3. T0b mostly done; remainder = quickload bake fix, activeLOD histogram, population hash; fold into T0c | Quickload bake fix is **CODE**: `saveload_load.cpp:865-871` sets terrain sun, dumps `[VEG_REG]`, calls `bakeForestOcclusion` (same barriers as `mission_init_load.cpp:1084`). Open **OBLIGATION**: activeLOD histogram, population hash, measured fresh==quickload bake-hash equality; canopy is set only for override tree records (`mapload.cpp:624-632`), so the loss shows only in R and M-remastered and must be proved there | CODE + OBLIGATION | tree-proof follow-up (T0b/T0c) |
| 4. T1 cross-run proof gap; missing callers rule and doc; name the presentation-status timing | `docs/stock-tree-gameplay.md:20-21` names it: `getRadius` keys off presentation `status`, not `simStatus_` (same timing as Classic). `[TREE_BOUNDS v1]` sim column and `[SIMID v1]` exist. `tests/callers_allowlist.json` holds tooling exemptions only; it is **not** a tree sim-access guard and no guard is claimed. Open **OBLIGATION**: sim_hash equal D/R/M-remastered across runs, SIMID D-vs-R trace diff on a scripted mission | CODE + OBLIGATION | tree-proof follow-up |
| 5. C19: `markTerrain` writes forest flag and per-cell LOS height from the render shape (editor save `EditorData_save.cpp:281`, `SPECIAL_FOREST`) | **CODE**: `bdactor_tree.cpp:555-575` measures `treeShape[0]` (stock) when `hasTreeRenderOverride()`, mirroring `markLOS` and the building rule. Open **OBLIGATION**: editor save Remastered on vs off byte-identical cell data | CODE + OBLIGATION | tree-proof follow-up |
| 6. veg-l1 in wave 1 is wasteful; defer or fold the arm-C switch into tree-look-14 step 1 | Deferred. L1 (trees-excluded arm) is look-track and trees are parked. The ground-scatter equivalent is VEGETATION-06.2's Tracy-zone check (module Off reads 0) | doc | VEGETATION-06.2 |

R3 errata and owner questions, closed:
- **Preset provenance.** The file is `GuiRuntime/QualityPresets.h`. Its vegetation max values at `:22-25` are 5M / 5M / 10M
  / 5M (Low / Medium / High / Potato). tree-look-9's tree LOD budget is 16000 / 4000 / 1000 / 64 tris.
- **Q1, 0.5 ms** is a target, not a gate; the owner decides cost tradeoffs, no potato limit. R3's reference figures
  (RECEIPT, not rerun): LOD2-everywhere +0.77 ms; tree-look-11 far proxy 0.995 vs cards 0.162; ground-cover cards +0.43 to
  +0.59 ms at 4K. Read 6.7 and 11.1 as "target".
- **Q2, Q3** fine as written. **Q4** tightened: decoration only inside cells the mission marks as forest (binding).
- **Launch list**: superseded. Item 1 is the tree-proof follow-up; item 2 becomes VEGETATION-06.2 and the rock items from
  current origin/main; item 3 is parked.

Interface: the 5.3 `GroundScatter` boundary now exists as the declaration-only `GameAdapters/GroundScatter.h`
(configs and per-field `Apply`, `PlacementInputs`, `ViewParams`, `load`/`flush`/`unload`, `Diagnostics`). It is
compile-checked via `VegetationAdapter.cpp`, with no definition, caller or gate. Cover and rock generators and passes stay
separate; the header holds no Vulkan state. VEGETATION-06.2 defines it.

## 13. Method and limits

Source read only, at `d7780a56d` and the named branches, with `git show` and `git grep`; no build and no run. Every
"verified" row was checked at source by this lane. The forest-bake loss after quickload is inferred from code (bake
missing, geometry re-finalized) and is to be measured by T0b. The interaction of the two LOD selectors under
Remastered is not settled by reading (3.5). The look study's numbers and WARNO/MW5 specifics are its own guesses. No
perf numbers are claimed.

## Appendix A. R1 objections and resolutions (from v2, unchanged; section references are v2's)

O = Opus R1, A = Astra R1. "Verified" means this lane checked it at `2cb05fad3` (or the named branch).

| ID | R1 point | Resolution | Evidence / where in v2 |
|---|---|---|---|
| O-E1 | `bdactor.cpp:538` is building lights-out; the tree window is `bdactor_tree.cpp:461-462/:566` | adopted (verified) | 3.3 |
| O-E2 | `RendererFeatureRegistry.h` is inventory only | adopted (verified, lines 3-8) | 3.3, 5.2 (no pass claim) |
| O-E3 | battle-benchmark has no forest | adopted (verified, 0 matches) | 3.3, 6.6 names poses instead |
| O-E4 | 8 call sites | adopted (verified) | 3.2 |
| O-E5 | registry v2 not built | adopted (verified `:77`); nuance: a whole-registry generation exists at `:282` | 3.3 |
| O-E6 | LOD counts mixed (4 chain / 5 single-GLB) | adopted (verified) | 6.3 |
| O-E7 | forest-mask producers missing | adopted (verified) | 3.1, 6.1 `onPlacementsKnown` |
| O-E8 | line numbers 737->738, 851->848 | adopted (verified) | 3.3 |
| O-C1 | tree-class building records + TREEBUILDING | adopted (verified) | 2 (A'), C4 |
| O-C2 | `tree_decorations.json` render-only trees | adopted (verified) | 2 (A''), C5, Q8 |
| O-C3 | light-row substrate; vertex lighting inside the sun-off window | adopted (verified `gate-history.md:672`) | C6; the 6.4 `sunPolicy` field is descriptive only |
| O-C4 | `bakeForestOcclusion` | adopted (verified) | C7, `onSunBaseline` |
| O-C5 | per-tree paint randomisation | adopted (verified) | C8 |
| O-C6 | tree-free shadow view + `uTreeObjectMap` | adopted (verified) | C9 |
| O-C7 | RT tree shadows off with GPU tree LODs | adopted (verified, plus `shadow_island_live.cpp:785`) | C10, 10.3 |
| O-C8 | terrain mottle reads `GosVegetation` | adopted (verified) | C11 |
| O-C9 | scatter inputs missing from Hooks | adopted (verified) | C12 |
| O-C10 | `vk_vegetation_ground.h` is shared and must not move | adopted (verified: 5 islands include it) | C13 |
| O-C11 | shipping `data/vegetation` formats + biome schemas | adopted (verified, 44 files) | 3.4 tail, 7 |
| O-C12 | editor forest tool | adopted | C15 |
| O-C13 | flag bits 2/4/64, helpers | adopted; added: bit 64 has two meanings on `tree-look-9` | C14, C15 |
| O-R1 | render shape leaks into sim (LOS); pin to stock or ask the owner | **adopted-modified**: pinning alone breaks GPU cull (`objmgr_update.cpp:194` uses the same radius), and the pilot chase camera wants render bounds | section 4, T1 |
| O-R2 | module CPU-only; GPU scatter stays in the VFX island; drop the feature-registry claim | adopted | 5 |
| O-R3 | one ground-scatter layer (veg + rocks) | adopted (verified `rock-scatter-1`) | 5.1, T5 |
| O-R4a | `.vpb` key has the build fingerprint -> prove decoded bytes | adopted (verified `:158-172,:280-284`) | 3.4 tail, 8 |
| O-R4b | `STATIC_LIGHT_ZERO` is nonzero without the eager flag | adopted (code verified `flush_tail.cpp:30-46`; the "steady 35" figure was not re-run) | 8 |
| O-R4c | ab.py has no threshold -> A-vs-A self-floor, frozen animation | adopted (verified `:786`, `anim_freeze.h`) | 8 |
| O-R4d | a default A/B proves nothing; run R and S | adopted | 8 config matrix |
| O-R4e | registration dump byte-diff | adopted | 8, T0 |
| O-R4f | deterministic counters; Tracy only for step 6 | **adopted-modified**: counters on every step; timing zones also on T5/T6 and the L-track, because the turn-on gate needs a budget | 8 |
| O-R5 | tree-look-9 node pairing, far proxy 64 tris / 1200 fixed, bit 64; impostor-relit moves LOD routing -> decide before step 4 | adopted (verified `280cbfb3c`, `:24`, `f882f31d0`); the impostor decision moves into the look track (far rep) and gates T2-T4 | 3.3, 6.3, 9, 10.3, Q3 |
| O-R6 | cockpit: real pilot poses; LOD from the main view; scatter follows the tactical block LOD; destroyed trees; per-view proxy clamp; GPU budget | adopted | 6.2, 6.5, 6.6 |
| O-R7 | drop the scaffold + forwarding headers; policy fields first, in place; step 3 not conflict-free | adopted | 9 (T2 before T3; T5 waits for rocks) |
| O-R8 | remove `activeLod()` | adopted | 5.3 |
| O-R9 | saves/mods/determinism/editor/release facts | adopted; release fact corrected (cover ships, trees do not) | 3.4 tail, 6.1, 7, 8 lifecycle smoke, 10.5 L6 |
| O-R10 | ARCH-VERDICT is 07-30 vs old code | adopted | 5.2 ("consistent with") |
| O-Q3 | defer `pack.json` | adopted | 7 |
| O-Q6 | no empty near field | adopted | 6.3 (LOD0 is the near tier) |
| O-Q7 | namespace `mc2::vegetation` | adopted (already used by `GameAdapters/vegetation_*.h`) | 5.3 |
| A-1a | the boundary bans Vulkan but absorbs GPU code | adopted (same as O-R2) | 5 |
| A-1b | GLB import must stay engine-side or need a neutral mesh IR | adopted: it stays in the adapter, no IR | 5.2 |
| A-1c | unowned tree special cases (atlas exclusions, shader detection, `uTreeObjectMap`/`treesPresent`) | adopted | C9, C10, C14, 6.4 |
| A-2a | no per-view LOD path; no camera-cut reset; no multi-view | adopted; multi-view = the main view selects, secondary views read (PiP named out of scope) | 6.2 |
| A-2b | shadows pinned to LOD2 + baked `uTreeObjectMap` without sway detach from swaying LOD0 at a 2 m eye | **adopted-modified**: the eye is >= 6.5 m (cockpit node) and >= 8 m from the mech (chase); raster shadows never sway in ANY view today (`shadow_prop.*` lack `tree_sway.glsl`), so this is a look-track item for every view, not a cockpit precondition | 3.3, 6.5, 10.3 |
| A-2c | slot count contradiction; a near tier overflows the slots | adopted: explicit layout, no near tier | 6.3 |
| A-2d | near-fade contract, overdraw at 2 m 4K | adopted-modified (distance corrected; the contract is owned by the look track) | 6.5, 10.3 |
| A-2e | the load-time proxy assert is invalid | adopted: per-view runtime clamp | 6.2 |
| A-2f | scatter is uploaded once: the dense cockpit path stalls or costs tactical | adopted: one high population, a per-view subset by hash | 6.1, 6.2 |
| A-3a | one `missionLoad` cannot hit three barriers | adopted | 3.1, 6.1 |
| A-3b | a session-once config breaks live toggles | **adopted-modified**: Trees is next-load by construction (immutable VBO; the row already says so); the rest is live | 6.1 |
| A-3c | mission-scoped pointers at session init dangle; singleton vs "no globals" | adopted: an instance `Module`; mission state dies at `onMissionUnload` | 5.3, 6.1 |
| A-3d | a single `enabled()` breaks the shipping state | adopted: `treesEnabled()` / `groundCoverEnabled()` | 5.3 |
| A-3e | policy before moving callers; audit tree-look-9 first | adopted | 9 |
| A-4a | Classic/no-pack never A/B'd until step 9 | adopted: D in every step | 8 |
| A-4b | static captures miss sway, destruction, hysteresis, fallback, RT, forest mask, save/load, reload, editor | adopted | 8 motion/destruction + lifecycle rows |
| A-4c | no scatter perf gate | adopted | T5, 8 perf row |
| A-4d | step 8 cockpit "by eye" violates the acceptance bar | **rejected in part**: Tactical stays pixel-gated and LOD choice is unit-tested, but a non-sim look change at new poses has no "before" to diff; the owner's standing rule makes his thumbs-up the proof for that (11-23); the L-track adds the study's metrics | T6, 10.3 |
| A-4e | the step 4 resolver test is circular | adopted: the table is captured from the pre-step binary across 3 installs, incl. single-GLB, `conditions.json` and a mod | T3 |
| A-5 | split trees and scatter, with zero shared code | **adopted-modified**: two units, yes; but trees and ground cover share the content story and the biome palette (colour agreement is look-study gap 8), so the library holds both content sets; there is no shared *engine* code | 5 |
| A-6 | defer `pack.json`; format losses; precedence; `.vpb` must hash the mod stack; atomic fallback; sandbox | adopted (the mod-stack cache property becomes a T5 test) | 6.3, 7 |
| A-7a | `resolveSpecies` lacks XY | adopted: `pickVariant(group, x, y)` | 5.3 |
| A-7b | the float XY hash is fragile; use a quantized stable hash | **rejected**: changing the hash reshuffles every Remastered forest (a look change); XY are mission-file floats that reload bit-exact; the pick is pinned by a test instead | 7 |
| A-7c | render trunk vs stock collision mismatch | adopted as a cook-time warning | 7 |
| A-8 | drop `MC2_BUILD_VEGETATION=OFF` + the null module | adopted | 1, 9 |
| O-Alt | A (ownership only) / B (two units) / C (postpone) -> B built on A | adopted | 5 |

## Appendix B. R3 Opus review, verbatim (source: G:/mc2-tmp/veg-review/R3-opus-review.md, review of v3 d10956838)

# R3 Opus review of v3 (d10956838): GO with fixes (Astra R3 timed out; not retried)

Rejections C1/C3a/M2a hold; spot-checks hold. Small errors: QualityPresets.h is in GuiRuntime/; tree-look-9 presets budget 16000/4000/1000/64.

Fixes (schedule/lane-level):
1. 9.2 assumed veg-t1-1 had no commits; it landed 022ce5de9 (13 files: mission_init_load.cpp, saveload_load.cpp, objmgr_io.cpp, gos_static_prop_batcher_finalize.cpp, gos_static_prop_registry.h, vk_rt_scene.cpp, vulkan_color_prop_island.cpp, bdactor.h, bdactor_tree.cpp...). rock-scatter-1 adds calls on the same lines (saveload_load.cpp after :862, mission_init_load.cpp:1067) + includes -> rock refresh must start from merged veg-t1-1 tip. Update hot-file table.
2. tree-look-14 not tonight: tree-look-13 (claude/tree-look-9, slot01) owns bdactor_type.cpp, cook.py, color_prop_tier1.{vert,frag}; shader-trim-props-1 likely touches color_prop_tier1.* -> launch tree-look-14 after tree-look-13 hands back and check_conflict vs shader-trim is clean.
3. veg-t0b mostly done by veg-t1-1 ([VEG_REG v1] finalized/loaded, [TREE_BOUNDS v1], [TREE_LOS v1]). Remaining: quickload bake fix (needs eye->sunDirection() + gos_SetTerrainLightDir, then bake, dumps reordered; replaces "No bakeForestOcclusion here" comment), activeLOD histogram, population hash. Canopy set only for override tree records (mapload.cpp:624-632) so loss only in R / M-remastered; prove in R. Fold into T0c lane.
4. T1 proof gap: [TREE_LOS] compares old vs new radius in one run; required across runs: TREE_LOS sim_hash equal D/R/M-remastered, TREE_BOUNDS sim column equal, [SIMID v1] D-vs-R trace diff on a scripted mission. Missing tests/callers.json rule and docs/stock-tree-gameplay.md. getRadius keys off presentation status not simStatus_ (same timing as D; name it).
5. NEW sim leak C19: TreeAppearance::markTerrain (bdactor_tree.cpp:577), called by editor mission save (EditorData_save.cpp:281, SPECIAL_FOREST), writes forest flag + per-cell LOS height from instance treeShape (render shape under Remastered/mod) -> persists in mission file. Mirror markLOS stock-shape path; proof: editor save Remastered on vs off byte-identical cell data.
6. veg-l1 in wave 1 wasteful (pack still changing); defer or put arm-C switch into tree-look-14 step 1.

Owner Qs: Q1 0.5 ms = target not gate (owner decides cost tradeoffs; no potato limit); show measured: LOD2-everywhere +0.77 ms, tree-look-11 far proxy 0.995 vs cards 0.162, ground-cover cards +0.43..0.59 ms at 4K. Q2 fine. Q3 fine. Q4 tighten to "inside cells the mission marks as forest".

Launch list after veg-t1-1: (1) veg-t0-2 after veg-t1-1 merges: T0b remainder + C19 + callers.json + doc + T0c (veg_* bookmarks, ab.py ceiling+epsilon); proofs: bake hashes equal fresh/quickload/editor in R + M-remastered (unequal before), editor-save cells equal, frozen captures identical, self-floors D/R/S. (2) rock-scatter refresh on merged tip (check_conflict vs shader-trim-props-1 on vulkan_vfx_island.cpp + VFX shaders). (3) tree-look-14 on tree-look-13 tip after hand-back + clean conflict check: step 1 metrics script, tree-ID mask, L1 arms A/B/C; then 10.4 steps 2-4.

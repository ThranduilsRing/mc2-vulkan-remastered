<!-- doc-status: design v2 | reviewed:2026-12-07 (R1 Opus + R1 Astra; look study folded in) | lane:veg-module-2 | base:2cb05fad3 | supersedes v1 e77d01a88 -->
# Vegetation as an engine module (design v2)

Owner words (2026-12-07): "since vegetation is currently out, can we make it a 'module?' as in, an engine module" /
"give it an opus / astra review. we want to plan this one much better" / "kick it off without me, 2-3x reviews should be
fine. we do then want to turn it back on, but we have to be smarter about the looks. I did not like the look of it. it
needs to match warno/mw5 better".

v2 revises v1 (`e77d01a88`) after two R1 reviews: Opus said "targeted REDESIGN" and Astra said "reject as designed".
Every R1 point was checked against code before it was adopted or rejected; section 11 holds the full table. The
look study (`G:/mc2-tmp/veg-review/LOOK-STUDY.md`, 2026-12-07) is folded into section 10. This is still a docs-only
milestone.

Line numbers are at `2cb05fad3` (the newest base, 2026-12-07) unless a branch is named. Three branches that touch this
area are NOT on that base: `claude/tree-look-9` (`539a2756f`), `claude/tree-impostor-relit-1` (`8a364ce0a`, base
`cdf90a609`, 12-03) and `claude/rock-scatter-1` (`a6f096718`, 12-06). Re-grep symbols before acting on a line.

Reading order for the busy: section 1 (what changed), section 4 (precondition), section 5 (boundary), section 9 (steps),
section 10 (turning it back on), section 12 (owner questions).

## 1. What changed from v1, in one screen

1. **Two code units, one module story.** v1 wanted one library to own trees and the GPU scatter renderer. It
   contradicted itself: that library could not include Vulkan, yet step 3 moved `vk_vegetation_state.cpp`, which
   includes `vulkan_context.h`. v2 has a **CPU-only content and policy library** (`mc2_vegetation`), plus a
   **generic ground-scatter engine feature** that rocks share. The scatter GPU pipeline stays in the VFX island.
   Trees stay batcher records with named policy fields. The owner still sees one "vegetation" options group and one
   content story. Section 5 gives the reasons.
2. **A sim precondition comes first.** Turning on the Remastered trees graphics option changes the radius that line
   of sight uses for tree targets. The same radius also feeds GPU culling, so it cannot simply be pinned. Section 4.
3. **The audit is corrected.** It now lists 8 call sites (v1 said 6), the tree sun-off window at its real site, and
   15 couplings v1 missed. Section 3.
4. **No dead scaffold.** The null module, `MC2_BUILD_VEGETATION`, forwarding headers and `activeLod()` are gone.
   The first steps are instruments that every later step uses as its proof. Then come the named policy fields, done
   in place, before anything moves. Section 9.
5. **Proofs that catch regressions.** Registration dumps are byte-diffed. Pixel diffs are judged against an A-vs-A
   self-floor with animations frozen. Every step runs Remastered+pack, scatter-on and default. Counters are
   deterministic, and every step adds a save/load, reload and editor smoke. Section 8.
6. **Cockpit facts come from the real pilot mode** (`code/pilot_camera.h`, `code/pilot_drive.cpp`), not an assumed
   2 m eye. LOD parameters are per view, there is a camera-cut reset, the LOD slot layout is explicit, and a GPU budget
   is named. Sections 6 and 7.
7. **A "turn it back on" track with explicit gates.** It holds the look study's look spec (WARNO/MW5 specifics and
   numbers marked as guesses), its 8 proof poses, a perf budget, robustness checks and owner sign-off. The look work is
   a track of its own, not hidden inside the extraction. Section 10.

## 2. What "vegetation" means here (three systems, plus one sibling)

| System | What it is | Default at `2cb05fad3` | Draw path |
|---|---|---|---|
| **A. Trees** | Mission tree objects (`TerrainObject` subtype `TERROBJ_TREE` + `TreeAppearance`), drawn stock (ASE) or "Remastered" (tree-maker pack: 4-shape chains; or a single-GLB `model_overrides` record with up to 5 LOD slots) | Classic (`RenderOptions::updatedTrees=false`, `Gates/render_options.h:33`; panel row "Applies on mission load", `GuiRuntime/GraphicsPanelModel.h:49`; row hidden with no pack, `code/optionsarea.cpp:852`). Owner 12-07 16:50: Remastered NOT default until the far LOD and shadow look is fixed | static-prop batcher (`GpuStaticPropBatcher`), the same path as buildings |
| **A'. Tree-like buildings** | `BldgAppearanceType` objects whose override record has `overrideClass=="tree"` (`mclib/bdactor_type.cpp:618-635`, `MAX_TREE_RENDER_LODS` slots, `registerLodGroup(..., treeRecord)`); pilot class `TREEBUILDING` (`code/pilot_drive.cpp:1145`); mods ship these (`mods/modern-tree-pack-v1`) | follows the override records | batcher |
| **A''. Render-only decoration trees** | `data/missions/<m>.beauty/tree_decorations.json` adds a copy of each tree's instances when Remastered is on (`mclib/bdactor_tree_static.cpp:366-400`, function-local statics). Not GameObjects, no LOS cells, no collision | only with Remastered + a file (mc2_03 ships one, `scripts/deploy_payload.py:510`) | batcher |
| **B. Ground-cover scatter** | GPU grass/shrub/meadow cards on green terrain (`GameAdapters/VegetationAdapter.cpp`, `GameOS/gameos/gos_vegetation.cpp`, `vk_vegetation_state.cpp`, `shaders/vulkan/vegetation_{region,cull,compact}.comp`, `vfx_vegetation.*`) | off (`GosVegetation::isEnabled()` = `!lowCost && MC2_VEGETATION_CARDS`, `gos_vegetation.cpp:163`) | its own GPU-driven pipeline inside `vulkan_vfx_island.cpp` (101 vegetation references) |
| *Sibling: rocks* | `claude/rock-scatter-1` (unmerged, 15 commits): `RockScatterAdapter`, `rock_scatter.h`, `rock_scatter.{vert,frag}`, +128 lines in the VFX island, the same four hook sites as B, a `GroundRocks` option (off/low/high, default low) | owner 12-06 10:58: "add instead of vegetation some random rock scatter" | VFX island |

The owner's word "vegetation" covers A, A', A'' and B. Rocks are not vegetation, but they are the same *kind* of engine
feature as B, which shapes the boundary (section 5). The look study also wants rocks at trunk bases for ground contact.

## 3. Audit (corrected)

### 3.1 Lifecycle order at mission load (`code/mission_init_load.cpp`, `2cb05fad3`)

```
object load            TerrainObject -> TreeAppearanceType::init (bdactor_type.cpp:677..)
                         pack resolve: resolveTreeMaker (model_override_registry.cpp:337; function-local static Pack)
                         render-shape import x4 per chain (importOverrideRenderShape), scale to stock height
                         renderLodDistance: main 400*lod (:848); tree-look-9: lod>=3 -> kTreeFarProxyDistance=1200 (:24,:855)
                         lodDistance[i] *= 5 when updatedTrees (:738; :237 is the same x5 for buildings)
                       TreeAppearance::setObjectParameters (bdactor_tree.cpp:274-292): FIRST placement picks the chain
                         (chooseTreeMaker, bdactor_type.cpp:932-948, float-bit XY hash), swaps the instance treeShape to the
                         render shape, raises OBBRadius to the render extent  <-- the sim leak, section 4
                       registerStatic -> registerRenderShapes -> registerMultiShape x4 + registerLodGroup(tree=true)
placements known       objmgr_io.cpp:274-283 -> gos_TerrainLodChunk_UploadTreePositions (forest-floor mask producer,
                         TERROBJ_TREE only; decoration trees are not in the mask); editor twin EditorObjectMgr_render.cpp:420-427
:1040 finalize         GameAdapters::StaticProp::finalizeGeometry  -- immutable VBO; every LOD must already be registered
:1054 light prewarm    prewarmStaticPropLightBakes (black-tree invariant, docs/tree-override-lod-spec.md)
:1058 casters          buildStaticShadowCasterSet
:1067 scatter          GameAdapters::Vegetation::missionLoaded(land, GameMap)  (needs terrain, move map, HardSurfaceCoverage)
:1078 forest bake      GpuStaticPropRegistry::bakeForestOcclusion(sun)  (gos_static_prop_registry.cpp:841; editor
                         EditorData_terrain.cpp:406)
per frame              GameCamera::render -> Vegetation::flush (gamecam.cpp:900); trees: batcher LOD route
                         (gos_static_prop_batcher_shadow.cpp:183-300, ONE LOD per instance per frame from copyMainView() :192,
                         +-8% band kBand :195, shadows inherit it); per-tree sun-off window (below)
unload                 mission.cpp:1156 Vegetation::missionUnloaded
quickload              saveload_load.cpp:862 re-runs Vegetation::missionLoaded
```

The v1 single `missionLoad()` cannot serve these barriers. Section 6.1 replaces it with phase hooks.

### 3.2 Scatter call sites (8, not 6)

`code/gamecam.cpp:900` (flush), `code/mission.cpp:1156` (unload), `code/mission_init_load.cpp:1067`,
`code/saveload_load.cpp:862`, `editor/EditorCamera.h:341` (flush), `editor/EditorData.cpp:128` (unload),
`editor/EditorData_terrain.cpp:395` and `:1570` (load). There are also non-adapter readers of the scatter state:
`vulkan_terrain_island_run.cpp:339-341` (terrain ground mottle and `vegetationEnabled` read
`GosVegetation::isEnabled()/instanceCount()`), and `vulkan_vfx_island.cpp:512-590` (pipeline creation is gated
on `isEnabled()`). `rock-scatter-1` adds its own calls at `gamecam`, `mission`, `mission_init_load` and `saveload_load`.

### 3.3 Corrections to v1 facts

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

### 3.4 Couplings v1 missed (each one gets a policy field or a phase hook in v2)

| # | Coupling | Site | v2 owner |
|---|---|---|---|
| C1 | render shape -> sim radius (LOS ext radius for tree targets) | `bdactor_tree.cpp:291`, `bdactor.h:829-833`, `terrobj.h:264-266` -> `gameobj.cpp:1949/1975/1999`, `warrior_target.cpp:651/664`, `contact.cpp:675` | precondition step T1 (section 4) |
| C2 | **the same radius feeds GPU cull** (neither reviewer named this) | `objmgr_update.cpp:190-194` `emitGpuCullRecord` uses `app->getRadius()`; render and shadow are gated on readback (`terrobj.cpp:988-996`) | T1: split sim and render bounds, do not just pin |
| C3 | pilot chase-camera blockers read the instance `treeShape` box | `pilot_drive.cpp:1104-1150` (`treeBoundsM`, `[PILOTCAM v1]` log) | camera, not sim: keeps RENDER bounds via an explicit query |
| C4 | tree-class building override records | `bdactor_type.cpp:618-635` | the policy row is set from both registration sites |
| C5 | render-only decoration trees | `bdactor_tree_static.cpp:366-400` | content unit (data), batcher records; cockpit hazard (no collision); the look study's "clumps and gaps" lever (10.3), section 12 Q8 |
| C6 | CPU vertex lighting runs inside the tree sun-off window | `docs/gate-history.md:672` (`tgl.cpp` MultiTransformShape reads `active`); `MC2_LIGHT_ROW_PURE` default OFF (`object_light_row.h:189-202`) | a sun-policy field can *describe* the window but cannot replace the mutation without changing baked vertex colours; that stays with the ARCH light chokepoint |
| C7 | forest occlusion bake | `gos_static_prop_registry.cpp:841-854`, `mission_init_load.cpp:1078` | phase hook `onSunBaseline` |
| C8 | per-tree paint randomisation | `gos_static_prop_batcher_submit.cpp:470-485` (`GpuStaticPropPopulation::Tree`, seed from `walkOrigin_` bits) | policy field `paintVariation`; the seed rule is pinned by the dump; the look study's hue/value jitter lever |
| C9 | tree-free object shadow view + `uTreeObjectMap` = a vegetation-specific shadow path that already exists | `vulkan_post_screenfx_native.cpp:769-774`, `vulkan_color_prop_island.cpp` | stays engine-side; named as a consumer of `castsTreeObjectShadow` |
| C10 | RT tree shadows are off while GPU tree LODs exist | `vk_rt_scene.cpp:1078-1079` and `vulkan_shadow_island_live.cpp:785` both require `!mc2_static_prop_has_gpu_tree_lods()` | state it: today Remastered trees get no RT tree shadows (the look study assumes they do, 10.3); look track item |
| C11 | terrain ground mottle keys off scatter | `vulkan_terrain_island_run.cpp:339-341` | ground-scatter feature exports `groundCoverActive()`; the terrain reads that |
| C12 | scatter inputs missing from v1 `Hooks` | `VegetationAdapter.cpp:650-664` (`Terrain::s_blockMeta` tactical block LOD), `:668-681` (`render_view` movers), `:352-377` (MissionMap forest/occupancy cells), seed `mapSeed(terrainName)` `:216`, biome schemas `:220-221` | ground-scatter feature inputs (section 5.3) |
| C13 | `vk_vegetation_ground.h` (`mc2veg::GroundLighting`) is a shared ground-lighting layout | included by color-prop, mech, water, post-fog and VFX islands | must NOT move; an optional rename only |
| C14 | stock-atlas exclusions and tree shader detection | `mclib/texture_assets.cpp:321` (`a_mapledead`, `a_oak1dead`, `a_palm`, `a_treeclump1*` skipped unless Updated Trees), `color_prop_tier1.vert` `canopy.y>0 && !(flags&2)`; `tree-look-9` adds instance bit 64 with two meanings (`.frag:349` "not a stock model-override type" vs `.vert:159` window cell) | named policy fields; bit 64 needs one meaning per class, recorded in the field table |
| C15 | editor forest tool + small helpers | `editor/forest.cpp`, `Forest.h`, `EditForestDlg.*`; `code/spawn_tree_clear.h`, `mclib/tree_texture_bindings.h`, `gos_static_prop_batcher_seam.cpp` `mc2PeekStaticPropTreeCanopy` | editor stays a client; listed in the boundary checker's allowed edges |

The `.vpb` scatter cache key also includes the **exe build identity** (`VegetationAdapter.cpp:158-172`, used at `:280-284`).
Every build therefore misses the cache. A "cache key unchanged" proof is impossible; v2 proves the *decoded
population bytes* instead.

The data that ships is also different from v1's account. Owner 12-05 22:40: `data/vegetation` (cards, schemas, palettes,
44 files) DOES ship. Only the high-poly tree models and `.vpb` caches are excluded. So the release state is "scatter content
present, tree pack absent", not "module absent".

## 4. Precondition: the sim-radius leak (step T1, before any extraction)

**Finding.** With a Remastered chain, `TreeAppearance::setObjectParameters` swaps the instance `treeShape` to the render
shape and raises `OBBRadius` to the render extent (`bdactor_tree.cpp:291`). `getRadius()` = max(`OBBRadius`,
`treeShape` extent) (`bdactor.h:829-833`). `TerrainObject::getAppearRadius()` returns it (`terrobj.h:264-266`). Line of
sight passes it as the target's extent radius when a tree is the target: attack orders on trees, `warrior_target.cpp:651/664`,
`gameobj.cpp:1949/1975/1999`, `contact.cpp:675`. So **a graphics option changes a sim input**. That is a determinism
hazard for replays, saves made under the other option, and any future lockstep. Cell LOS height is safe: `markLOS` reads
the stock type shape (`bdactor_tree.cpp:638`).

**Why "pin it to stock" alone is wrong.** The GPU cull record uses the same `getRadius()` (`objmgr_update.cpp:194`), and
render and shadow are gated on that readback. If the radius is pinned to stock, big Remastered crowns are culled too
early and pop at the screen edges. Neither review saw this. The look study's per-tree scale spread (0.7-1.25x) and lean
make it matter more: they grow render bounds and must never reach sim.

**Options (owner decision; the orchestrator takes the recommended one if unanswered):**

| Option | What | Cost | Recommend |
|---|---|---|---|
| (a) **split bounds** | `TreeAppearance` keeps `simRadius` (stock shape, as Classic today) and `renderRadius` (current behavior, plus any render-only scale or lean). `getRadius()` (sim, LOS) returns sim; `emitGpuCullRecord` and the pilot camera call an explicit `getRenderRadius()`; `getAppearRadius` stays sim | ~1 day, 4 files | **yes**: Classic is byte-unchanged, and Remastered render is unchanged |
| (b) accept option-dependent sim | document it; tests pin both | none | no: saves and replays across the option toggle diverge |
| (c) sim always uses the render bounds | Classic changes sim when a pack is present | changes default gameplay | no |

**Proof for (a), all deterministic.** (1) A new unit test, `test_tree_bounds_split`, uses synthetic shapes:
`getRadius()==stock` with and without a chain, and `getRenderRadius()==` the pre-step `getRadius()`. (2) A
`[TREE_BOUNDS v1]` dump (from step T0) of `simRadius`, `renderRadius` and cull-record radius per tree handle on
mc2_03 (pines) and mc2_01. In Classic every column is byte-equal to the pre-step `getRadius()`. In Remastered+pack,
`simRadius` is byte-equal to the Classic run, and `renderRadius` and the cull radius are byte-equal to the pre-step
Remastered run. (3) The `[PILOTCAM v1] tree ... radius=` lines on the chase-camera pose are byte-equal before and after.
(4) The default-config pixel A/B stays within the self-floor (section 8).

## 5. The boundary (decision and why)

### 5.1 Decision

```
                 owner-facing "Vegetation": one options group, one content story, one manifest (data/vegetation + tree packs)
                                     |
   +---------------------------------+--------------------------------------------+
   | mc2_vegetation (NEW, CPU-only static lib, Vegetation/)                        |
   |   species packs: read/validate legacy formats (tree_maker models+mapping,     |
   |     model_overrides "tree" class + conditions.json), variant weights, pick     |
   |   policy rows: TreePolicy (named fields, 6.4) for every tree registration      |
   |   per-instance render variation rules (hue/value jitter, scale, lean; 10.3)   |
   |   per-view LOD param tables (6.2), slot-layout validation (6.3)                |
   |   ground-cover CONTENT set: biome schemas, cards, palettes, density tables     |
   |   includes: RenderCore contracts + std only. Never gameos/, mclib/, code/,     |
   |   Vulkan. Unit-testable headless.                                              |
   +-------------------------------------------------------------------------------+
        ^ data in, rows out                         ^ content set
        |                                           |
   engine adapter (mclib, stays):              GroundScatter (engine feature, generalises B + rocks):
   TreeAppearanceType init/register:             placement (clumps, noise, budget, hard-surface,
   GLB import (importOverrideRenderShape),        occupancy, forest-mask bias), population + cache,
   scale-to-stock, calls registrar with           per-view params; GPU stays in vulkan_vfx_island.cpp /
   TreePolicy rows; TreeAppearance = actor        vk_vegetation_state; content sets: ground cover, rocks
        |                                           |
   GpuStaticPropBatcher (unchanged mechanism; reads named fields, not "is tree")
```

### 5.2 Why this boundary

- **It honours ARCH-VERDICT** (2026-07-30, written against older code; v2 is *consistent with* it, it does not cite it
  as current). Unify data, policy and kill-switches; never unify dispatch or shading. The trees keep the batcher as their
  one draw path. Scatter keeps its existing pipeline. The module adds no pass and no store.
- **Vulkan stays out of the library for real.** The scatter GPU state (`vk_vegetation_state.cpp` includes
  `vulkan_context.h`; the VFX island owns its pipelines at `:512-590`) stays with the GPU code. The library holds
  only what has no device: content, picks, rows and parameters. That makes it testable in `tests/unit` with no game
  launch, which is ARCH-VERDICT's acceptance bar.
- **Rocks show that scatter is a ground feature, not vegetation.** `rock-scatter-1` copied B's pattern line for line:
  same hooks, a VFX-island pass, its own option. Two parallel copies would double the hook sites and the VFX-island
  slot logic (the branch already needed a descriptor-set fix, `a6f096718`). One `GroundScatter` feature with content
  sets keeps one placement, cache and per-view story. It also gives a future cockpit one density knob. And it lets the
  look study's rule "ferns, shrubs and rocks concentrated at trunk bases and forest edges" be one placement bias
  (forest-mask driven) instead of two.
- **GLB import stays in the engine adapter** (Astra 1). `importOverrideRenderShape` produces `TG_TypeMultiShape`, an
  `mclib` type. A neutral mesh intermediate format would be a new path for nothing. The library hands the adapter
  paths, scale rules and policy rows.
- **The actor stays an actor.** Collision, LOS cells, destruction and falling stay in `TreeAppearance` and
  `TerrainObject`. The library never sees a GameObject.
- **Trees get no `cull`/`submit` no-ops** (Opus alternative B). A tree's per-frame behavior lives in the batcher LOD route,
  which reads per-view parameters (6.2). An interface method that does nothing for half its clients is a trap.

What "module" means to the owner, then: one options group ("Trees", "Ground cover", and "Rocks" beside them), one content
folder story, one ownership manifest, and one boundary checker, over two honest code units. That answers "an engine
module" without a fake seam over the GPU.

### 5.3 Library surface (small, data in, rows out; an instance, not a free-function singleton)

```cpp
// Vegetation/VegetationModule.h  -- namespace mc2::vegetation (already used by GameAdapters/vegetation_*.h)
namespace mc2::vegetation {
struct Config {                      // resolved from options + content; reconfigure() re-applies (6.1)
    bool trees;                      // Remastered requested AND a valid pack/override present
    bool groundCover;  uint8_t groundCoverLevel;   // off/low/high
    bool rtTreeShadows;
};
enum class Apply : uint8_t { Live, NextMissionLoad };

class Module {
public:
    explicit Module(const ContentView&);          // merged VFS layers, read-only
    Apply reconfigure(const Config&);             // per field: Live or NextMissionLoad (table 6.1)
    bool  treesEnabled() const;  bool groundCoverEnabled() const;   // separate: release ships cover, not trees
    // trees
    SpeciesGroup resolveSpeciesGroup(StockTreeKey, MissionId) const;     // variants + weights (72/19/9 etc.)
    const Variant& pickVariant(const SpeciesGroup&, float x, float y) const;  // bit-exact with chooseTreeMaker today
    TreePolicy policyFor(const Variant&, int lod) const;                  // named fields, 6.4
    RenderVariation variationFor(const Variant&, float x, float y) const; // hue/value/scale/lean; render-only (4, 10.3)
    SlotLayout slotLayout(const SpeciesGroup&) const;                     // validated, 6.3
    // per view
    ViewLodParams lodParams(ViewClass) const;                             // 6.2
    // ground cover content set for GroundScatter
    const GroundCoverContent& groundCover() const;
};
}
```

The phase hooks (6.1) live on the engine adapters and on `GroundScatter`. They call into `Module`, and `Module` never
calls out. There is no `activeLod()`: LOD math stays in `RenderCore/PropLodState.h` (`propLodAdvance`,
`propLodApplyTriangleBudget`, `propLodProjectedDistance`), and the library supplies only tables. `variationFor`
defaults to identity, so it is pixel-neutral until a look lane sets its tables.

## 6. Mechanics

### 6.1 Lifecycle phase hooks and live reconfigure

| Phase hook | Called from (today's site) | Who | Barrier it respects |
|---|---|---|---|
| `onContent` | first `TreeAppearanceType::init` (replaces the function-local static `Pack`) and option apply | adapter -> `Module` ctor/reconfigure | before any registration |
| `onTreeTypeInit` | `TreeAppearanceType::init`, `BldgAppearanceType::registerRenderShapes` tree path | tree adapter | before `finalizeGeometry` |
| `onPlacementsKnown` | `objmgr_io.cpp:274`, `EditorObjectMgr_render.cpp:420` | tree adapter -> forest mask (and the scatter's forest-edge bias) | before terrain chunk upload uses the mask |
| `onStaticFinalized` | after `mission_init_load.cpp:1040` | batcher (assert: no tree registration after this) | immutable VBO |
| `onTerrainReady` | `:1067`, `saveload_load.cpp:862`, editor `:395/:1570` | GroundScatter (cover + rocks) | terrain, move map, HardSurfaceCoverage ready |
| `onSunBaseline` | `:1078`, editor `:406` | forest occlusion bake | load-time sun |
| `onFrame(view)` | `gamecam.cpp:900`, `EditorCamera.h:341` | GroundScatter flush; batcher reads `ViewLodParams` | per frame |
| `onCameraCut` | pilot view switch (F7), possess/unpossess, teleport, mission load, quickload | batcher LOD state reset, scatter survivor reset | section 6.2 |
| `onMissionUnload` | `mission.cpp:1156`, `EditorData.cpp:128` | all | mission-scoped pointers die here; no session-scoped mission pointer anywhere |

Live versus next-load (Astra 3, adopted with a change):
- `trees` stays NextMissionLoad. The tree VBO is immutable after `finalizeGeometry`, and the Trees row already says
  "Applies on mission load". A quickload applies it, because quickload re-runs mission load.
- `rtTreeShadows`, `groundCoverLevel` (survivor density and distance only, no re-placement) and the per-view
  parameters are Live.
- `groundCover` off->on is NextMissionLoad, or Live if the population was built at load. The population is always
  built at the high level, and lower levels select a subset (6.2), so no re-upload ever stalls.

`reconfigure` returns the class, and the options UI shows "applies on next mission" from it.

### 6.2 Per-view LOD parameters and the camera-cut reset

Today one LOD per instance per frame comes from `copyMainView()` (`gos_static_prop_batcher_shadow.cpp:192`), with
memory in `s_lodState` (`RenderCore/PropLodState.h`) and a +-8% band (`:195`). Shadows inherit the main view's LOD, and
shadow tier = `min(2, count-1)` (`gos_static_prop_batcher_mapload.cpp:579-581`). v2 keeps the mechanism and makes the
*parameters* per view class:

```
struct ViewLodParams {          // one row per ViewClass {Tactical, Chase, Cockpit}; Tactical row == today's constants
    float lodScale;             // multiplies projected distance (Tactical 1.0)
    float farRepMinDist;        // far representation never chosen nearer than this (runtime clamp, not a load assert)
    float lodFadeFraction;      // dither cross-fade width as a fraction of the switch distance (Tactical 0 == today; look study wants >= 0.15)
    uint8_t shadowFromLod;      // shadow LOD = max(lod, shadowFromLod) (Tactical 2 == today)
    float coverMaxDist, coverDensity;   // ground scatter survivors (Tactical == MC2_VEG_MAX_DIST, today's density)
};
```

- **LOD view designation.** The view that selects LOD is the frame's main view, explicitly tagged in the frame packets.
  Secondary views (shadow cascades; a future PiP or MFD) never select LOD; they read the main view's choice. A PiP that
  needs its own LOD is named as out of scope, not silently wrong.
- **Camera-cut reset.** `onCameraCut` bumps the `PropLodState` revision so that every instance re-resolves its LOD from
  scratch, with no hysteresis carried across a cut. It also resets scatter survivors.
- **The far-proxy distance becomes a per-view parameter.** This replaces `400*lod` (main `:848`) and
  `kTreeFarProxyDistance=1200` (`tree-look-9 :24`), and absorbs the `x5` push (`:738`) into the Tactical row's values,
  so Tactical stays byte-equal.
- **Scatter density no longer follows the tactical terrain block LOD.** Today `s_visBuffer` keys off
  `Terrain::s_blockMeta[i].lodLevel <= 1` (`VegetationAdapter.cpp:650-664`). The cockpit gets its own distance and
  density row. The dense and sparse sets come from one population through a stable per-instance hash threshold, so a
  change is a parameter change and never an upload.
- **The LOD cross-fade is a field, not a new path.** A dither fade over the switch band (the look study asks for at
  least 15% of the switch distance) is a per-view parameter that the existing tree shader branch reads. It is
  spatial dither, never temporal accumulation (owner temporal policy: no ghosting).

### 6.3 Explicit LOD slot layout (5 batcher slots)

| Slot | Tree-maker chain (4 used) | Single-GLB override (up to 5) | Budget (cook.py on tree-look-9) | Rule |
|---|---|---|---|---|
| 0 | LOD0 mesh | LOD0 | 20000 tris, 1024 edge | the near tier. There is NO separate near tier: the cockpit eye is >= 6.5 m and LOD0 is the full asset |
| 1 | LOD1 | LOD1 | 5000, 512 | |
| 2 | LOD2 | LOD2 | 1000, 256 | default `shadowFromLod`; the look study prefers LOD2 out to ~400 m |
| 3 | far representation | LOD3 | 64 tris, 2 nodes (`tree-look-9`) or relit impostor (`tree-impostor-relit-1`), chosen by the look track | `farRepMinDist` clamp |
| 4 | unused | far proxy | | |

Validation in `slotLayout()`, run at cook time AND at registration:
- Every slot has the same shape-node count as slot 0. This is the batcher's node-pairing rule (`mapload.cpp:~566`,
  which today logs `[TREE_LOD] error ... unusable`), and the reason `tree-look-9` builds LOD3 as 2 nodes. The look
  study notes that tree-look-12 traced "LOD3 never drawn" to exactly this mismatch.
- Distances must strictly increase.
- The far representation must be the last used slot.
- A broken species falls back atomically to stock for that species, with a log line, and never a partial chain.

### 6.4 Named policy fields (what replaces `tree` bools in the batcher)

There is one `TreePolicy` row per registered type and LOD, set by both registration sites (C4). The fields:

| Field | Replaces or covers |
|---|---|
| `lodGroupKind` | `PropLodGroup.tree` |
| `canopy[3]` | `treeCanopy` |
| `twoSidedCards` | the `isSelfLitTwoSidedCard` choice |
| `textureClass` | the tone/mip rules in `finalize_textures.cpp` |
| `shadowFromLod` | the shadow LOD tier |
| `rtMask` | `kMaskTree` |
| `paintVariation` | C8 |
| `castsTreeObjectShadow` | C9 |
| `stockAtlasSuppressed` | C14 |
| `remasterMaterial` | the bit-64 meaning for trees |
| `sunPolicy` | documents the sun-off window (C6) |

`sunPolicy` is read by nothing until the ARCH light chokepoint can honour it without moving vertex colours. Each field
has one writer and named readers, recorded in a table in the code next to the struct. These fields are also the levers
the look lanes turn (10.3). A look change becomes a data or shader-branch change on a named field, with no new tree
special case.

### 6.5 Cockpit and chase (real pilot mode) requirements

Pilot mode on main (`MC2_PILOT_MODE` or `options.pilotMode`, `pilot_drive.cpp:598`; camera at `gamecam.cpp:1214`) has
four views: shoulder chase, centred chase, cockpit, tactical. The module's own proof poses are **real pilot poses**,
saved as bookmarks in `tests/visual/bookmarks/veg_pilot_*.json` (mission, possessed mech, view, yaw/pitch). Each is
captured at 4096x2160, in motion and still:

1. Cockpit, mech walking into the mc2_03 pine stand (crowns within a few metres of the eye).
2. Shoulder chase with the spring arm pulled into a crown (the `[PILOTCAM v1] tree` line logged).
3. Cockpit across an open meadow toward a forest edge at 300-600 m (far representation and ground cover).
4. Centred chase on mc2_01 grassland at a low pitch (ground cover density at grazing angles).

Plus the tactical set: pulled-back, low angle (10-20 deg elevation), and oblique default. The look study's pose 4 ("pilot
eye height 3-5 m, debug camera if cockpit mode is not built") is served by pilot poses 1 and 4 above. Pilot mode exists,
and its cockpit eye is 6.5 m or the mech's `cockpit` node.

Named gaps, so that they are not discovered in a review. All of them go to the look track (section 10), not to the
extraction:
- Destroyed trees draw the stock damage shape (`bdactor_type.cpp:909-911`) even under Remastered.
- Raster prop shadows do not sway (`shadow_prop.*` do not include `tree_sway.glsl`; only RT does), so shadows sit still
  under swaying LOD0 in every view.
- RT tree shadows are off with GPU tree LODs (C10).
- Decoration trees (C5) have no collision, so a cockpit mech walks through them.
- Two-sided alpha cards at a near cockpit range cost overdraw.

### 6.6 GPU and CPU budget (against the <1 ms target)

Owner priority (11-09): <1 ms CPU and <1 ms GPU per frame on the owner PC (RX 7900 XTX, 4096x2160). Vegetation gets a
named share. These are recommended numbers; the owner decides (section 12 Q2). The look study proposes a looser
ceiling of "<0.5 ms vegetation GPU at 4K" (its own label: estimates). v2 recommends the tighter per-pose table, with the
study's 0.5 ms as the hard ceiling no pose may exceed:

| Pose | Trees GPU (main + shadow cascades) | Ground scatter GPU (cover + rocks) | Vegetation CPU / frame |
|---|---|---|---|
| Tactical pulled-back forest (mc2_03 pines) | <= 0.15 ms | <= 0.08 ms | <= 0.05 ms |
| Tactical low-angle forest | <= 0.20 ms | <= 0.10 ms | <= 0.05 ms |
| Cockpit / chase in forest (6.5 poses 1-2) | <= 0.25 ms | <= 0.12 ms | <= 0.05 ms |
| Any pose (ceiling, from LOOK-STUDY) | trees + scatter <= 0.50 ms | | |

Measurement:
- GPU timestamp scopes per pass. A tree-only scope, `VKIsl.Props.Trees`, existed on the 11-03 base per
  `tree-look-9:docs/design/treeisland-s0.md`; re-check on main, and add one if it is missing.
- The scatter and rock passes in the VFX island.
- The CPU Tracy zones for the batcher LOD route and the scatter flush.
- RGP on the weekly orchestrator pass.

Nothing in this doc is a measurement. The current Remastered cost on main is **unmeasured** (owner 12-07 12:10: "figure
out the cost"), and gate L1 measures it. The CPU LOD route runs per instance per frame today;
`tree-impostor-relit-1` moves tree LOD routing into GPU compaction (`f882f31d0`), which is the biggest CPU lever if the
CPU share is blown.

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

## 8. Proof kit (used by every step)

| Instrument | What | Pass rule |
|---|---|---|
| `[VEG_REG v1]` registration dump (step T0) | at `onStaticFinalized`: `s_lodGroups`, `s_lodMembers` (incl. shadow member), per-type hot blob hash (`finalize.cpp:66-68`), policy fields, RT masks, chain pick per tree XY, `[TREE_LOD]` lines, decoration instance count | byte-identical file across the step (sorted, no pointers or timestamps) |
| `[TREE_BOUNDS v1]` dump | per tree handle: simRadius, renderRadius, cull radius | byte-identical, or the exact column change the step names |
| Population hash | hash of the decoded scatter population (instances + regions) after `onTerrainReady`, per content set | byte-identical |
| Deterministic counters | `[TREE_LOD_STATS]` per-LOD histogram on a scripted camera path, batch and draw counts, `VEG_SUMMARY` instance_count/draw_calls, `[STATIC_LIGHT_ZERO v1]` | equal. `STATIC_LIGHT_ZERO` is nonzero without `MC2_GPU_CULL_STATIC_EAGER_LIGHT_BAKE` (`flush_tail.cpp:30-46`), so runs set the eager flag and compare the delta, never the absolute |
| Pixel A/B | `tools/visual_verify/ab.py` (it has no pass threshold, `:786`) | first an **A-vs-A self-floor** per bookmark (same build twice, `mc2::animationsFrozen()` on so sway and clocks freeze); a step passes when its FLIP mean and p99 are <= the self-floor. Animations unfrozen only for motion proofs |
| Config matrix | **D** default (Classic, cover off); **R** Remastered + pack (`data/tree_maker` installed); **S** `MC2_VEGETATION_CARDS=1` (later the option); **K** rocks on (once merged); **M** R + `mods/modern-tree-pack-v1` | every step runs the configs it can affect, plus D. A default-only A/B proves nothing about trees |
| Lifecycle smoke | load -> save -> quickload; mission A -> B -> A reload; editor open + forest tool + biome view (`EditorData_terrain.cpp:395`) | dumps equal at each `onStaticFinalized`; no leak counter growth; no validation errors |
| Motion and destruction | scripted camera sweep across every LOD band (dolly) + one tree destroyed | `[TREE_LOD_STATS]` equal; zero all-zero light slots (black-tree gate, `docs/tree-override-lod-spec.md`) |
| Perf | Tracy/timestamp zones at the 6.6 poses | only on steps that change a hot path (T2, T5, T6) and on the L-track; +-noise from 3 runs, not a fixed +-2% |
| Look metrics (L-track only) | the look study's crop-mask luma/saturation script (10.3) | numbers reported against the spec ranges; the owner decides |

## 9. Step order (each step: one commit or one flag, revertable, proof named)

Hot-file rule: T2-T4 touch `mclib/bdactor_*` and the batcher. They start only after the tree look lane merges and after
the `tree-impostor-relit-1` decision (keep or kill, section 12 Q3), because that branch moves tree LOD routing into
`color_prop_cull.comp`. The look study found no branch named `tree-look-13`, only its proof directory, so the
orchestrator confirms which branch carries the LOD3 work into `tree-look-9` before T2. T0 and T1 can start now. T5 waits
for the `rock-scatter-1` merge decision.

| # | Step | Touches | Proof (from section 8) |
|---|---|---|---|
| T0 | **Instruments**: `[VEG_REG v1]` dump, `[TREE_BOUNDS v1]` dump, population hash, A-vs-A self-floors for the bookmark set (tactical + 6.5 pilot poses + the 8 look poses of 10.2) | batcher mapload (log only), objmgr (log only), `VegetationAdapter` (log only), new bookmarks | two runs of one build: dumps byte-identical (dump self-floor = 0); pixel self-floors recorded per bookmark under D, R, S; dump shows the expected R-vs-D differences (a sanity check that it sees trees) |
| T1 | **Sim/render bounds split** (section 4, option a) | `bdactor.h`, `bdactor_tree.cpp`, `objmgr_update.cpp`, `pilot_drive.cpp` | `test_tree_bounds_split`; `[TREE_BOUNDS]` columns as specified in 4; `[PILOTCAM v1]` lines equal; pixel <= floor in D and R; lifecycle smoke |
| T2 | **Named policy fields in place** (6.4): the batcher reads `TreePolicy` fields instead of `tree` bools; both registration sites fill them; still in the current files | `mapload.cpp`, `finalize_textures.cpp`, `gos_static_prop_batcher_shadow.cpp`, `_submit.cpp`, `vk_rt_scene.cpp`, `texture_assets.cpp`, `bdactor_type.cpp` | `[VEG_REG]` byte-identical in D, R, M; unit tests `test_prop_lod_state`, `test_prop_lod_evaluation`, `test_tree_texture_bindings`, `test_prop_array_buckets` unchanged; pixel <= floor in D, R; perf zones at the 6.6 tactical poses in R within noise |
| T3 | **Content/policy library** `Vegetation/` (`mc2_vegetation`): pack readers (legacy formats), `resolveSpeciesGroup`/`pickVariant`/`policyFor`/`variationFor` (identity)/`slotLayout`; the adapter calls it; release-guard budget check shared | new lib, `model_override_registry.cpp` (tree half), `bdactor_type.cpp`, `release_asset_guard.py` | `test_veg_species_resolve`, with its table captured from the **pre-step binary's** `[VEG_REG]` chain-pick lines in three installs (no pack, pack, pack + modern-tree-pack-v1) and single-GLB + `conditions.json` cases; `[VEG_REG]` byte-identical in D, R, M; `test_tree_maker.py`, `test_release_asset_guard.py`, `test_deploy_tree_pack_default.py`; boundary checker (warn mode) clean on the new dir |
| T4 | **Phase hooks + reconfigure + separate enables** (6.1) | adapters, `mission_init_load.cpp`, `saveload_load.cpp`, `mission.cpp`, editor sites, options apply | dumps byte-identical in D, R, S; lifecycle smoke incl. the option toggled between save and quickload (the dump matches a fresh load with that option); mission A->B->A; editor smoke |
| T5 | **GroundScatter feature**: B becomes `GroundScatter` with the ground-cover content set from the library; rocks join as a second content set (after `rock-scatter-1` lands); GPU stays in the VFX island; the terrain mottle reads `groundCoverActive()` | `GameAdapters/VegetationAdapter.cpp`, `RockScatterAdapter.cpp`, `gos_vegetation.cpp`, VFX island (calls only), `vulkan_terrain_island_run.cpp:339-341` | population hash byte-identical per content set in S and K; `VEG_SUMMARY` and rock stats equal; pixel <= floor in S, K, D; perf zones of the scatter and rock passes within noise; cache-miss test on a mod-stack change; existing `test_veg_*`, `test_rock_scatter` pass |
| T6 | **Per-view LOD params + camera-cut reset + slot validation** (6.2, 6.3) | batcher LOD route, `PropLodState.h` (revision bump only), pilot view switch, GroundScatter params | unit tests: LOD choice for synthetic Tactical/Chase/Cockpit packets, hysteresis reset after a cut, slot validation rejects bad node counts; Tactical `[TREE_LOD_STATS]` + pixel <= floor in D, R (Tactical row == today); chase/cockpit captures at the 6.5 poses go to the owner (a non-sim look change: owner thumbs-up is the proof), with LOD histograms per view attached |
| T7 | **Options and gates**: "Trees" (Classic/Remastered), "Ground cover" (Off/Low/High) and "Rocks" rows; `MC2_VEGETATION_CARDS/_DENSITY/_MAX/_ATLAS`, `MC2_VEG_MAX_DIST` kept as dev overrides only; defaults UNCHANGED | `Gates`, `GraphicsPanelModel.h`, `QualityPresets.h`, `RenderPassContract.h:305` | `test_graphics_panel_model`, `test_preferences`, `test_quality_presets`, `tests/smoke/test_render_options_pin.py`, gate checkers; `[VEG_REG]` byte-identical in D |
| T8 | **Enforce the boundary**: the checker `scripts/check-vegetation-boundary.py` becomes an error (the library includes only RenderCore + std; the allowed engine edges list C15) | scripts, CI | checker green; a planted bad include fails it (negative test) |

Stop conditions: a dump that is not byte-identical where the step says it should be; a pixel diff above the self-floor;
any all-zero light slot; a counter change; a mod regression; a lifecycle-smoke failure. Any of these stops the extraction
at that step, and everything before it stands. Each step's handback lists the configs it ran.

## 10. Turning it back on (the look track; gates before any default changes)

The extraction changes no pixels. Turning vegetation back on is a separate, owner-gated track that uses the module's
fields, variation tables and per-view parameters as its levers. It runs in parallel with T2-T7 once T0 exists. Its
source is `G:/mc2-tmp/veg-review/LOOK-STUDY.md` (2026-12-07). The look lanes copy that study into the repo
(`docs/vegetation-look-target.md`) when they start, so that the target is versioned.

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

### 10.2 Look proof poses (from the study, mapped to real bookmarks)

Each pose is captured at 4096x2160 for the final proof (1080p while iterating), by day and at night. Each proof is a
**CLASSIC | CURRENT | NEW** triptych with the crop-mask luma and saturation numbers:

| # | Study pose | What it checks | Bookmark / source |
|---|---|---|---|
| P1 | Low-oblique tactical, 20-30 deg elevation, 80-150 m, forest edge + open field (mc2_10 conifers, mc2_01 grove) | silhouette, value pattern, edge rim, shadow clumping | new `veg_look_p1_*.json` |
| P2 | Pulled-back high, 70-90 deg, max zoom-out | massing, no X shapes, no single dark smear, LOD handoff | the existing pulled-back bookmark the study used (`mc2_01 ... 154148`, `G:/mc2-proofs/tree-look-9/out/v1_pulled*`); saved as `veg_look_p2.json` |
| P3 | Close low-angle at trunk bases and a clump (the `v2_closepalm` pose + a conifer twin) | contact AO, undergrowth, bark detail, back-light | debug/tactical camera at its lowest; new bookmarks |
| P4 | Pilot eye height walking through a forest | trunks, undergrowth hiding bases, canopy occlusion, scatter density | **real pilot mode** (6.5 poses 1 and 4; the cockpit eye is 6.5 m or the `cockpit` node, not the study's assumed 3-5 m) |
| P5 | Motion pair: 90 deg orbit + slow zoom, 3 frames each | LOD pops, shimmer, sway, no ghosting | `run_frame_sequence` on P1 |
| P6 | Night / low sun / snow (mc2_10 night, snow) | value separation, fog lift | P1/P2 variants |
| P7 | Against-sun vs with-sun (azimuth +180 deg) at one pose | translucency | P1 or P3 variant |
| P8 | Mixed distance strip: 30 m -> 150 m -> 600 m in one frame | LOD value match | new bookmark |

Per the owner's camera rule (never top-down), P1, P3, P4, P5 and P8 are the low-angle and cinematic proofs. P2 is not
allowed to stand alone.

### 10.3 Look spec (the study's numbers, all GUESSES to tune with the owner) and the module lever for each

All numbers are measured on masked crown pixels against adjacent bare terrain within 10 m, as sRGB luma 0-100 and HSV S.

| Gap (study rank) | Target (guess) | Cheapest technique (study; costs are estimates) | Module lever |
|---|---|---|---|
| 1 uniform dark value, no light pattern | lit-crown luma 60-85% of the terrain's, never < 35%; crown p90/p10 luma >= 2.0 (today ~1.3, estimated) | cook-time crown albedo gradient + baked AO + sky-bent normals (~0 to <0.05 ms) | pack content; `textureClass`, `canopy[3]` |
| 2 no ground contact | trunk base 15-25% darker within 1.5 trunk widths; ground ring under the crown 30-40% at the trunk, 0 at the drip line; ferns, shrubs and rocks within 2 m of bases | baked trunk-base AO; forest-floor mask darkening (~0.05 ms); scatter biased to bases and edges | `onPlacementsKnown` mask; GroundScatter content set + forest-mask bias (T5) |
| 3 no atmospheric perspective | far tree S falls to 40-60% of near by 600 m | trees use the SAME fog (distance + height) as terrain; far-LOD desaturation (~0) | shader branch read of a per-view/policy field |
| 4 even, identical massing | 0.7-1.25x scale, 0-4 deg lean, clumps of 2-5, hue +-6 deg, value +-8%, 10-20% visibly yellower/darker; fir/pine mix | placement-side hash (0 GPU) | `variationFor` (render-only, so section 4 / T1 must land first); `paintVariation`; species weights. **Clumps and gaps cannot move sim trees** (mission data, LOS, collision): density changes come only through render-only decoration trees (C5, Q8) or the owner accepting a sim change |
| 5 far LOD and shadow | no X shape from any elevation 10-90 deg; dither cross-fade >= 15% of the switch distance; last-LOD switch below 24 px crown height; luma match within 5% across a switch; clumped forest shadow, no slab | mesh LOD2 to ~400 m, then relit impostor or two-node proxy with dither (impostor ~0.1-0.2 ms at 4K, a guess) | slot 3 choice (6.3, Q3); `lodFadeFraction`, `farRepMinDist`, `shadowFromLod` (6.2) |
| 6 no translucency | back-lit foliage +25-40% luma with a yellow-green shift | wrap diffuse + transmission term (<0.1 ms); first audit why `tree-look-9`'s transmission flag did not visibly reach the palm | tree shader branch + a `TreePolicy` material field |
| 7 thin, bare trunks | base flare, lower-limb stubs; palm bark detail (owner 12-07) | tiling detail albedo+normal, distance-faded (<0.05 ms) | pack content; `textureClass` |
| 8 colour vs terrain | value/sat relation per biome (too dark against sand today; fine in snow) | palette per biome in the cook | pack content; ground-cover palette shares the biome tables (5.2) |
| 9 ground scatter off | 3-8 elements/m^2 within 40 m at eye height, fading to 0 by 80-100 m with dither; rocks on 5-10% of cells | the existing GPU card system re-tuned, rocks from `rock-scatter-1` (target < 0.15 ms) | GroundScatter `coverMaxDist`/`coverDensity` per view (6.2) |
| wind | trunk sway <= 0.5 deg; leaf flutter small and high-frequency; gust phase by world position; faded by 120 m; none on the far LOD; no shimmer in motion | vertex sine with cook-time stiffness (~0) | `tree_sway.glsl` parameters as policy fields; deferred by the study |

What the study rules out: per-tree dynamic AO/RTAO/SSAO, temporal accumulation of foliage (owner temporal policy),
tessellation, and per-leaf geometry shaders.

Contradictions with code that the look lanes must handle:
- The study counts on RT tree shadows ("rt-tree-shadows accepted"). At `2cb05fad3`, RT tree shadows switch OFF whenever
  GPU tree LODs exist (C10). A Remastered forest gets none until that gate is resolved.
- Raster shadows do not sway (6.5). The study's "clumped shadow" target applies to the static bake and the cascades.
- The study names "no ground contact" as gap 2. Destroyed Remastered trees still fall back to the stock damage shape
  (6.5).

### 10.4 Look lanes (the study's recommendation, adopted as the track's first lanes)

1. **tree-look-14 "forest-read"** (one big lane, base `claude/tree-look-9`):
   1. the measurement script for the 10.3 numbers, with baselines at P1-P8 and no look change;
   2. cook-side: crown gradient + AO, hue/value jitter, trunk-base AO, bark detail, fir/pine mix;
   3. runtime: a live check of back-light translucency, forest-floor darkening + trunk ring, tree fog parity + far
      desaturation;
   4. render-only variation: scale, lean, clumping via decoration trees only if Q8 allows.
2. **Second lane:** ground scatter (ferns, shrubs, rocks at bases and edges, merged with `rock-scatter-1`) plus the
   far-LOD decision (relit impostor vs LOD2 + proxy).

Deferred: wind detail, pilot-specific tuning (pilot poses stay as proofs), new species.

Coordination with the extraction: the look lane works on `tree-look-9`'s files, so T2-T4 wait for it (section 9).
Look-lane changes that add a tree special case must add it as a named `TreePolicy` field, or leave a `// VEG-POLICY:`
marker that T2 converts. That way the extraction never has to rediscover hidden tree flags (the bit-64 class of problem).

### 10.5 Gates (all must hold before a default flips; trees and ground cover flip independently)

| Gate | What must be true | Evidence |
|---|---|---|
| L0 look target | LOOK-STUDY adopted as the target (done, 2026-12-07); the owner points at reference frames for the guessed WARNO/MW5 reads, or the orchestrator takes the study's ranges as provisional | `docs/vegetation-look-target.md` in the repo |
| L1 perf measured | current Remastered + cover cost measured at P1, P2, P4 and the 6.6 poses on the XTX | timestamp zones + RGP, numbers in the handback |
| L2 looks delivered | look lanes ship gaps 1-9 on the module's levers, with triptychs + metrics at P1-P8, 4096x2160, motion (P5), pulled-back (P2), low angle (P1, P3), pilot (P4) | captures + metrics + a side-by-side artifact page |
| L3 budget met | the 6.6 budget (or the owner's numbers; never over the 0.5 ms ceiling) met WITH the L2 look, and Classic unchanged | the same zones as L1 |
| L4 robustness | zero black trees, `STATIC_LIGHT_ZERO` delta 0, lifecycle smoke green, mods (`modern-tree-pack-v1`) green, the `[TREE_BOUNDS]` sim column stable across the option (needs T1) | section 8 instruments |
| L5 owner sign-off | the owner accepts the P1-P3 triptychs (the study's gate) plus P4, in his words | an owner-directives line |
| L6 release shape | the owner re-decides the release payload (12-05: no tree models ship). Until then the Remastered default applies to dev/owner installs only, and the release stays Classic + cover per his choice | `release_asset_guard.py` + `test_deploy_tree_pack_default.py` |

Looks are never traded silently. If the budget (L3) needs a look loss, the lane names the loss, shows it, gives the
recovery path, and the owner decides (owner rule 11-27, refined 12-02 and 12-05). Optimizing first and winning the look
back in a paired lane is the default plan. The default flip is one revertable commit per system.

## 11. R1 objections and resolutions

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

## 12. Open questions for the owner (recommendation first; none blocks T0/T1)

1. **Sim bounds under Remastered trees.** (a) Split: sim uses stock, render and the camera use the new tree
   (*recommended*). (b) Let the option change line of sight. (c) Sim always uses the new tree.
2. **Vegetation budget.** *Recommended*: the 6.6 per-pose table (trees <= 0.15-0.25 ms, ground scatter <= 0.08-0.12 ms
   GPU, <= 0.05 ms CPU at 4096x2160 on the XTX) under the study's 0.5 ms ceiling. Or: the study's flat < 0.5 ms only.
3. **Far representation and `tree-impostor-relit-1`.** (a) The second look lane picks between LOD2 + the 64-tri proxy
   and relit octahedral impostors (judged at P2/P5/P8 against "no X shapes, no pops"), then merges or kills the impostor
   branch (*recommended*; your 16:50 "flat X shapes" note is exactly this choice). (b) Keep the proxy and kill the
   impostor branch now.
4. **Rocks and grass as one ground-scatter feature.** (a) One feature, two content sets, three option rows
   (*recommended*). (b) Keep separate systems.
5. **Defaults while the look track runs.** *Recommended*: trees Classic, ground cover off, rocks per the rock lane's
   accepted default. Or: turn ground cover on first.
6. **Release shape after sign-off.** (a) Keep tree models out of the release; Remastered stays a dev/owner-install option
   (*recommended until L5*). (b) Ship a slimmed pack once L3 is met.
7. **Name.** *Recommended*: the `mc2_vegetation` target and the `mc2::vegetation` namespace (the namespace is already in
   use); rename at the openBattletech engine rename.
8. **Decoration trees** (render-only, no collision). These are the only way to get the look study's denser clumps
   without a sim change. (a) Keep them, allow them as the clumping lever for tactical, and review them in the pilot pass
   (*recommended*). (b) Drop them. (c) Give them collision (a sim change).
9. **Reference frames.** The study's WARNO/MW5 reads are guesses. *Recommended*: you point at 3-5 reference
   screenshots (any source you like) when convenient; until then the lanes use the study's ranges as provisional.

## 13. Method and limits

This lane read the source only, at `2cb05fad3`, with `git show` and `git grep` (no build, no run), plus
`claude/tree-look-9` `539a2756f`, `claude/tree-impostor-relit-1` `8a364ce0a` and `claude/rock-scatter-1` `a6f096718`.

- Every R1 claim marked "verified" in section 11 was checked at source. R1 claims about run data (e.g. "steady 35"
  zero-light slots on mc2_10) were not re-run.
- No perf numbers are claimed; the 6.6 table is a proposed budget.
- The look study's numbers and WARNO/MW5 specifics are its own guesses, carried here with that label. Its capture
  observations come from `G:/mc2-proofs/tree-look-9/out/*` at 2560x1440 and were not re-viewed by this lane.
- Lines tagged `~` come from scans. Symbols are authoritative.

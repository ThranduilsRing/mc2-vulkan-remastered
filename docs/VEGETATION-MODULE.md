<!-- doc-status: design | reviewed:2026-12-07 | lane:veg-module-1 | base:2cb05fad3 -->
# Vegetation as an engine module (design + audit, milestone 1)

Owner ask (2026-12-07): "since vegetation is currently out, can we make it a 'module?' as in, an engine module".
This is a docs-only milestone: an audit of where vegetation lives at `2cb05fad3`, a module design, and a
step-by-step extraction plan with a proof per step. No engine code is touched. Line numbers are at `2cb05fad3`;
the `tree-look-*` lane is changing tree code on `claude/tree-look-9`, so re-grep symbols before acting on any line.

Reading order for the busy: section 0 (what "vegetation" is), section 3 (the design), section 5 (the steps),
section 7 (owner options).

## 0. What "vegetation" means in this repo (two systems, one name)

| System | What it is | Default today | Draw path |
|---|---|---|---|
| **A. Trees** | Mission tree objects (`TreeAppearance`) drawn as static props: stock ASE trees, or the "Remastered" tree pipeline (tree-maker packs: 4 mesh LODs incl. a 4-triangle far proxy, two-sided leaf cards, bark detail, sway, canopy shading) | stock trees; Remastered is off (`RenderOptions::updatedTrees = false`, `Gates/render_options.h:33`; also needs the pack on disk, `mclib/model_override_registry.cpp:463`) | the static-prop batcher (`GpuStaticPropBatcher`), same path as buildings |
| **B. Scatter cards** | GPU grass/shrub/meadow cards scattered on green terrain (`GameAdapters/VegetationAdapter.cpp`, `GameOS/gameos/gos_vegetation.cpp`, `vk_vegetation_state.cpp`, `shaders/vulkan/vegetation_*.comp`, `vfx_vegetation.*`) | off (`MC2_VEGETATION_CARDS` default OFF; also off in low-cost mode, `gos_vegetation.cpp:163`) | its own GPU-driven pipeline on the VFX island (region -> cull -> compact -> draw) |

A also feeds one non-draw consumer: the terrain forest-floor mask (tree XY -> canopy density texture).
The module must own **both** A and B behind one switch, because the owner's word "vegetation" covers both and
they share one content story (species, density, season/biome), but their engine seams are different (section 1).

## 1. Audit: where vegetation lives today

Legend: `->` means "calls". Paths relative to the repo root.

### 1.1 Content and data

| Thing | Where | Notes |
|---|---|---|
| Tree-maker generator | `tools/blender_pipeline/tree_maker/{generate,geometry,textures,budget}.py`, `preset.schema.json`, `presets/*.json` | Blender, 3 forms: broadleaf, pine, palm; byte-reproducible; `README.md` there |
| Tree-maker cook | `tools/blender_pipeline/tree_maker/cook.py` (budgets `TRIANGLES=(20000,5000,1000,4)`, `EDGES=(1024,512,256,256)`, 10 MiB/species, 150 MB/pack, `WORLD_UNITS_PER_METER=5.01`); imports `tools/content_pipeline/texcook` (KTX2) | output = `data/tree_maker/` |
| Pack on disk | `data/tree_maker/models.json` (records `<species>_<seed>_l0..l3`), `data/tree_maker/mapping.json` (stock tree shape or appearance name -> species) | pack manifest hash + mapping validated by `scripts/release_asset_guard.py:87-183` (`TreeMakerPack`) |
| Packaging / release | `scripts/release_asset_guard.py:79` (`tree_payload`: release ships no tree models, caches or `.vpb`), `scripts/deploy_payload.py`, `tools/assets/pack_assets.py` | owner 12-05: release carries no tree models; engine falls back to stock trees |
| Install tree overrides | `data/model_overrides/models.json` (+ `conditions.json`), class `"tree"`; mod-layer copies in `mods/<id>/data/model_overrides/`; `mods/modern-tree-pack-v1/` | merged in VFS priority order by `ModelOverrideRegistry::instance()` (`mclib/model_override_registry.cpp:~470-500`); `probeTreeModels` marks records whose GLB is absent (`sourcePresent`) |
| Tree LOD spec (older) | `docs/tree-override-lod-spec.md` | pre-registration + black-tree rule (still the load-bearing safety invariant) |
| Scatter content | built-in cards/atlas (`gos_vegetation.cpp builtinCards()`), `MC2_VEGETATION_ATLAS`; population cache `.vpb` (`GameAdapters/vegetation_population_cache.h`); cooks in `scripts/tests/test_veg_card_cook.py`, `test_vegetation_payload.py` | `.vpb` excluded from release (`release_asset_guard.py:79`) |
| Tree foliage retexture/cook | `scripts/tests/test_tree_foliage_cook.py`, `test_tree_retexture.py`; engine side `mclib/texture_assets.cpp:317` (stock tree atlases `a_mapledead`, `a_oak1dead`, `a_palm`, `a_treeclump1*` are skipped unless Updated Trees is active) | |

### 1.2 Loading and registration (A, trees)

```
mission load
  TerrainObject (code/terrobj.cpp)  ->  TreeAppearanceType::init (mclib/bdactor_type.cpp:677)
      updatedTrees = updatedTreesActive()                       (:679)
      stock treeShape[0..] from .ini/.ase (or [Import] GLB)     (:690-800)  -- COLLISION authority, never replaced
      lodDistance[i] *= 5 when updatedTrees                     (:737)
      ov = ModelOverrideRegistry::resolve("tree", treeBaseName) (:~808)
      variants = resolveTreeMaker(appearance, shape, mission)   (:812; mclib/model_override_registry.cpp:337)
          -> loads data/tree_maker/{models,mapping}.json once (function-local static Pack)
          -> conifer mission mix 72/19/9 (:~381-392)
      per variant: importOverrideRenderShape x4 LODs            (:~820; helper :93-122, positiveYUp for data/tree_maker)
          scale chain about the pivot to the stock height       (:~830-850)
          renderLodDistance[lod] = 400*lod                      (:~851)
          treeMakerChains.push_back({shapes, records, weight})  (:854)
      else single-GLB override path -> treeRenderShape[], renderLodDistance[]  (:860-900)
  TreeAppearance::init (mclib/bdactor_tree.cpp:14)  picks chain deterministically from XY: chooseTreeMaker (bdactor_type.cpp:932)
  TreeAppearance::registerStatic (mclib/bdactor_tree_static.cpp:209)
      -> TreeAppearanceType::registerRenderShapes (bdactor_type.cpp:951)
            per chain: GpuStaticPropBatcher::registerMultiShape x4, then registerLodGroup(shapes, renderLodDistance, tree=true)
      instance registers LOD0 only (bdactor_tree_static.cpp, `lodCount = 1`)
  GpuStaticPropBatcher::registerLodGroup (GameOS/gameos/gos_static_prop_batcher_mapload.cpp:480)
      dark-vertex guard, triangle-budget LOD distances (propLodApplyTriangleBudget, RenderCore/PropLodState.h:121),
      builds s_lodGroups / s_lodMembers (shadow tier = min(2, count-1))
  registerMultiShape (mapload.cpp:~596): selfLitTwoSided leaf-card expansion (isSelfLitTwoSidedCard, gos_static_prop_selflit.h:12),
      treeCanopy[3] per type (mapload.cpp:630-632), tree texture tone/mip rules (gos_static_prop_batcher_finalize_textures.cpp:20,115,187,294-354)
  finalizeGeometry (gos_static_prop_batcher_finalize.cpp)  -- immutable VBO; every LOD must already be registered
  terrain forest mask: gos_terrain_lod_chunk_upload.cpp:110 setTreePositions -> terrain_field_store.cpp:204
      -> vulkan_terrain_island_images.cpp:429 splatForestMask (GameOS/gameos/terrain_forest_mask.h)
```

Gates and options that control A:
`RenderOptions::updatedTrees` (UI row "Trees: Classic/Remastered", `GuiRuntime/GraphicsPanelModel.h:49`; hidden when no
pack, `code/optionsarea.cpp:852`), `RenderOptions::rtTreeShadows` (`Gates/render_options.h:52`, panel row
`GraphicsPanelModel.h:56`), `MC2_MODOVERRIDE_TRACE`, diag tags `TREE_MAKER`, `TREE_LOD_STATS`, `LOAD_LAPS`.
Persistence/tests: `tests/unit/test_preferences.cpp:112`, `test_graphics_panel_model.cpp:75`.

### 1.3 Loading and placement (B, scatter cards)

```
mission_init_load.cpp:1067  Vegetation::missionLoaded(land, GameMap)   (also saveload_load.cpp:862, editor EditorData_terrain.cpp:395,1570)
  GameAdapters/VegetationAdapter.cpp:176
     early outs: GosVegetation::isEnabled() (MC2_VEGETATION_CARDS && !lowCost), populationCapacity (gos_vegetation.cpp)
     placement: terrain tile class (green zone), clumps (vegetation_clumps.h), noise (vegetation_noise.h), hard-surface
                coverage from terrain indirect (vegetation_hardsurface.h, gos_terrain_indirect_HardSurfaceCoverage*),
                budget (vegetation_budget.h), density gates MC2_VEGETATION_DENSITY/_MAX
     cache: vegetation_population_cache.h (.vpb keyed by content digest) -> GosVegetation::uploadPopulation
mission.cpp:1156 / editor EditorData.cpp:128  Vegetation::missionUnloaded
code/gamecam.cpp:883-902  GameCamera::render -> Vegetation::flush(lightDir, sim time, camera in chunk space)
  -> GosVegetation::flush (gos_vegetation.cpp:267) -> vk_vegetation_state.cpp (device-local instances + regions, per-frame survivors)
  -> shaders/vulkan/vegetation_region.comp -> vegetation_cull.comp -> vegetation_compact.comp -> vfx_vegetation.{vert,frag}
     (vulkan_vfx_island.cpp, vulkan_vfx_geometry.h; HZB/depth via the shared scene depth)
  editor: editor/EditorCamera.h:341 calls the same flush
```

Gates for B: `MC2_VEGETATION_CARDS`, `_DENSITY`, `_MAX` (also `QualityPresets.h:7`), `MC2_VEGETATION_ATLAS`,
`MC2_VEG_MAX_DIST`; contract listing `RenderCore/RenderPassContract.h:305`; smoke floor `scripts/run_smoke.py:143,1596`
(`VEG_SUMMARY`); debug dump `debug_state_dump.cpp:390`. `.claude/VK-PARITY-GAPS.md:63` records the
legacy-GL card shaders as having no VK twin and gives the default-OFF status.

### 1.4 Culling, LOD, draw submission (A)

- Per-instance LOD is chosen by the batcher, not the actor: `gos_static_prop_batcher_shadow.cpp:183-300`
  (`VKIsl.Props.MainFeed.LODRoute`): tree chains use projected size (`propLodProjectedDistance`,
  zoom- and resolution-independent, 2160p reference), +-8% hysteresis band for static instances, per-instance memory in
  `s_lodState` (`RenderCore/PropLodState.h`). `kMaxPropLods = 5` (LOD0-3 + far proxy, `gos_static_prop_batcher_internal.h:295`).
- The far proxy is the 4-triangle crossed-card LOD; it stays batched because it is just LOD3/4 of a normal lod group,
  drawn from the same indirect buckets. This is the thing the module must not break.
- GPU cull: `shaders/vulkan/color_prop_cull.comp`, `hzb_cull.comp`; draw: `vulkan_color_prop_island.cpp`
  (`color_prop_tier1.{vert,frag}`); per-actor submit `mclib/bdactor_render.cpp:~640-660`
  (`GpuStaticPropRegistry::StaticSubmitResult::Submitted`).
- Sim LOD chooser fallback: `TreeAppearance::selectActiveLOD` (`bdactor_tree.cpp:724`).

### 1.5 Shaders (A)

`shaders/vulkan/color_prop_tier1.vert` (canopy params from `uTypeHot`, `tree` flag from `canopy.y>0 && !(flags&2)`,
forest sky/sun visibility, root-plate terrain blend, leaf sway at :217-219), `color_prop_tier1.frag` (tree material
branch :303-370, two-sided via `kTwoSided` spec constant :58, alpha coverage), `include/tree_sway.glsl`,
`include/rt_sun_shadow.glsl:158` (sway shared with RT), `shadow_prop.{vert,frag}`, `shadow_prop_alpha.frag`,
`screen_shadow_csm.frag`, `valley_fog.frag`, `terrain_tier1.frag` + `terrain_detail_normal.glsl` (forest floor).

### 1.6 Shadows, lighting, RT (A)

- Shadow tier for far tree LODs: `s_lodMembers[...].shadowType` (`mapload.cpp:581`, applied in
  `gos_static_prop_batcher_shadow.cpp:117-135`); tree shadow-distance reuse `:282`.
- Tree object shadow map: `vulkan_color_prop_island.cpp:364,1212,2374` (`uTreeObjectMap`, frag `treeVisibility`);
  burn-in bake casters `static_caster_set.*`, `vulkan_shadow_bake*.cpp`, `vulkan_shadow_island_live.cpp:784`.
- Ray tracing: `vk_rt_scene.cpp:471-473` (`kMaskTree`), `:1078` (`rtTreeShadows` + `treesPresent`), `vk_rt_scene.h:72,99`
  (`tlasKeepsInstance` keeps trees in a sun-only TLAS).
- Lighting window defect class: trees deactivate the global sun across their bake (`mclib/bdactor.cpp:538`,
  `[BAKEORD v1]` `mclib/bdactor_lightbake.cpp:10`) -- an OPEN ARCH-VERDICT item, relevant to the module (section 6).

### 1.7 Tests that already exist

C++ unit (`tests/unit/`): `test_prop_lod_state.cpp`, `test_prop_lod_evaluation.cpp`, `test_tree_bake_recovery.cpp`,
`test_tree_texture_bindings.cpp`, `test_spawn_tree_clear.cpp`, `test_terrain_forest_mask.cpp`, `test_veg_hardsurface.cpp`,
`test_veg_population_cache.cpp`, `test_prop_array_buckets.cpp`, `test_quality_presets.cpp`, `test_graphics_panel_model.cpp`,
`test_preferences.cpp`. Python (`scripts/tests/`): `test_tree_maker.py`, `test_tree_foliage_cook.py`,
`test_tree_retexture.py`, `test_deploy_tree_pack_default.py`, `test_veg_card_cook.py`, `test_vegetation_payload.py`,
`test_release_asset_guard.py`, `test_harness_tree_lock.py`, `test_treelock_stub.py`; smoke `tests/smoke/test_render_options_pin.py`.

### 1.8 Audit findings that shape the design

1. **There is already a seam for B.** `GameAdapters::Vegetation` (init/missionLoaded/missionUnloaded/flush/shutdown) is
   the module interface in embryo; B needs relocation, not redesign. Its callers are 6 call sites.
2. **A has no seam.** Tree code is spread over `mclib/bdactor_*` (actor + type + render + static + lightbake),
   `mclib/model_override_registry`, and `GpuStaticPropBatcher` (tree flags in `PropLodGroup`, `treeCanopy`, texture
   tone rules, RT masks). The consumers (batcher, shadows, RT) are engine services and must stay; the tree *policy*
   living inside them is what to extract (as data/tables handed to the services).
3. **Mission trees are game objects** (`TerrainObject` + `TreeAppearance`, collision, LOS cells, destruction, falling).
   Placement is the mission's, not the renderer's. Only the *render representation* is the module's.
4. **Collision is stock forever.** Dual-shape invariant (`docs/tree-override-lod-spec.md`): `treeShape[]` stays collision
   authority; the module only supplies render shapes.
5. **Release excludes tree models** (`release_asset_guard.py:79`), so "module absent" is the shipping default and must be
   a first-class, tested state, not a degraded mode.

## 2. Goals and non-goals

Goals: one named boundary; vegetation can be absent, off, or swapped without touching the engine; content (species) is
data; the same module serves the MC2 tactical camera and a future MW-style cockpit camera; zero perf regression;
identical pixels to today's tree path when the module is on.

Non-goals (milestone 1 and the extraction): changing any look; new draw paths; a new shader family; dynamic loading of
DLLs (static library, link-time on/off only); touching collision/sim; moving the batcher.

## 3. The design

### 3.1 Boundary

One CMake static library target **`mc2_vegetation`** (new dir `Vegetation/`, sibling of `RenderCore/`, `GameAdapters/`),
built into the exe always (no runtime DLL), with this dependency rule (enforced by a checker, like the other module
rules in `scripts/check-*.py`):

```
mc2_vegetation  -->  rendercore (contracts: DrawPacket, PropListRoute, PropLodState, RenderPassContract, gpu_abi)
                -->  header-only math/data it owns (clumps, noise, budget, population cache, forest mask)
mc2_vegetation  -X-> gameos/gameos/*.cpp, mclib/*, code/*     (never includes game or Vulkan-island headers)
engine (gameos, mclib, code)  -->  mc2_vegetation via ONE header: Vegetation/VegetationModule.h
```

Engine-side services the module **consumes** (they stay where they are):

| Service | Provider | What the module hands it |
|---|---|---|
| Static-prop batcher | `GpuStaticPropBatcher` | LOD groups of registered shapes, per-type canopy params, tree texture class, shadow tier (all as plain structs through a `PropRegistrar` interface) |
| Shadow services | CSM / burn-in bake / `static_caster_set` / RT TLAS | caster flags and tiers on the same records (no vegetation-specific shadow path) |
| Lighting | one gather (`GatherLightsParameters`) | tree sun policy as an explicit per-record flag (see section 6, BAKEORD) |
| Terrain | `Terrain`, `TerrainFieldStore`, HardSurfaceCoverage | read-only queries via a `TerrainQuery` interface; forest mask is a *published field* |
| VFX island | `vulkan_vfx_island.cpp` | scatter-card pass registered through the existing render-pass/feature registry (`RenderCore/RendererFeatureRegistry.h`) |
| VFS / mods | `ModelOverrideRegistry` merge, mod layers | a `ContentProvider` view over merged records (the registry keeps loading; the module reads the "tree" class) |

### 3.2 The C++ interface (small, data in, handles out)

```cpp
// Vegetation/VegetationModule.h  -- the only header the engine includes
namespace mc2::veg {

struct ModuleConfig {            // resolved once per session from options + content
    bool treesEnabled;           // RenderOptions::updatedTrees && pack present
    bool scatterEnabled;         // scatter cards on (player option; today MC2_VEGETATION_CARDS)
    uint32_t scatterMaxInstances, scatterDensity;
    bool rtTreeShadows;
};
struct Hooks {                   // engine services, set once at init (no globals)
    PropRegistrar*  props;       // register shape/LOD group/canopy -> opaque TypeHandle
    TerrainQuery*   terrain;     // height, tile class, hard-surface coverage, map extents
    FieldPublisher* fields;      // publish forest-mask positions
    ContentSource*  content;     // enumerate species/packs (merged mod layers)
    ViewSource*     views;       // camera/view packets (tactical or cockpit)
};

bool init(const ModuleConfig&, const Hooks&);               // idempotent; false = module off, engine runs stock
void shutdown();
bool enabled();                                              // single switch the engine reads

// content
PackId  loadPack(std::string_view root);                     // validate + index a species pack (tree-maker or mod)
bool    registerSpecies(PackId, const SpeciesRequest&);      // returns a SpeciesHandle (4 LODs + far proxy + weights)
SpeciesHandle resolveSpecies(StockTreeKey, MissionId);       // mapping.json / mod mapping, deterministic pick key = XY

// mission lifecycle
void missionLoad(const MissionVegetationInput&);             // tree placements (from mission) + terrain; builds scatter population
void missionUnload();

// per frame (engine calls in existing order; no new draw paths)
void update(const FrameInput&);                              // wind clock, scatter survivors dispatch params
void cull(const ViewPacket&);                                // scatter region/cull; trees: nothing (batcher culls records)
void submit(const ViewPacket&, PassKind);                    // scatter draw into the existing VFX pass; trees: no-op
SpeciesLod activeLod(SpeciesHandle, const ViewPacket&, const InstanceKey&);  // exposed for tests/probes only
}
```

Key points: (1) for trees, `submit`/`cull` are intentionally empty -- trees are records inside the batcher and
the batcher stays the one draw path (ARCH-VERDICT: never unify dispatch, unify feed/record/gates; also: never add
a draw path). The module's tree job is **producing records and policy**, not drawing. (2) `SpeciesHandle` carries
what is today scattered as `TreeMakerChain` + `PropLodGroup.tree` + `treeCanopy` + `treeLodTrace`: shapes, per-LOD
distances (or projected-size budgets), shadow tier, two-sided flag, canopy, sway amplitude, texture class. (3) `init`
returning false is the "module absent" state and must leave the engine bit-identical to today's stock trees.

### 3.3 What stays engine-side and what moves

| Moves into `mc2_vegetation` | Stays engine-side |
|---|---|
| species/pack loading + validation (`resolveTreeMaker`, `TreeMakerPack` rules, mapping, variant weights, deterministic pick) | `GpuStaticPropBatcher` storage, cull, indirect draw, LOD routing *mechanism* (the module supplies the policy table) |
| tree render-shape import + scale-to-stock chain (`TreeAppearanceType::init` render half) | collision/LOS/sim tree behavior (`TreeAppearance` stays the actor; it asks the module for its handle) |
| canopy/sway/two-sided/texture-tone policy tables (today in `mapload.cpp`, `finalize_textures.cpp`) | `color_prop_tier1.*` shaders (the tree branch reads the policy columns; moving them is a later, optional step) |
| scatter placement, clumps, noise, budget, population cache, `GosVegetation` | shadow/RT/lighting services |
| forest-mask splat inputs (tree XY list) | `TerrainFieldStore`, terrain island |
| options model rows + gate defaults for vegetation | `RenderOptions` struct, preferences IO (the module declares its rows; the engine owns the store) |

### 3.4 On/off switching

Three independent layers, all resolved in `init` into `ModuleConfig`:

1. **Build**: `MC2_BUILD_VEGETATION` CMake option (default ON). OFF links a ~40-line `Vegetation/null_module.cpp` with the same
   header: `init` returns false, everything else is a no-op. This is the "engine without vegetation module" proof and the
   guard for a lean/headless build and a future non-MC2 game on the engine.
2. **Player option**: the existing "Trees: Classic/Remastered" row (`UpdatedTrees`) plus a scatter row (graphics option on/off,
   high/low per the no-potato-limit rule; replaces the `MC2_VEGETATION_CARDS` env gate as the user surface). Features ship ON
   at full quality with a player option, not a default-OFF gate (lane rules). Today both are off because the *content* is
   not finished, so the module ships with defaults unchanged (trees Classic, scatter off) until the look is signed off.
3. **Content**: a species pack present (and valid) is what makes Remastered real. No pack = `treesEnabled=false`
   (today's `updatedTreesActive()` behavior, `optionsarea.cpp:852` hides the row). Mod packs can force-provide.

### 3.5 How mods add species

Data only, no code. A mod ships `mods/<id>/data/vegetation/pack.json`:
`{ "version":1, "species":[{ "id":"cedar", "form":"conifer", "lods":[{"mesh":"cedar_l0.glb","tris":20000,"edge":1024}, ...x4 ],
"far":"cedar_l3.glb", "weight":9, "twoSided":true, "sway":1.0 }], "mapping":{ "<stock tree shape or appearance>":"cedar" } }`.
Layering reuses the model-override mount order (`modelOverrideMountOrder`, `model_override_registry.cpp`): later mod wins
per key. Compatibility: the current `data/tree_maker/{models.json,mapping.json}` and `data/model_overrides` tree records are
read by a *legacy adapter* inside the module for as long as existing mods and the pack ship in that shape
(`mods/modern-tree-pack-v1`, MC2X-CVE-G, Exodus must keep working), then migrated by a one-shot converter. Validation reuses the
release guard budgets (tris/edge/bytes) as a library function so the same check runs in the engine, the guard and CI.

### 3.6 Serving a cockpit (MW-style) view as well as tactical

The module takes a `ViewPacket` (the existing `RenderCore::ViewPacket`), not a "tactical camera". Concrete requirements,
each one a test:

- LOD selection is by projected size (already true for tree chains: `propLodProjectedDistance`), so an eye-height camera
  with a narrow lens and a high elevated camera pick consistent tiers. The 5x LOD push (`lodDistance *= 5` when updated) goes away in favor of the
  budget rule, and the far-proxy distance is a per-view parameter, not a constant `400*lod` (`bdactor_type.cpp:~851`).
- Near detail: cockpit views see trees from ~2 m at ground level. Needs full LOD0 + bark detail near and a near-fade contract; the species
  pack gets an optional `near` tier (data only). Billboards/proxies must never appear inside a distance the cockpit can reach (proxy
  switch >= eye-height-derived minimum; assert in `registerSpecies`).
- Scatter cards: today tuned for a high camera (`MC2_VEG_MAX_DIST`, fade at half range). Per-view `maxDist`/density in
  `ViewPacket`-keyed params; ground-level cockpit uses the dense survivor path, tactical uses the sparse one. Same shaders, different params.
- Shadow/RT: unchanged (consumers), but the cockpit adds first-person self-shadow of trunks on the mech; that is a caster-flag consumer, not module work.
- Placement stays mission data, so the same map gets the same forest in both views (determinism: pick key = tree XY hash, already `chooseTreeMaker`).
- Camera model remains 360 deg azimuth, 10-90 deg elevation tactical (never "top-down"); proofs must include low-angle views.

### 3.7 Alignment with ARCH-VERDICT

ARCH-VERDICT (`1a7a5f612:.claude/ARCH-VERDICT.md`, on `claude/community-knowledge-pack-1`): "unify DATA, POLICY and
KILL-SWITCHES; never unify DISPATCH or SHADING". The module is that rule applied to one domain:

- **Data**: species records and tree/scatter instance records are the same record shapes the batcher already takes (the registry's
  declared v2 generation-stamped records); the module adds no parallel store.
- **Policy**: tree sun policy, shadow tier, LOD budget, two-sided, canopy -- explicit named fields on the record instead of tree-flag
  special cases scattered through `mapload.cpp`, `shadow.cpp`, `finalize_textures.cpp`, `vk_rt_scene.cpp`. This is what step 6 of the
  verdict (per-class light policy as explicit parameters, `includeSun=false` instead of mutating the global sun) needs from trees.
- **Kill-switches**: one `veg::enabled()` plus the two player options; no new MC2_* env gates (existing ones are retired into options in step 8).
- **No new draw path**: trees remain batcher records; scatter stays on its existing VFX-island pipeline. The module registers into
  `RendererFeatureRegistry`/`RenderPassContract`; it does not own a pass.
- It does **not** attempt the verdict's rejected moves (uber-shader, merged dispatch). It is also gated by the verdict's acceptance bar:
  never land a change whose correctness cannot be shown offline or by a pixel A/B.

## 4. Risks and cost

| Risk | Why | Mitigation |
|---|---|---|
| Perf regression | extra indirection in hot tree paths; far proxy un-batched | module hands records to the batcher once at load; no per-frame module call on the tree path; far proxy remains LOD4 of a lod group in the same bucket; gate = Tracy `Render.GpuStaticProps` + `VKIsl.Props.MainFeed.LODRoute` zone parity (+-2% on the forest benchmark, `docs/battle-benchmark.md`), batch/draw-call count equal |
| Black-tree class | any change to registration order or light bake re-arms | keep the pre-register + pre-bake invariant (`docs/tree-override-lod-spec.md` section 2); step order never touches `needsFullBakeNextFrame`; zero-light-slot counter must stay 0 |
| Pixel drift | policy tables moved by hand | each step is a pure move with a byte/pixel-identical A/B (`tools/visual_verify/ab.py`) on a forest day map and a night map, tactical + low-angle |
| Hot-file conflicts | `bdactor_*`, `mapload.cpp` are touched by parallel lanes (tree-look-13 now) | extract in tiny commits, rebase after `tree-look` lands; first moves are leaf headers with no behavior |
| Mod breakage | tree records read by mods in the legacy shape | legacy adapter inside module; `tests/model_override`, mods lint run per step |
| Ownership confusion | tree *actor* is sim; module is render rep | section 3.3 table; the actor keeps a `SpeciesHandle`, nothing else |
| Release shape | release ships no tree models | "module on, no pack" is a tested state (`test_deploy_tree_pack_default.py`, `release_asset_guard`) |
| Scope creep into lighting | BAKEORD is open | module exposes the tree sun policy flag; fixing BAKEORD is its own ARCH lane, not a precondition |

Cost estimate (engineering, not perf): steps 1-4 are days each and independently shippable; step 5-6 (tree policy extraction) is the real
work (about a week, hot files); steps 7-9 are opportunistic. Runtime cost target: zero (compile-time boundary, load-time registration).

## 5. Extraction plan (each step independently revertable, proof named)

Rule for every step: one commit (or one flag), module-ON identical to today, module-OFF identical to today's Classic trees.
Proof column is the minimum; "pixel-identical" means `ab.py` max abs diff 0 on the listed captures (day forest, night forest, a
low-angle pose, a pulled-back pose, 4096x2160), module on vs the pre-step build.

| # | Step | Touches | Proof |
|---|---|---|---|
| 0 | **Census + contract**: add `docs`-linked checker `scripts/check-vegetation-boundary.py` listing the allowed include edges (initially warns); record baseline LOD/draw counts for the forest benchmark | scripts, docs | checker passes on current tree; baseline captured in `G:/mc2-proofs/veg-module-1/` |
| 1 | **Scaffold**: `Vegetation/` dir, target `mc2_vegetation`, `VegetationModule.h`, `null_module.cpp`, `MC2_BUILD_VEGETATION` option; engine links it but calls nothing | CMake, new files | clean build both ways; unit test `test_veg_module_null` (init false, all no-ops); no behavior diff (hash of deployed exe sections not needed: ab pixel-identical on 1 map) |
| 2 | **Move pure scatter headers** (clumps, noise, budget, hardsurface, population cache, forest mask) into `Vegetation/`; keep forwarding headers at old paths for one release | `GameAdapters/vegetation_*.h`, `terrain_forest_mask.h`, tests | existing `test_veg_*`, `test_terrain_forest_mask`, `test_veg_population_cache` pass unchanged (no logic edits) |
| 3 | **Scatter behind the interface (B)**: `GameAdapters::Vegetation::*` becomes `mc2::veg::` calls; `GosVegetation` + `vk_vegetation_state` move under the module with a `Hooks` struct (terrain query, vfx pass registrar); callers in `gamecam.cpp`, `mission_init_load.cpp`, `saveload_load.cpp`, `mission.cpp`, editor updated mechanically | 6 call sites, adapter | `MC2_VEGETATION_CARDS=1` smoke: `VEG_SUMMARY` identical instance_count/draw_calls; `.vpb` cache key unchanged (test_veg_population_cache); pixel-identical capture with cards on; cards off = no allocation |
| 4 | **Content layer**: `ContentSource` + `loadPack`/`resolveSpecies`; move `resolveTreeMaker`, `TreeMakerPack` validation (shared with `release_asset_guard.py` through one schema + the existing budgets), variants/weights, legacy adapter for `data/tree_maker` + `model_overrides` | `model_override_registry.cpp` (tree half), new module files | `test_tree_maker.py`, `test_release_asset_guard.py`, `test_deploy_tree_pack_default.py`, `tests/model_override`; new unit `test_veg_species_resolve` asserts the same variant list/weights/pick for a table of (shape, mission, XY) captured from the current code |
| 5 | **Species handle for trees (A, render rep)**: `TreeAppearanceType::init` render-shape half and `registerRenderShapes` call `veg::registerSpecies` and keep a `SpeciesHandle`; `TreeMakerChain` becomes a module type; actor behavior untouched | `bdactor_type.cpp`, `bdactor.h`, `bdactor_tree*.cpp` | pixel-identical Remastered captures (module on) incl. `[TREE_LOD]` group log lines identical (lod counts, distances) and zero-light-slot counter 0; Classic trees unchanged |
| 6 | **Policy tables out of the batcher**: `treeCanopy`, texture tone/mip rules, `selfLitTwoSided` choice, `shadowTier`, RT `kMaskTree`, `PropLodGroup.tree` become fields of a `VegPolicy` row supplied at registration; batcher reads fields, not "is tree" | `mapload.cpp`, `finalize_textures.cpp`, `gos_static_prop_batcher_shadow.cpp`, `vk_rt_scene.cpp` | `test_prop_lod_evaluation`, `test_prop_lod_state`, `test_tree_texture_bindings`, `test_prop_array_buckets` unchanged; shader hot-table bytes identical (hash of the per-type blob, `finalize.cpp:66-68`); pixel-identical + Tracy zone parity |
| 7 | **Options + gates**: declare vegetation option rows from the module; fold `MC2_VEGETATION_CARDS/_DENSITY/_MAX/_ATLAS/_MAX_DIST` into options (env kept as dev override only); scatter player option high/low | `Gates`, `GraphicsPanelModel.h`, `QualityPresets.h`, `RenderPassContract.h` | `test_graphics_panel_model`, `test_preferences`, `test_quality_presets`, `test_gate_parity.py`, gate checkers; defaults unchanged (trees Classic, scatter off) |
| 8 | **View-driven LOD (cockpit readiness)**: `ViewPacket`-keyed LOD distance/density params, remove the `x5` and `400*lod` constants in favor of the budget rule, add `near` tier + min-proxy-distance assert | module, `bdactor_type.cpp` | unit tests for LOD choice at synthetic tactical and cockpit view packets; tactical pixel-identical; new cockpit-pose capture reviewed by eye (owner thumbs-up is the proof) |
| 9 | **Enforce the boundary**: checker from step 0 becomes an error; delete forwarding headers; add `MC2_BUILD_VEGETATION=OFF` to CI | scripts, CMake | OFF build links and the `veg` null test + a smoke run with stock trees pass |

Stop conditions: any step whose A/B is not pixel-identical, any zero-light-slot count above 0, any Tracy forest zone regression above
noise, or any mod regression stops the extraction at that step; everything before it still stands.

## 6. Interaction with in-flight and open work

- **tree-look-13 / `claude/tree-look-9`** is changing tree code in `mclib/bdactor_*` and the maker; the extraction (steps 4-6) starts only
  after it merges. Steps 0-3 (scatter + scaffold) do not touch those files and can start sooner.
- **BAKEORD (open ARCH defect)**: trees deactivate the sun across their bake (`bdactor.cpp:538`); once step 6 makes sun policy an
  explicit per-record field, the ARCH light-gather chokepoint can consume it. Not a precondition.
- **Release (owner 12-05)**: no tree models ship; module ON + no pack is the shipping state and gets its own test in step 4.
- **Grass/scatter on GL**: `.claude/VK-PARITY-GAPS.md:63` says the legacy GL card shaders had no VK twin; the VK scatter pipeline is
  the live one, so step 3 moves only VK-era code.
- Memory goals this serves: "openBattletech engine" (render separation), perf-first <1 ms CPU/GPU (hence zero-cost-at-runtime rule),
  never trade looks (module changes no pixels), features ship ON with a player option.

## 7. Open questions for the owner (options, recommendation first; none blocks the start)

1. **Scope of "vegetation".** (a) trees + scatter cards in one module; (b) trees only; (c) scatter only first. *Recommend (a)*: one switch and one
   content story; the plan already stages scatter (steps 2-3) before trees (4-6).
2. **Module binding.** (a) static library, build-time on/off + runtime option; (b) real DLL plugin. *Recommend (a)*: the perf budget and
   Vulkan resource sharing make a DLL boundary pure cost; revisit only if third parties must ship vegetation code.
3. **Mod content format.** (a) new `data/vegetation/pack.json` with a legacy adapter for `tree_maker` + `model_overrides`; (b) keep the
   current formats forever. *Recommend (a)*: the legacy adapter keeps every existing mod working, the new file gives species a stable contract.
4. **When to start the tree half (steps 4-6).** (a) after tree-look-13 merges; (b) now in a separate worktree and rebase. *Recommend (a)*:
   the hot files are the conflict magnet; scatter work (steps 1-3) can start tonight with no conflict.
5. **Defaults.** Keep trees Classic and scatter off until the Remastered look is signed off (*recommended*), or turn scatter on first as a
   low-risk visible win.
6. **Cockpit near-detail tier.** Author a `near` bark/leaf tier in the tree maker now (data-only field, ignored by the tactical view), or wait for
   the cockpit camera lane. *Recommend adding the empty field in step 8 and authoring content later.*
7. **Name.** `mc2_vegetation` (MC2-flavored) vs `obt_vegetation` (openBattletech engine namespace). *Recommend `mc2_vegetation` target now,
   `mc2::veg` namespace; the rename is mechanical when the engine-level rename happens.*

## 8. Method and limits of this audit

Source-only read at `2cb05fad3` (thin worktree, no build, no run). Line numbers tagged `~` were read from a scan, not re-verified
after edits; symbols are authoritative. `tree-look-9` content was not read and may already have changed the tree-type init, the
far-proxy construction or the maker's output; section 1.2 should be re-checked against it before step 4. The ARCH-VERDICT / ARCH-*
documents live on `claude/community-knowledge-pack-1` (`1a7a5f612`), not on this base; read them with
`git show 1a7a5f612:.claude/ARCH-VERDICT.md`. No perf numbers are claimed; the perf gates in section 4 are acceptance criteria, not measurements.

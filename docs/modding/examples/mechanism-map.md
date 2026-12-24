<!-- doc-status: current | reviewed:2026-12-03 -->
# Data-modding mechanism reference

This page lists, for each kind of data a mod can change, where the game reads it, which variables gate it, the path a mod ships, and its status. It names source files and functions rather than line numbers, so search for the symbol. It assumes you have set up a mod as in [getting-started.md](getting-started.md).

The game reads most `MC2_*` switches named below only when `MC2_DEV=1` is set too. The few that work without it, such as `MC2_ACTIVE_MOD`, `MC2_LOG` and `MC2_UNIT_PROFILE_DATA`, are listed as `kPlayerEnv` in `Gates/gate.cpp`.

## Concepts

- **Entry point**: the function that reads the data. **Gate / env**: the variable or `mod.json` field that turns it on or changes it. **Drop path**: where the file goes under `mods/<id>/`.
- Every drop path goes through `File::open` (`mclib/file.cpp`), so a mod's copy wins over the stock one, unless a row says otherwise.

## Mod overlay core

The overlay lives in `mclib/vfs.cpp` (it used to live in `mclib/file.cpp`; `File::open` in `mclib/file.cpp` now asks `mc2::vfs` for the winning provider).

| Mechanism | Entry point | Gate / env | Drop path | Status |
|---|---|---|---|---|
| Mod activation | `InitModSearchPaths`, `mclib/vfs.cpp` | `MC2_ACTIVE_MOD` (unset = base game, or stock campaign plus any `MC2_MOD_DEPS` add-ons) | — | Shipped, this checkout. `MC2_ACTIVE_MOD` is re-read on every mount (the in-game mod picker changes it at run time), so nothing caches it. Two ids are never mounted as the active mod: `magic-brain-1.45` (AI-rule profile) and the bundled `mc2-industrial-kit` / `mc2-vehicle-kit` art |
| Priority order (scratch > active > deps > base > FastFile > CD) | `InitModSearchPaths`, `mclib/vfs.cpp` (index build, highest-priority-first, first-wins) | — | — | Shipped. The `.scratch` layer (below) sits on top of the active mod |
| Dependency chain mounting | `InitModSearchPaths`, `mclib/vfs.cpp` | `mod.json` `"dependencies"` array, plus `MC2_MOD_DEPS` (comma/semicolon list, highest priority first, appended after the manifest deps and de-duplicated) | `mods/<dep-id>/data/...` | Shipped. Dependency lists are expanded transitively for the compat packs, and installed content packs (non-campaign packs with a `mod.json`) mount as extra dependencies automatically |
| Scratch layer | `InitModSearchPaths`, `mclib/vfs.cpp` | `MC2_SCRATCH` (`0` = kill-switch; presence of files is the opt-in) | `mods/<active>/.scratch/data/` | Shipped. Indexed before the active mod so it wins; walked fresh every launch (never cached); engine reads only. Not mounted in stock-campaign mode |
| `mod.json` parser (minimal JSON extractor) | `ReadModJson`, `mclib/vfs.cpp` | — | `mods/<id>/mod.json` | Shipped. Reads `id`, `name`, `dependencies`, `capabilities`, `type` and `campaign`; a manifest with no `id` is treated as absent (the folder name becomes the id and deps come from `MC2_MOD_DEPS`). Other fields such as `description` are for the in-game picker and tooling, not the VFS |
| Whole-file index build | `IndexModData`, `mclib/vfs.cpp` | — | recurses `mods/<id>/data/`, dot-files/dirs skipped | Shipped |
| Key normalization | `NormalizeKey`, `mclib/vfs.cpp` | — | — | lowercase + `\`→`/`, case/slash-insensitive matching |
| Mod index disk cache | `TryLoadModCache`/`WriteModIndexCache`/`LoadModIndexCache`, `mclib/vfs.cpp`; signature in `mclib/mod_cache_sig.h` (`ComputeModDataSignature`) | `MC2_REBUILD_MOD_CACHE` (any value forces rebuild) | `mods/<id>/.modindex-cache` (auto-generated) | Shipped. Invalidation = v2 tree signature: one full recursive walk of `data/`, comparing file count + max mtime, so content edits, deep adds/removes and renames are caught; `MC2_REBUILD_MOD_CACHE` remains the manual override ([the index cache](getting-started.md#the-index-cache)) |
| File-resolve diagnostics | `EmitResolveRecord` and `InitModSearchPaths` (env parse), `mclib/vfs.cpp`; miss counters in `File::open`, `mclib/file.cpp` | `MC2_LOG_FILE_RESOLVE` (0/1/2), `MC2_RESOLVE_TRACE_FILE` (path, level-2 only) | — | Shipped |

## Launcher / packaging tooling

| Mechanism | Entry point | Gate / env | Drop path | Status |
|---|---|---|---|---|
| In-game mod picker | `GuiRuntime/PlayerFrontEnd.cpp` | Applies `MC2_ACTIVE_MOD` and `MC2_MOD_DEPS` before campaign start | scans `<install>/mods/*/mod.json` | Shipped; the standalone native launcher is retired |
| Mod packager (`pack`) | `tools/mc2mod/mc2mod.py`, `cmd_pack` | — | writes `<id>-<version>.mc2mod` | Shipped. Dot-prefixed entries are excluded; the zip is reproducible (pinned member timestamps) |
| Package integrity check (`verify-lite`) | `tools/mc2mod/mc2mod.py`, `cmd_verify_lite` | — | re-hashes every archive member vs `package.json` | Shipped |
| Installer (`install`) | `tools/mc2mod/mc2mod.py`, `cmd_install` (delegates to `install_retained` in `tools/mod_install/management.py`) | Canonical-root guard `_is_canonical_deploy` / `_CANONICAL_DEPLOY_ROOTS` (refuses the maintainers' own dev installs; no override flag in v1) | `<deploy>/mods/<id>/` + `.install-receipt.json` | Shipped. Verifies the archive, installs into private staging, then swaps it in and retains the previous version. Use your own deploy dir, not a project canonical root |
| Uninstaller (`uninstall`) | `tools/mc2mod/mc2mod.py`, `cmd_uninstall` | `--force` to override modified/missing-file check | reads `.install-receipt.json` as ground truth | Shipped |
| Publisher (`publish`) | `tools/mc2mod/mc2mod.py`, `cmd_publish` | Same canonical-root guard applied to the registry directory | packs if given a mod dir, runs the verify-lite gate, then writes `<registry>/packages/` and `registry.json` | Shipped, pure-local (no network) |
| List / rollback / conflict check | `mc2mod.py` `list`, `rollback`, `check` subcommands (`tools/mod_install/management.py`) | `rollback` also refuses canonical roots | retained versions under `<deploy>/mods/.trash/` | Shipped. `check` predicts the active-chain path and `models.json` conflicts without launching the game |
| Offline resolution replica (for tooling, not the engine) | `tools/mod_install/resolver.py` | — | mirrors the `mclib/vfs.cpp` resolution ladder for `mc2mod check`/CI parity smoke | Shipped, tooling-only. Its docstring still cites the old `file.cpp` locations; the engine is the oracle |

## Weapons / equipment (`compbas.csv`)

| Mechanism | Entry point | Gate / env | Drop path | Status |
|---|---|---|---|---|
| Master component table load | `MasterComponent::loadMasterList`, `mclib/cmponent.cpp` — called with fixed size 255 from `Mission::initGameSystemGeneral` (`code/mission_init.cpp`), `Mission::loadGameSystemGeneral` (`code/saveload.cpp`) and the cold-logistics load in `code/logisticsdata_init.cpp` | — | `data/objects/compbas.csv` | Shipped. **Fixed 255-row table** — you cannot add row 256; "adding" a weapon means filling a row whose `Type` column is `undefined` |
| Row parser | `MasterComponent::initEXCEL`, `mclib/cmponent.cpp` | — | — | Shipped. Column 0 = `masterID` (must match the row's own position); `Type` column `"undefined"` → the row is skipped and `loadMasterList` resets it to the free sentinel (`masterID=-1`, empty name) |
| Weapon/component display name + abbreviation | `initEXCEL`, `mclib/cmponent.cpp` (`COMPONENT_NAME_START=32000`, `COMPONENT_ABBR_START=33000`) | — | string resource IDs `32000+masterID` / `33000+masterID`, resolved via `cLoadString` (`GameOS/gameos/MC2Strings.cpp`) from the `.fit` string tables under `data/defs/text/en_us/` (stock slots live in `mc2res_legacy.fit`) | **TRAP (softened)**: the string table still wins. The CSV's `Name` column is now only a fallback, used when the string slot is blank, a spreadsheet `undefined` placeholder or a `<missing-string` marker (`mc2::names::usable`, `code/unit_display_name.h`); likewise the abbreviation falls back to the name. To rename a weapon whose slot already holds real text you still must edit the string-resource `.fit` at the matching ID |
| Weapon FX binding | `compbas.csv` col `Special FX ID` → `MasterComponent::getWeaponSpecialEffect()` (`mclib/cmponent.h`) → `effects.csv` row lookup (`WeaponEffects::init`, `mclib/weaponfx.cpp`) | — | `data/objects/compbas.csv` (col) + `data/objects/effects.csv` (row) | Shipped, pure data. Full chain documented in [`docs/gosfx-modder-dropin-path.md`](../../gosfx-modder-dropin-path.md) |

## Mechs

| Mechanism | Entry point | Gate / env | Drop path | Status |
|---|---|---|---|---|
| Variant block layout | `BattleMech::init(DWORD variantNum)` / `initFromChassis`, `code/mech_loadout.cpp` — variant name at row `23 + 97*variantNum`, armor block at `115 + 97*variantNum`, inventory rows `26 + 97*variantNum + curItem` xref `masterID` via column 5 (an optional string-id alias column is also accepted, `resolveOptionalEquipmentIdColumn`) | — | `<chassis>.csv` (e.g. `data/objects/atlas.csv`) | Shipped. Pure-data variant add = append a new 97-row block to the chassis CSV. New **archetypes** (`ObjectClass` enum) need engine code — out of scope for data mods |
| Mech mesh import opt-in | `[Import]` block `Source=<base>` probe, `Mech3DAppearanceType::init`, `mclib/mech3d_type.cpp`; LOD0-only gate in the same function | Compile-time `ENABLE_ASSIMP_IMPORTER` (`CMakeLists.txt`, default `ON` — no rebuild needed on a stock build); runtime gate `MC2_ASSIMP_MECH_IMPORT` (below) | `data/tgl/<mech>.ini`, `[Import]` block (optional `AnimHost=` names a stock mech whose gesture timing the imported model borrows) | Shipped. Only LOD0 uses the modern importer; every other LOD slot and every mech without an `[Import]` block takes the original `.ase` path unchanged |
| Import format probe order | `TG_TypeMultiShape::LoadFromFile`, `mclib/msl_load.cpp` | — | probes `<base>.glb` then `<base>.fbx`, falls back to `<base>.ase` on any failure | Shipped |
| Import permission gate | `Mech3DAppearanceType::init`, `mclib/mech3d_type.cpp` | `MC2_ASSIMP_MECH_IMPORT` (default on; a value starting with `0` kills it; explicit `1` allows loose imports) | — | Shipped. An `[Import]` block is honoured when the explicit gate is `1`, or when the mod that owns the `.ini` declares the `imported_mechs` capability in `mod.json`. Without either, loose legacy overrides are ignored (base data ships a broken Z-up Flea GLB) |
| glTF import tuning | `axisMap`/`s_gltfAxis`/`applyYaw`, `mclib/assimp_importer.cpp`; fixed mech axis `mechToMC2Pos` | `MC2_GLTF_AXIS` (0-3), `MC2_GLTF_YAW_DEG` (degrees) | — | Shipped, runtime-tunable without rebuild for static/prop imports. Mech imports use a fixed axis mapping (equivalent to axis 2). `MC2_GLTF_YOFF` and `MC2_GLTF_GROUND` are **removed**: the Y offset is hard-wired to 0, and grounding is now a per-call `autoGround` argument to `ImportGeometryFromFile` (`false` for stock-derived prop overrides). Static GLBs are also cached in a native cook cache keyed by these values |
| Mech animations | Stock gestures via legacy `Gestures0..N` `.ini` blocks; imported skeletal GLB clips via `mclib/mech_anim_runtime.h` (implementation in `mclib/assimp_importer.cpp`), clip/grounding metadata from the GLB's `<stem>.package.json` sidecar (`LoadMechPackage`) | `MC2_MECH_IMPORT_ANIMATE` (default on when a mounted package declares `imported_mechs`; explicit `0` turns it off) | `data/tgl/<mech>.ini` + `<mech>.glb` + `<mech>.package.json` | Shipped for packaged mechs (clips chosen from the current stock gesture, speed and turn state). A plain loose GLB with no package sidecar remains a static mesh driven by the legacy gesture frames |
| Removed env vars | — | `MC2_ASSIMP_IMPORT` (old runtime killswitch) and `MC2_ASSIMP_TRACE` | — | **REMOVED** — the importer is gated only by `ENABLE_ASSIMP_IMPORTER` at compile time plus `MC2_ASSIMP_MECH_IMPORT` above; nothing reads the other two any more. Ignore them in older docs and tooling metadata |

## Buildings, props, trees, vehicles

| Mechanism | Entry point | Gate / env | Drop path | Status |
|---|---|---|---|---|
| Render-only model override registry | `ModelOverrideRegistry::instance()`, `parseManifest`, `mergeFromFile`, `mclib/model_override_registry.cpp` | — | `data/model_overrides/models.json` (top-level `{"overrides": [...]}`), also one per mounted provider | Shipped. `instance()` merges every provider's `models.json` (and `conditions.json`) in VFS priority order, so the highest-priority provider wins a duplicate key and every other key survives. Entry: `{"type":"model","renderOnly":true,"fallback":"stock","scale":1.0,"replaces":"<class>:<name>","source":"<file>.glb"}` — `type` must be exactly `"model"`, `renderOnly` must be `true`, `fallback` must be exactly `"stock"`, and `scale` must be exactly `1.0` (any other value drops the entry and logs why, MVP limitation). Optional keys: `materials`, `lods`, `destroyed`, `conditions` (`worn`/`abandoned`), `lateCoverageFringe` |
| Class restriction | `parseManifest`, `mclib/model_override_registry.cpp` | — | `replaces` must be `"staticProp:<name>"`, `"tree:<name>"` or `"vehicle:<name>"` | Shipped — no other override class is accepted. The old doc said only prop and tree; vehicles were added later |
| Static-prop resolve seam | `BldgAppearanceType::init`, `mclib/bdactor_type.cpp` (`ModelOverrideRegistry::instance().resolveBuilding(...)`, which tries `staticProp` then `tree`) | — | — | Shipped. Imports with `autoGround=false` and baked node transforms (`importOverrideRenderShape`) — the glTF must carry its own stock-matching pivot. A user-supplied loose building asset takes priority over the bundled kit |
| Tree resolve seam | `TreeAppearanceType::init`, `mclib/bdactor_type.cpp` (`ModelOverrideRegistry::instance().resolve("tree", ...)`) | — | — | Shipped. Trees use the common static override frontend: baked node transforms and authored pivot, `autoGround=false` |
| Vehicle resolve seam | `mclib/gvactor.cpp` and `mclib/gvactor_geometry.cpp` (`ModelOverrideRegistry::instance().resolve("vehicle", ...)`) | — | `replaces: "vehicle:<name>"` | Shipped. Honoured only when the vehicle's `.ini` and the `models.json` come from the same mod layer, or the `.ini` is stock |
| Override trace | `[MODOVERRIDE_TRACE]` lines in `mclib/bdactor_type.cpp`, `bdactor_static.cpp`, `bdactor_tree_static.cpp`, `bdactor_render.cpp`, `bdactor_sidecar.cpp` and the `GameOS/gameos/gos_static_prop_*` files | `MC2_MODOVERRIDE_TRACE` | — | Shipped, logs live appearance-name matches to stderr |
| Content pipeline | `tools/content_pipeline/cook.py` | - | IR -> validated GLBs, texture tiers and `models.json` | Shared by stock, kit, catalog and tree frontends; see `docs/content-pipeline.md`. |

## Missions

The old monolithic `Mission::init` is split into phase functions across `code/mission_init.cpp`, `code/mission_init_load.cpp` and `code/mission_init_parts.cpp`; the entry points below name the phase function.

| Mechanism | Entry point | Gate / env | Drop path | Status |
|---|---|---|---|---|
| Mission definition load | `Mission::initMissionFile`, `code/mission_init.cpp` — `FitIniFile::open` → mod-aware `File::open` (`mclib/inifile.cpp`, `mclib/file.cpp`) | `MC2_ACTIVE_MOD` | `data/missions/<stem>.fit` | Shipped. Whole-file shadow — see [`mission-edit`](mission-edit/) |
| Terrain/object pak | `Mission::initTerrain`, `code/mission_init.cpp` — `PacketFile::open` → `File::open` (`mclib/packet.cpp`) | — | `data/missions/<stem>.pak` | Shipped. **Stem-derived from the mission name** — no `.fit` key selects the map. A failed open is a hard stop |
| Mission script | `Mission::initMissionScript`, `code/mission_init.cpp` (`[Script]` `ScenarioScript`; ABL opens route through `File::open` in `ablFileOpenCB`, `code/ablmc2.cpp`) | — | `data/missions/<script>.abl` + core libraries `orders`/`miscfunc` (required), `corebrain` and `mc2xcore` (optional, whichever a mod provides) via the `kAblCoreLibs` table in `Mission::initAblCoreLibs` | Shipped, overlay-covered |
| Pilot profiles + AI brains | `Mission::loadWarriors`, `code/mission_init_load.cpp`; `Mission::addMover`, `code/mission_movers.cpp` (`warriorPath`, `mclib/paths.cpp`) | — | `data/missions/profiles/<name>.fit` / `<brain>.abl` | Shipped, overlay-covered |
| Time limit | read `Mission::initDisableAndObjectives`, `code/mission_init_load.cpp`; HUD countdown `code/controlgui_render.cpp`; timeout loss `Mission::updateTermination`, `code/mission_update.cpp` | — | `[MissionSettings]` `TimeLimit` (seconds; `-1` = none) | Shipped. MP session settings override the `.fit` |
| Resource points | `Mission::initMissionSettings`, `code/mission_init.cpp` | `-rps <N>` cmdline overrides (`MaxResourcePoints`, `code/mechcmd2_cmdline.cpp`) | `[MissionSettings]` `ResourcePoints` | Shipped. MP overrides too |
| Objectives | `Team::loadObjectives` (`code/team.cpp`) → `CObjectives::Read` → `CObjective::Read` (`code/objective.cpp`). Version-1 files use blocks `Team<N>Objectives`; version-2 files (an `[Objectives Version]` block) hold team 0 only, in `[Objectives]` / `[Objective<M>]` | — | `[Team<N>Objective<M>]` (+`Condition`/`Action` blocks) | Shipped. **TRAP**: literal `Title`/`Description` edits are ignored while `TitleUseResourceString` / `DescriptionUseResourceString` = TRUE (`CObjective::LocalizedTitle`) — flip the boolean |
| Unit roster (parts/warriors) | `Mission::initTeamsAndCommanders` and `Mission::initPartsLoad` (`[PartN]`), `Mission::loadWarriors` (`[WarriorN]`) | — | `[PartN]`/`[WarriorN]` blocks | Shipped for field edits. **TRAP**: home-commander units ignore `.fit` paint colors — player prefs win (`Mission::createPartObject`, `code/mission_movers.cpp`) |
| Mission quick-start | `-mission <stem>` (single dash), parsed in `code/mechcmd2_cmdline.cpp` (`justStartMission`), started in `code/mechcmd2_frame.cpp` → `Mission::init(..., MISSION_LOAD_SP_QUICKSTART, ...)` (skips logistics) | — | — | Shipped. `--mission` (double dash) is the smoke harness and is refused without `MC2_SMOKE_MODE` (argument parse in `GameOS/gameos/gos_smoke.cpp`) |
| Mod campaign injection | Campaign `.fit` files under each mod's `data/campaign/` are enumerated by `scanModCampaigns` (`GuiRuntime/PlayerSettings.h`) and offered through `PlayerFrontEnd::otherModCampaigns` (`GuiRuntime/PlayerFrontEnd.cpp`) to the load-campaign list (`LogisticsSaveDialog::initDialog`, `code/logisticsdialog.cpp`); the add-on/campaign split lives in `mclib/campaign_mod_catalogue.h`; campaign parse `LogisticsMissionInfo::init`, `code/logisticsmissioninfo.cpp` | `MC2_ACTIVE_MOD` | `mods/<id>/data/campaign/<name>.fit` | Shipped. Worked example: [add-a-campaign.md](../../howto/add-a-campaign.md). A mod with `"type": "campaign"` but no campaign file is listed nowhere |

## In-game debug UI (not a data mod, but relevant while iterating)

| Mechanism | Entry point | Gate / env | Status |
|---|---|---|---|
| ImGui runtime enable | `isEnabled()`, `GuiRuntime/GuiRuntime.cpp` | `MC2_IMGUI` (default ON; only a value starting with `0` disables it) | Shipped |
| Graphics Options window | `GraphicsOptionsWindow::draw`, `GuiRuntime/GraphicsOptionsWindow.cpp` | Hotkey `Ctrl+Shift+G` (in-game, no env var) | Shipped |
| Object Inspector | `isEnabled()`, `GuiRuntime/EditorInspector.cpp` | `MC2_IMGUI_INSPECTOR` (default ON; only a value starting with `0` disables it) | Shipped |
| Panel dispatch | `GuiRuntime::Render()`, `GuiRuntime/GuiRuntime.cpp` | — | Hardcoded C++ call list (`EditorInspector::drawImGui()`, `GraphicsOptionsWindow::draw()`, plus other fixed panels such as the cliff-decal and tune-mode panels) — **no data-driven panel registry exists** |

## Equipment ADD and unit-profile data (gated)

These two gates used to live only on an unmerged branch. They are present on this checkout now, but both default off, so stock behaviour is byte-identical.

| Mechanism | Where it lives | Gate / env | Status |
|---|---|---|---|
| Equipment ADD (new equipment beyond the stock rows: a mod's new `EquipmentDefinition` with an explicit `LegacyMasterId` naming an `undefined` compbas ordinal materializes as a live row at load) | `code/equipment_registry.h` (`mc2EquipmentAddEnabled`, `equipmentPackageAccessAllowed`), `code/equipment_registry_engine.cpp`, `code/logisticsdata_init.cpp` | Legacy env pair `MC2_EQUIPMENT_ADD` **and** `MC2_UNIT_PROFILE_DATA` (any non-`0` value), **or** the mod declares the `equipment_add` capability (in `mod.json`, or implied by a `data/defs/equipment/` folder in the active mod); `MC2_EQUIPMENT_ADD=0` (exactly `0`) is a kill-switch for the package route | Shipped, opt-in. Defs live at `data/defs/equipment/<namespace>/<slug>/equipmentdef.fit` |
| Unit-profile data-source flip | `code/unitprofile.cpp` (`mc2UnitProfileDataEnabled`, `mc2UnitDefinitionSourceIsGenerated`), `GuiRuntime/PlayerFrontEnd.cpp` | `MC2_UNIT_PROFILE_DATA`, `MC2_UNIT_DEFINITION_SOURCE=generated`, `MC2_EQUIPMENT_DEFINITION_SOURCE=generated` | Shipped, opt-in. The in-game picker's "generated definitions" option sets all three for the session. Do not tell modders to set these unless they are following a doc that needs them (the CSV-block technique in `variant-add` and `weapon-add` works without them) |

## Examples

- Whole-file table edit: [weapon-edit](weapon-edit/README.md), [weapon-add](weapon-add/README.md), [variant-add](variant-add/README.md).
- Mission file edit: [mission-edit](mission-edit/README.md).
- Texture and sound replacement: [texture-override](texture-override/README.md).
- Model override registry: [building-import](building-import/README.md), [tree-import](tree-import/README.md).
- Mech `[Import]` block: [mech-import](mech-import/README.md).
- Visual tuning profile and panels: [imgui-editing](imgui-editing/README.md).

## Related

- [getting-started.md](getting-started.md): set up, run and pack a mod.
- [docs/howto](../../howto/README.md): task pages with samples run in the game.
- `docs/content-pipeline.md`: the cook pipeline behind `models.json`.

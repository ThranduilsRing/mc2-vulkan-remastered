<!-- doc-status: current | reviewed:2026-12-03 -->
# Example Mod: Replace a Building's Model (`building-import`)

Swap the stock **hangar** building for your own glTF model — render only,
no gameplay/collision change — using MC2's static-prop **model override
registry**.

> **AVAILABILITY**
> - **Works on:** this checkout. The registry is `mclib/model_override_registry.{h,cpp}`; the building resolve seam is `BldgAppearanceType::init` in `mclib/bdactor_type.cpp` (`ModelOverrideRegistry::instance().resolveBuilding`), and the tree seam is `TreeAppearanceType::init` in the same file.
> - **Entry point:** `data/model_overrides/models.json`, in the install **and** in every mounted mod (`mods/<id>/data/model_overrides/models.json`). `ModelOverrideRegistry::instance()` merges them all (§2).
> - **No env var turns this mechanism on or off** — it is always active; an empty/missing `models.json` is a safe no-op (stock renders).
> - **Diagnostics:** `MC2_MODOVERRIDE_TRACE=1` (discovery + apply trace, see §3; registered in `Gates/gate_table.json`). Unset by default.
> - **Build:** no rebuild needed — the CMake option `ENABLE_ASSIMP_IMPORTER` defaults `ON`.
> - **Mod overlay:** this mechanism *is* mod-aware. Your mod's `models.json` is merged with the install's (it does not shadow it whole-file), and the override `.glb` is read through the same file layer as other mod files. See §2 before you copy anything.

If you haven't read [`../getting-started.md`](../getting-started.md) (mod folder anatomy, `MC2_ACTIVE_MOD`, the in-game mod picker, `mc2mod.py` lifecycle) and [`../mechanism-map.md`](../mechanism-map.md) (reference table for every mechanism), do that first — this page only covers what's specific to building/prop model overrides.

**Props = this pipeline.** There is exactly one data-driven way to replace a static prop or tree's *visual* mesh: the model override registry described here. It is not gated behind an experimental flag — it is the real, shipped mechanism (the game itself ships tree overrides through it — see §2).

---

## 1. What you'll build

A tutorial-sized mod that replaces the stock **hangar** building (`data/tgl/hangar.ini`, appearance name `hangar`) with a simple textured box, so the change is unmistakable in-game. The box reuses the stock `a_hangar` texture tile that already ships with the game — no new texture asset needed.

You will see: every hangar building in the mission becomes a plain box the same footprint/height as before. Collision, pathing, and the minimap footprint are **unchanged** — only the drawn mesh changes (this is "render-only": see §5).

## 2. How the mod's `models.json` is picked up

[`../getting-started.md`](../getting-started.md) describes the whole-file-shadow overlay used by most mod files: a file at `mods/<id>/data/...` replaces the base file at the same path. **`models.json` is different: it is merged, not shadowed.**

`ModelOverrideRegistry::instance()` builds its record list from every *provider directory*, lowest priority first (`modelOverrideProviderDirs` / `modelOverrideMountOrder` in `mclib/model_override_registry.cpp`):

1. the install's own `data/model_overrides/` (this is where the game's stock overrides live),
2. then each mounted mod's `mods/<id>/data/model_overrides/` — the active mod's `dependencies` (and any `MC2_MOD_DEPS` add-ons) first, the active mod last, in the same order the file overlay mounts them (`InitModSearchPaths` in `mclib/vfs.cpp`).

Each provider's `models.json` is read directly from that provider's own directory (a plain `std::ifstream`; it is deliberately *not* resolved through the overlay, because one overlay winner would hide the others) and merged into the registry:

- A **later provider wins a duplicate key** (`class:name`); every non-duplicate key from every provider survives. Within a single file the first entry wins.
- `source` paths are resolved **relative to the directory of the `models.json` that declared them** (`manifestDir` on the record), so a mod's `source` points at `mods/<id>/data/model_overrides/<source>`.
- The glTF import that follows a resolved override reads through the engine's file layer (`ContentIO` in `mclib/assimp_importer.cpp` calls `File::open`/`fileExists`), so it is overlay-aware too.

Practical consequences:

1. **Install it like any other mod.** Copy the `mod/` folder to `<install-dir>/mods/building-import/` (or use `mc2mod.py install`, §4.3). There is no hand-merge step, and your entry never clobbers the install's existing overrides.
2. **The mod must be mounted.** Either set `MC2_ACTIVE_MOD=building-import` yourself, or switch it on in the game (this example's `mod.json` has no `type`, so the game lists it as an add-on you can enable in the mod rows of the game rules dialog). Mounting is by relative path, so run `mc2.exe` from your game folder.
3. **The install ships tree overrides of its own** (`data/model_overrides/models.json` has `pine1..3` and `tc1_1..4` records). They are untouched by your mod; `mc2mod.py check --deploy <install-dir> --active building-import` prints a `WARN models key ... winner=[..] loser=[..]` line if two layers claim the same key.

## 3. Discover a real appearance name with `MC2_MODOVERRIDE_TRACE`

You need a stock building's `appearanceName` — the string after the `:` in `"replaces": "staticProp:<name>"`. Don't guess it; discover it:

```powershell
cd <your-game-folder>
$env:MC2_MODOVERRIDE_TRACE = "1"
.\mc2.exe
```

Start a mission, then watch stderr (or the log if your build redirects it) for lines like:

```
[MODOVERRIDE_TRACE] staticProp 'hangar'
[MODOVERRIDE_TRACE] staticProp 'quonset2'
[MODOVERRIDE_TRACE] staticProp 'sandbagbunker'
...
```

This fires once per static-prop appearance actually loaded by the mission, **whether or not an override exists for it** (`BldgAppearanceType::init`, `mclib/bdactor_type.cpp`) — it's a full inventory, not just hits. The name is the base file name from the building `.ini`'s `TGLData` block (`FileName0` for LOD-chained buildings, `FileName` otherwise), captured into `bldgBaseName` before the registry lookup. Pick a mission that actually places a hangar; the trace tells you what each mission loads. Tree appearance names come from the equivalent `[MODOVERRIDE_TRACE] tree '<name>'` line.

```powershell
Remove-Item Env:MC2_MODOVERRIDE_TRACE
```

## 4. Install the example

### 4.1 What's in this folder

```
mod/
  mod.json                              <- mod id/name/version (read by the overlay and the in-game picker)
  data/
    model_overrides/
      models.json                       <- the override entry, merged into the registry at startup (§2)
      cooked/hangar_demo_box/
        hangar_demo_box.glb             <- the model actually loaded (referenced by models.json's "source")
        manifest.json                   <- asset-cook manifest (provenance/validator input, not read at runtime)
        materials.json                  <- material fragment used to author manifest.json (not read at runtime)
        models.generated.json           <- the models.json fragment this asset would contribute (not read at runtime)
        staged.json                     <- intermediate cook-pipeline staging record (not read at runtime)
      source/
        hangar_demo_box.glb             <- pre-cook authoring copy, byte-identical to the cooked one here (kept for reference)
  tools/
    make_placeholder_glb.py             <- regenerates the box glTF from scratch (pure stdlib, no Blender needed)
```

Only two files are load-bearing at runtime: `data/model_overrides/models.json` and `data/model_overrides/cooked/hangar_demo_box/hangar_demo_box.glb`. Everything else is authoring/provenance/tooling.

### 4.2 Copy the mod into your game folder

```powershell
$game = "<path-to-your-game-folder>"   # your own copy of the game, not a development deploy
Copy-Item -Recurse -Force ".\docs\modding\examples\building-import\mod" "$game\mods\building-import"
```

Then mount it for a run (see §2):

```powershell
cd $game
$env:MC2_ACTIVE_MOD = "building-import"
.\mc2.exe
```

The entry that `models.json` carries, for reference (use the same shape in a mod of your own):

```json
{ "type":"model","class":"staticprop","replaces":"staticprop:hangar","source":"cooked/hangar_demo_box/hangar_demo_box.glb","renderOnly":true,"scale":1.0,"fallback":"stock" }
```

In a mod of your own, ship only your records in your own `models.json`; do not copy the install's file.

### 4.3 `mc2mod.py` — pack, verify-lite and install

`tools/mc2mod/mc2mod.py` handles this payload like any other mod:

```
py -3 tools/mc2mod/mc2mod.py pack docs/modding/examples/building-import/mod --out <out-dir>
  -> pack: ...\building-import-0.1.0.mc2mod
     id=building-import  version=0.1.0  files=9  sha256=bc9df64f...

py -3 tools/mc2mod/mc2mod.py verify-lite <out-dir>\building-import-0.1.0.mc2mod
  -> verify-lite PASS: id=building-import  version=0.1.0  files=9  pkg_sha256=bc9df64f...

py -3 tools/mc2mod/mc2mod.py install <out-dir>\building-import-0.1.0.mc2mod --deploy <your-game-folder>
```

`install` extracts to `<deploy>/mods/building-import/...` (and writes an install receipt), which is exactly where the registry looks. It refuses the maintainers' own development deploy roots (see `getting-started.md` §5); point `--deploy` at your own game folder.

### 4.4 Validate the manifest

```powershell
py -3 tools/asset_cook/validate_asset_manifest.py docs/modding/examples/building-import/mod/data/model_overrides/cooked/hangar_demo_box/manifest.json
```
```
PASS manifest.json format=cook id=hangar_demo_box replaces=staticprop:hangar materials=1
```

`--check-files` cross-checks the manifest's `geometry.source`/texture paths against a deploy tree (they're literal `data/...`-rooted paths):

```powershell
py -3 tools/asset_cook/validate_asset_manifest.py docs/modding/examples/building-import/mod/data/model_overrides/cooked/hangar_demo_box/manifest.json --check-files --deploy-root docs/modding/examples/building-import/mod
```

With `--deploy-root` pointed at this `mod/` folder, the cooked and `source/` files are found, and the command reports exactly one error — the stock texture this mod intentionally does not ship:

```
FAIL manifest.json (1 error(s)):
  - materials[0].albedo_ktx2.128 not found: <mod>\data\tgl\128\a_hangar.ktx2
```

That error is expected here; the game finds the stock `a_hangar` texture in its own data (see §4.5). It goes away if `--deploy-root` points at a tree that also contains `data/tgl/128/a_hangar.ktx2`. Likewise, a deploy root without `data/model_overrides/source/hangar_demo_box.glb` reports `geometry.source not found`; that is the manifest's provenance pointer to the pre-cook authoring file, which the engine never reads.

### 4.5 Why no new texture

`data/model_overrides/cooked/hangar_demo_box/manifest.json`'s one material uses `textureName: "a_hangar"`, matching the glTF's embedded image name (`a_hangar.png`, see `mod/tools/make_placeholder_glb.py`). The importer derives the MC2 texture name from the image stem (`DeriveMC2TextureName`, `mclib/assimp_importer.cpp`) and the override's textures are then resolved by that name (`LoadOverrideRenderShapeTextures`, `mclib/bdactor_sidecar.cpp`), which looks for the **stock** `data/tgl/128/a_hangar` texture (`.tga` or `.ktx2`) shipped with the game — no new asset required. The `a_` prefix marks it alpha-tested (matches `alphaClass:1` in the manifest). This is a legitimate shortcut for a tutorial; a real mod would ship its own texture under `data/tgl/128/`.

## 5. What "render-only" means here (and why collision is safe)

The registry only ever populates a separate `bldgRenderShape` (and, for trees, `treeRenderShape`) on the appearance *type* (`BldgAppearanceType::init`, `mclib/bdactor_type.cpp`). The original stock shape used for collision/footprint (`calcCellsCovered`, pathing, minimap) is loaded unconditionally beforehand and is **never replaced**. Your override can only ever change what's drawn — never where a mech can walk or shoot.

The registry (`parseManifest`, `mclib/model_override_registry.cpp`) enforces these format invariants; an entry that breaks one is dropped with a `[MODOVERRIDE] dropped '<replaces>': <reason>` line:

- `type` must be exactly `"model"`, `renderOnly` must be `true`, `fallback` must be `"stock"`, and `scale` must be exactly `1.0`.
- `replaces` must be `"<class>:<name>"` where class is `staticProp`, `tree` or `vehicle` (case-insensitive; vehicles are consumed by the vehicle actors, not by this building example). An optional `class` key must agree with it.
- `source` must be a relative path ending `.glb` or `.gltf`, with no drive letter, leading slash or `..`.

The registry also parses optional keys this example does not use: `lods`, `destroyed`, `conditions` (worn/abandoned variants chosen per mission by a sibling `conditions.json`) and an authored `materials` package. See `mclib/model_override_registry.h` for their shape and `docs/content-pipeline.md` for the cook pipeline that produces them.

## 6. Verify in-game

1. Complete §4.2 so the mod folder is at `<game-folder>/mods/building-import/`.
2. Launch with `MC2_ACTIVE_MOD=building-import` set (or enable the add-on in the game rules dialog) and start a mission that places a hangar.
3. **What you should see:** every hangar building is now a plain textured box (same footprint) instead of the detailed stock hangar mesh. Mechs/units still path around it and collide with it exactly as before.
4. To confirm the override actually applied (vs. silently falling back to stock), run with the trace on and look for the apply line:
   ```powershell
   $env:MC2_MODOVERRIDE_TRACE = "1"
   .\mc2.exe
   ```
   ```
   [MODOVERRIDE] data/model_overrides: <n> override(s), 0 condition pick(s) merged (total <n>)
   [MODOVERRIDE] mods/building-import/data/model_overrides: 1 override(s), 0 condition pick(s) merged (total <n+1>)
   [MODOVERRIDE] providers kept: data/model_overrides=<n> mods/building-import/data/model_overrides=1
   [MODOVERRIDE_TRACE] staticProp 'hangar'
   [MODOVERRIDE] staticProp 'hangar': render override applied (condition=pristine destroyed=stock)
   [MODOVERRIDE_TEX] slot=0 name='a_hangar.tga' -> gosHandle=<n> alpha=1
   ```

## 7. Troubleshooting

| Symptom | Likely cause | Check |
|---|---|---|
| Hangar looks unchanged | The mod isn't mounted (`MC2_ACTIVE_MOD` unset or wrong, add-on not enabled, or `mc2.exe` not started from the game folder) | `MC2_MODOVERRIDE_TRACE=1`: the `providers kept:` line must list `mods/building-import/data/model_overrides=1` |
| No `mods/building-import/...` line among the `[MODOVERRIDE]` lines | The mod's `models.json` is missing at `mods/building-import/data/model_overrides/models.json`, or the mod isn't mounted | Check the path on disk and the `[mod]` lines from the overlay (`MC2_LOG_FILE_RESOLVE=1`) |
| `[MODOVERRIDE] <path>: missing 'overrides' array` or a JSON parse error | `models.json` is malformed or lacks the top-level `"overrides"` array | Look for a stray trailing comma |
| Trace shows the appearance name but never `render override applied` | Entry got dropped by a validation rule (§5), or its `replaces` key doesn't match the appearance name | Look for `[MODOVERRIDE] dropped '<replaces>': <reason>` at registry-load time |
| `[MODOVERRIDE] staticProp 'hangar' intact: import failed (<path>), using stock render` | `hangar_demo_box.glb` is missing at the resolved path, or isn't valid glTF/GLB | The path printed is `<providing models.json dir>/<source>`; the `[importer]` line carries the Assimp `ReadFile` error string. Re-check `source` is relative to `data/model_overrides/`, not to your mod folder |
| Box renders untextured / wrong texture | The texture name derived from the glTF image doesn't match a real MC2 texture, or the stock texture isn't present in your install | The `[MODOVERRIDE_TEX]` trace line says `NOT FOUND` — confirm `data/tgl/128/a_hangar.tga` (or `.ktx2`) exists in your game data |
| Edited the mod's files and nothing changed | Stale mod index cache | See `../getting-started.md` §6 (`MC2_REBUILD_MOD_CACHE`) |

`models.json` itself is read straight from disk, so `MC2_LOG_FILE_RESOLVE` does not list it; the registry's own `[MODOVERRIDE]` lines (above) are the diagnostic for it.

## 8. Regenerating the placeholder model

The box is a tiny (2 KB) hand-built GLB, pure stdlib, no Blender required:

```powershell
py -3 docs/modding/examples/building-import/mod/tools/make_placeholder_glb.py out.glb
```

Its geometry convention (glTF Y in `[-HEIGHT, 0]`, material named `a_hangar`, `alphaMode: MASK`) is documented in the script's own docstring — read it before adapting this example to a different stock building.

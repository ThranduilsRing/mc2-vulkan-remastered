<!-- doc-status: current | reviewed:2026-12-03 -->
# Example Mod — Tree Import (render-only model override)

> **Which workflow to use:** for production tree art, `tools/examples/build_modern_tree_pack.py` feeds the common content IR and cooker (`tools/content_pipeline/cook.py`, see `docs/content-pipeline.md`); it produces LOD chains, materials and destroyed states. This page is the minimal hand-written placeholder walkthrough of the same runtime mechanism: one JSON entry, one `.glb`.

> **AVAILABILITY**
> - **Works on:** this checkout — the render-only model-override registry (`mclib/model_override_registry.{h,cpp}`) and its **tree** resolve seam (`TreeAppearanceType::init` in `mclib/bdactor_type.cpp`) are shipped code, not gated behind an env var.
> - **The mod overlay applies to this mechanism.** `ModelOverrideRegistry::instance()` merges the `data/model_overrides/models.json` of the install and of every mounted mod (`mods/<id>/data/model_overrides/models.json`), later mounts winning duplicate keys; `source` paths resolve relative to the directory of the `models.json` that declared them, and the `.glb` is read through the engine's file layer (`ContentIO`, `mclib/assimp_importer.cpp`). So this example installs like any other mod; no copy into the base game folder is needed. This is not tree-specific — it works the same for the `staticProp` half (see [`../building-import/README.md`](../building-import/README.md)).
> - **No gate / env var turns this mechanism on or off** — if a valid `tree:<name>` entry exists in a mounted mod's (or the install's) `models.json`, it applies. The mod does have to be *mounted* (`MC2_ACTIVE_MOD`, see Step 4).
> - **Stock tree records vs. mod records:** the install's own `data/model_overrides/models.json` tree records (the game's updated trees: `pine1..3`, `tc1_1..4`) only apply when the `UpdatedTrees` graphics option is on (`ModelOverrideRegistry::resolve`). Records from a mod apply regardless of that option.
> - **Diagnostics env vars** (all optional, unset by default): `MC2_MODOVERRIDE_TRACE` (any value = log registry resolve attempts to stderr), `MC2_GLTF_AXIS` (`0`-`3`, default `0`), `MC2_GLTF_YAW_DEG` (float degrees, default `0`). All three are registered in `Gates/gate_table.json`.
> - **Compile-time requirement:** the CMake option `ENABLE_ASSIMP_IMPORTER` must be `ON` (it is by default). No rebuild is needed on a stock build.
> - **LOD chains:** the registry parses an optional `lods` array on a tree entry (`{"lod": <n>=1.., "source": "...glb", "distance": <float>}`) and `TreeAppearanceType::init` imports each LOD into `treeRenderShape[]`; the modern tree pack uses them. This example ships **single-LOD only** (no `lods` key) to stay minimal. I did not exercise LOD switching in-game while updating this page, so treat LOD behaviour as unverified here; see `docs/tree-override-lod-spec.md` for the design.

---

## 0. Before you start

This doc assumes you've already read [`../getting-started.md`](../getting-started.md) (mod folder anatomy, `MC2_ACTIVE_MOD`, the in-game mod picker, `mc2mod.py` packaging, diagnostics) and skimmed [`../mechanism-map.md`](../mechanism-map.md) (the "Buildings, props, trees" section in particular). This doc only covers what's specific to **tree** overrides.

## 1. What this example does

It replaces the stock **oak1** tree's *visuals only* with a tiny placeholder glTF mesh — a two-quad "leaf card" cross using the game's own stock `oak1` leaf texture — while leaving oak1's collision, footprint, and gameplay behavior completely untouched. It's the smallest possible tree-override mod: one JSON entry, one `.glb` file.

You will:
1. See where the mechanism lives and how an override entry is shaped.
2. Install the example mod into your own copy of the game and confirm it renders.
3. Learn where to point the placeholder machinery at your own tree art.

## 2. The mechanism, specific to trees

Both static props and trees share one registry (`ModelOverrideRegistry`, built by `ModelOverrideRegistry::instance()` from every mounted `models.json`) and one JSON entry shape:

```json
{ "type": "model", "class": "tree", "replaces": "tree:oak1", "source": "<relative-path-to-glb>", "renderOnly": true, "scale": 1.0, "fallback": "stock" }
```

- `class` is optional; if present it must agree with the class named in `replaces` (case-insensitive — the registry lowercases everything via `normalizeKey` in `mclib/model_override_registry.cpp`; an entry that disagrees is dropped and logged). Accepted classes are `staticProp`, `tree` and `vehicle`.
- `replaces` is `"<class>:<appearanceName>"` — for trees, `<appearanceName>` is the tree's `.ase` base name as declared by `FileName0` (or `FileName`) in the tree's `.ini` (see §3 below for how to find it).
- `type` must be exactly `"model"`, `renderOnly` must be exactly `true`, `fallback` must be exactly `"stock"`, and `scale` must be exactly `1.0` — any other value silently drops the whole entry (`parseManifest`, MVP limitation, logged as `[MODOVERRIDE] dropped '<replaces>': <reason>`).
- `source` must be a relative path ending `.glb` or `.gltf`, with no leading slash/drive letter and no `..` component (`isSafeSource`) — it resolves relative to the `data/model_overrides/` directory of the mod (or install) that declared it, **not** relative to your mod's root.

**Resolve seam** — where the engine asks the registry for a tree override, at load time, per tree *type* (not per instance): `TreeAppearanceType::init` in `mclib/bdactor_type.cpp` calls `ModelOverrideRegistry::instance().resolve("tree", treeBaseName)` right after the stock `.ase` load populates the collision-authoritative `treeShape[0]`. On a hit it imports the override geometry into a **separate** `treeRenderShape[0]` (`importOverrideRenderShape`) — collision keeps reading the untouched stock shape; only what's drawn changes.

### Pivot handling (the thing to actually learn here)

Static props and trees take the **same import path** now: `importOverrideRenderShape` in `mclib/bdactor_type.cpp` calls

```cpp
ImportGeometryFromFile(overridePath, shape, /*autoGround=*/false, /*authoredColors=*/..., /*bakeNodeTransforms=*/true);
```

(declared in `mclib/assimp_importer.h`). With `autoGround=false`, **no automatic grounding correction happens**: whatever Y position your glTF's geometry occupies after axis-mapping is exactly where it renders, relative to the object's pivot at terrain level. If your source file's pivot doesn't already sit at the base of the tree, it floats or sinks into the terrain, so author the pivot yourself. `bakeNodeTransforms=true` means each glTF node's world transform is baked into the vertices, so node transforms and instancing in your source file are respected.

(`autoGround` defaults to `true` for other importer callers such as the mech `[Import]` path; the override path always passes `false`.)

The axis convention is the same for every override (`axisMap` in `mclib/assimp_importer.cpp`; `MC2_GLTF_AXIS=0` default: `mc2.x=-gltf.x`, `mc2.y=-gltf.y`, `mc2.z=gltf.z`) — author your source glTF with Y in `[-HEIGHT, 0]` (canopy at the bottom in glTF-author-space) so it lands right-side-up at MC2 `Y` in `[0, HEIGHT]`, with the trunk base at `Y=0`.

## 3. Stock data reference

These stock files are part of the game's own data, not of this repository's `data/` tree (which does not ship stock `tgl/` assets). As recorded when this example was written, in a stock install:

| File | Content |
|---|---|
| `data/tgl/oak1.ini` | `[TGLData] st FileName0="oak1"` — confirms the override key is `tree:oak1` |
| `data/tgl/128/a_oak1.tga` (+ `.ktx2`) | Stock oak1 leaf texture, 128×128 RGBA (has an alpha channel) |

The game may keep these inside its packed archives rather than as loose files, so don't rely on finding them by browsing; `MC2_MODOVERRIDE_TRACE=1` prints the `[MODOVERRIDE_TRACE] tree '<name>'` lines for every tree the mission loads, which is the reliable way to get an `<appearanceName>`.

For comparison, the install's own `data/model_overrides/models.json` in this repository carries tree records for `pine1`, `pine2`, `pine3` and `tc1_1..4`; `oak1` is not among them, so this example does not collide with a stock record.

## 4. Install and verify

### Step 1 — get your own copy of the game

You need a working `mc2.exe` install you control (built yourself, or a distributed copy). `mc2mod.py install` refuses the maintainers' own development deploy roots on purpose (see `../getting-started.md` §5); use your own game folder.

### Step 2 — get the mod payload

This example's finished mod folder already exists in this repo at:

```
docs/modding/examples/tree-import/mod/
```

Copy it (or clone this repo and reference the path) — you don't need to run the generator script unless you want to modify the placeholder mesh.

### Step 3 — install it

Pick ONE of these two paths.

**Option A — manual copy (fastest for iterating):**

```powershell
cd <path-to-your-mc2-modding-docs-checkout>
Copy-Item -Recurse -Force "docs\modding\examples\tree-import\mod" "<your-game-folder>\mods\tree-import-example"
```

**Option B — `mc2mod.py` pack + install (matches how you'd ship it to someone else):**

```powershell
py -3 tools\mc2mod\mc2mod.py pack docs\modding\examples\tree-import\mod --out .
py -3 tools\mc2mod\mc2mod.py verify-lite tree-import-example-0.0.0.mc2mod
py -3 tools\mc2mod\mc2mod.py install tree-import-example-0.0.0.mc2mod --deploy "<your-game-folder>"
```

Either way you end up with `<your-game-folder>\mods\tree-import-example\data\model_overrides\models.json` on disk, which is where the registry looks for a mounted mod.

### Step 4 — launch with the mod mounted

```powershell
cd <your-game-folder>
$env:MC2_ACTIVE_MOD = "tree-import-example"
$env:MC2_MODOVERRIDE_TRACE = "1"
.\mc2.exe
```

Run `mc2.exe` from the game folder: the mod roots are relative paths (`mods/<id>`).

Set `MC2_ACTIVE_MOD` yourself for this example. The in-game picker lists campaign mods under **New Campaign** (and non-campaign mods as add-ons in the mod rows of the game rules dialog), but this example's `mod.json` is `"type": "campaign"` and ships no `data/campaign/*.fit`, so don't count on it showing up there.

### What you should see

- On stderr when the registry first loads (it loads lazily, when a mission first loads a building or tree appearance): `[MODOVERRIDE] mods/tree-import-example/data/model_overrides: 1 override(s), 0 condition pick(s) merged (total <n>)` followed by `[MODOVERRIDE] providers kept: ...` listing that directory.
- Loading any mission that places `oak1` trees (mission-dependent), watch for `[MODOVERRIDE_TRACE] tree 'oak1'` followed by `[MODOVERRIDE] tree 'oak1': render override applied (condition=pristine destroyed=stock)`.
- In-game: `oak1` trees render as a simple leaf-card cross (two crossed textured quads) using the stock leaf texture, instead of the full stock tree mesh. Collision/footprint is unchanged.
- If you see `[MODOVERRIDE] staticProp 'oak1' intact: import failed (<path>), using stock render` instead (the shared import helper labels trees as `staticProp` in this message), the override was found but the `.glb` didn't import — check that `mods/tree-import-example/data/model_overrides/cooked/oak1_leafcard/oak1_leafcard.glb` survived the copy/install intact; the `[importer]` line carries the Assimp error.

## 5. How the payload was built

`mod/source/make_placeholder_glb.py` is a pure-stdlib script that hand-emits the `.glb` binary (no Blender/Assimp/external tooling needed) — the same technique used by the `building-import` example. It authors two crossed alpha-tested quads, front+back-faced, in the axis convention above, with a material named `a_oak1` whose base-color image is named `a_oak1.png`. The engine's `DeriveMC2TextureName` (`mclib/assimp_importer.cpp`) derives the MC2 texture name from that image's file stem (`a_oak1` → `a_oak1.tga`) and the override's textures resolve to the **stock** `data/tgl/128/a_oak1` texture already in your install — no new texture asset is cooked.

```powershell
cd docs\modding\examples\tree-import\mod\source
py -3 make_placeholder_glb.py oak1_leafcard.glb
```

Output actually produced by this run: `16 verts, 8 tris, glTF bounds [-5.0, -14.0, -5.0]..[5.0, 0.0, 5.0]` (MC2 Y ends up `0..14.0` after the axis map; no auto-ground is applied to overrides, so the base sits where the glTF puts it).

`mod/data/model_overrides/cooked/oak1_leafcard/manifest.json` is a full `mc2-asset-manifest-v1` cook-manifest (archived metadata; new cooks use the IR/package contract in `docs/content-pipeline.md`) documenting this placeholder's geometry/material/provenance — hand-written here since this example doesn't run the real cook pipeline, but shaped to validate against the same schema. `materials.json`/`staged.json`/`models.generated.json` alongside it are the intermediate authoring artifacts a real cook run produces (mirrors the `building-import` example's layout). None of these four files is read by the engine at runtime.

## 6. Validator run (actually executed against this payload)

```
$ py -3 tools/asset_cook/validate_asset_manifest.py docs/modding/examples/tree-import/mod/data/model_overrides/cooked/oak1_leafcard/manifest.json
PASS manifest.json format=cook id=oak1_leafcard replaces=tree:oak1 materials=1
(exit 0)
```

```
$ py -3 tools/mc2mod/mc2mod.py pack docs/modding/examples/tree-import/mod --out <scratch-dir>
pack: <scratch-dir>\tree-import-example-0.0.0.mc2mod
  id=tree-import-example  version=0.0.0  files=9  sha256=f722625872307f1f77029886a73215f12b8e5eee8d4af687f2467e500a370748

$ py -3 tools/mc2mod/mc2mod.py verify-lite <scratch-dir>\tree-import-example-0.0.0.mc2mod
verify-lite PASS: id=tree-import-example  version=0.0.0  files=9  pkg_sha256=f722625872307f1f77029886a73215f12b8e5eee8d4af687f2467e500a370748
(exit 0)

$ py -3 tools/mc2mod/mc2mod.py install <scratch-dir>\tree-import-example-0.0.0.mc2mod --deploy <scratch-deploy-dir>
install: tree-import-example v0.0.0 -> <scratch-deploy-dir>\mods\tree-import-example
  files installed : 9
```

The install lands the payload at `mods/tree-import-example/data/model_overrides/models.json`, which is where the registry reads a mounted mod's overrides from (§2). To predict `models.json` key collisions between layers before launching, run `py -3 tools/mc2mod/mc2mod.py check --deploy <your-game-folder> --active tree-import-example`.

## 7. Troubleshooting

| Symptom | Try |
|---|---|
| No `[MODOVERRIDE]` lines at all | The registry loads lazily on first use, so nothing prints until a mission loads a building or tree appearance. The lines go to stderr (`print_err`), not stdout. |
| The `providers kept:` line doesn't list `mods/tree-import-example/data/model_overrides` | The mod isn't mounted: check `MC2_ACTIVE_MOD=tree-import-example`, that you launched `mc2.exe` from the game folder, and that `mods/tree-import-example/data/model_overrides/models.json` exists. `MC2_LOG_FILE_RESOLVE=1` shows the overlay's `[mod]` mount lines. (`models.json` itself is read directly from disk, so it is not in the resolve log.) |
| `[MODOVERRIDE] dropped 'tree:oak1': <reason>` | The entry broke a format rule (§2): `type`, `renderOnly`, `fallback`, `scale`, `class`/`replaces` mismatch or an unsafe `source`. |
| Registry loads your entry but no per-tree trace lines | The mission you loaded doesn't place any `oak1` instances — try a different mission, or repoint `replaces` at a tree type you know the mission uses |
| `import failed` in the log | Read the `[importer]` line for the Assimp error; also confirm the `.glb` at `<your-game-folder>\mods\tree-import-example\data\model_overrides\cooked\oak1_leafcard\oak1_leafcard.glb` exists and wasn't dropped by the copy step |
| Tree renders but looks vertically wrong (buried/floating) | Overrides are not auto-grounded (§2): put the trunk base at glTF `Y=0` after the axis map (glTF Y in `[-HEIGHT, 0]` for the default `MC2_GLTF_AXIS=0`). If it is on its side or upside down, try `MC2_GLTF_AXIS=1..3`; `MC2_GLTF_YAW_DEG` rotates it about the vertical axis |
| Shadow looks like a solid rectangle, not a leaf silhouette | The Vulkan static shadow bake consumes the prop alpha atlas (`docs/known_issues.md`, Shadows section), so confirm the material is alpha-tested (`a_` texture-name prefix) |

## 8. Known limitations of this example

- **LOD is not demonstrated** — this example is single-LOD. See the AVAILABILITY box for the `lods` key and `tools/examples/build_modern_tree_pack.py` for a real multi-LOD pack.
- **The placeholder mesh is intentionally crude** (two crossed quads) — this doc is about the override *mechanism*, not about producing good tree art. Swap `mod/source/oak1_leafcard.glb` for your own authored asset (same axis/material-naming convention) to get something that actually looks like a tree.
- **One texture, reused from stock** — no new `.tga`/`.ktx2` was cooked; this keeps the example self-contained. A real mod would typically ship its own leaf texture under `data/tgl/128/` and reference it by name the same way.

<!-- doc-status: current | reviewed:2026-12-08 -->
# Replace a tree's model

This example draws the stock `oak1` tree as a tiny glTF "leaf card": two crossed quads textured with the stock oak leaf texture. Only the drawn mesh changes; the tree's collision, footprint and behaviour stay stock. It uses the same model override registry as [building-import](../building-import/README.md), with the `tree:` class.

TODO(screenshot): a mission with oak1 trees, from a low camera angle, with the crossed-quad trees in view.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed. `<game>` below is its folder |
| A source checkout | This repository. The example folders under `docs/modding/examples/` are not in the modkit |
| Python | 3.14 or newer (`py -3 --version`) |
| Where to run | Repository commands: a Command Prompt at the repository root. Game commands: a Command Prompt in `<game>` |

## Concepts

- **Tree appearance name.** `data/tgl/oak1.ini` has `FileName0="oak1"`, so the override key is `tree:oak1`. The stock leaf texture is `data/tgl/128/a_oak1`, 128x128 with an alpha channel.
- **Model override registry.** See [building-import](../building-import/README.md#concepts). The game's own `models.json` already has tree entries for `pine1` to `pine3` and `tc1_1` to `tc1_4`; `oak1` is not one of them.
- **Pivot.** The game places the model's origin at the tree's position and does not move it to the ground, so the model must stand on its own origin.

## Walkthrough

### 1. Find the tree name

```
set MC2_DEV=1
set MC2_MODOVERRIDE_TRACE=1
set MC2_LOG=1
mc2.exe >stderr.log 2>&1
```

Each tree the mission loads gives a `[MODOVERRIDE_TRACE] tree '<name>'` line in `stderr.log`.

### 2. Write the entry

`mod/data/model_overrides/models.json` holds one entry:

```json
{ "type": "model", "class": "tree", "replaces": "tree:oak1", "source": "cooked/oak1_leafcard/oak1_leafcard.glb", "renderOnly": true, "scale": 1.0, "fallback": "stock" }
```

### 3. Make the model

From `docs\modding\examples\tree-import\mod\source`:

```
py -3 make_placeholder_glb.py oak1_leafcard.glb
```

The script uses the standard library only. It writes two crossed, alpha-tested, two-sided quads (16 vertices, 8 triangles) whose material is named after the stock leaf texture. The output is identical to `mod/source/oak1_leafcard.glb` and to the cooked copy the game loads.

### 4. Lay out the mod

```
mod/
  mod.json
  data/
    model_overrides/
      models.json
      cooked/oak1_leafcard/
        oak1_leafcard.glb        <- the model the game loads
        manifest.json, materials.json, models.generated.json, staged.json   <- cook records
  source/
    make_placeholder_glb.py
    oak1_leafcard.glb
```

`mod/mod.json` sets `"id": "tree-import-example"` and `"type": "campaign"`, and has no `version`, so packs are named `-0.0.0`.

### 5. Install it and start a mission with oaks

```
xcopy /e /i /y docs\modding\examples\tree-import\mod <game>\mods\tree-import-example
```

Or pack and install it:

```
py -3 tools/mc2mod/mc2mod.py pack docs/modding/examples/tree-import/mod --out work
py -3 tools/mc2mod/mc2mod.py install work/tree-import-example-0.0.0.mc2mod --deploy <game>
```

Then, in a Command Prompt in `<game>`:

```
set MC2_ACTIVE_MOD=tree-import-example
mc2.exe
```

## How it works

- The registry merges the stock `models.json` with this mod's, as described in [building-import](../building-import/README.md#how-it-works).
- `TreeAppearanceType::init` (`mclib/bdactor_type.cpp`) asks the registry for `tree:<name>`. On a match it imports the `.glb` with its own pivot, through the game's file layer, and draws it instead of the stock tree.

## Check it worked

```
set MC2_ACTIVE_MOD=tree-import-example
set MC2_DEV=1
set MC2_MODOVERRIDE_TRACE=1
set MC2_LOG=1
mc2.exe >stderr.log 2>&1
```

Without `MC2_LOG` the game discards its log output. The registry loads when a mission first loads a building or tree. Then `stderr.log` has:

```
[MODOVERRIDE] mods/tree-import-example/data/model_overrides: 1 override(s), 0 condition pick(s) merged (total <n>)
[MODOVERRIDE_TRACE] tree 'oak1'
[MODOVERRIDE] tree 'oak1': render override applied (model=<model> lods=<n> condition=pristine destroyed=stock)
```

## Best practices

**Do**
- Keep the model's base at its origin.
- Name the material after a texture the game has, or ship the texture in the mod.
- For real trees, use the cook pipeline in [add-a-tree.md](../../../howto/add-a-tree.md); it makes levels of detail, materials and destroyed states.

**Don't**
- Don't change `scale`, `renderOnly`, `fallback` or `type`; other values drop the entry.

**Debugging**
- No `[MODOVERRIDE]` lines at all: no mission has loaded a building or tree yet, or `MC2_LOG` is not set.
- `[MODOVERRIDE] dropped 'tree:oak1': <reason>`: the entry broke a rule; the reason says which.
- The entry loads but there is no `tree 'oak1'` trace: the mission has no oaks. Try another mission, or point `replaces` at a tree the trace lists.
- `staticProp 'oak1' intact: import failed (<path>), using stock render`: the import helper calls trees `staticProp` in this line. The `.glb` is missing or not valid; the `[importer]` line has the reason.

## Limits

- One level of detail; the stock tree is drawn when destroyed.
- The model is deliberately crude; the example is about the mechanism.
- `mod.json` says `"type": "campaign"` but the mod has no campaign file, so the game's menus do not list it. Start it with `MC2_ACTIVE_MOD`.

## Verification

- `pack` and `verify-lite` were run on this folder on 2026-12-08: `id=tree-import-example  version=0.0.0  files=9  sha256=f722625872307f1f77029886a73215f12b8e5eee8d4af687f2467e500a370748`.
- `make_placeholder_glb.py` was run on 2026-12-08; its output was byte-identical to the shipped `.glb`.
- `py -3 tools/asset_cook/validate_asset_manifest.py` on `cooked/oak1_leafcard/manifest.json` printed `PASS manifest.json format=cook id=oak1_leafcard replaces=tree:oak1 materials=1`.
- Not run: the game with this mod. The leaf cards have not been seen in a mission.

## Related

- First time? Start with [add-a-tree.md](../../../howto/add-a-tree.md). It adds a real tree through the cook pipeline. Use this page to see the override entry on its own.
- [building-import](../building-import/README.md): the same registry for buildings.
- [mechanism-map.md](../mechanism-map.md#buildings-props-trees-vehicles): every override rule.

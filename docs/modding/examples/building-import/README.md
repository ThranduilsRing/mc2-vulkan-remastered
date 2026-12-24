<!-- doc-status: current | reviewed:2026-12-08 -->
# Replace a building's model

This example draws the stock hangar building as your own glTF model: a plain box with the same footprint, textured with the stock `a_hangar` texture so the change is easy to spot. Only the drawn mesh changes; collision, pathing and the minimap footprint stay stock. The mod adds one entry to a `models.json` file, and the game merges it with the overrides of every other mounted mod.

TODO(screenshot): a mission with a hangar, from a low camera angle, with the box in place of the stock hangar and a mech beside it for scale.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed. `<game>` below is its folder |
| A source checkout | This repository. The example folders under `docs/modding/examples/` are not in the modkit |
| Python | 3.14 or newer (`py -3 --version`) |
| Where to run | Repository commands: a Command Prompt at the repository root. Game commands: a Command Prompt in `<game>` |

## Concepts

- **Appearance name.** Each building type has an appearance named after its `data/tgl/<name>.ini`; the hangar's is `hangar`.
- **Model override registry.** `data/model_overrides/models.json` lists entries that draw a glTF model instead of a stock appearance. The game reads one from the stock data and one from each mounted mod, highest priority last, and keeps every key; on a duplicate key the highest-priority mod wins.
- **Render-only.** The entry changes what is drawn. Everything the game simulates still uses the stock building.

## Walkthrough

### 1. Find the appearance name

Start a mission with the trace on:

```
set MC2_DEV=1
set MC2_MODOVERRIDE_TRACE=1
set MC2_LOG=1
mc2.exe >stderr.log 2>&1
```

`stderr.log` lists every building appearance the mission loads, whether or not it has an override:

```
[MODOVERRIDE_TRACE] staticProp 'hangar'
[MODOVERRIDE_TRACE] staticProp 'quonset2'
[MODOVERRIDE_TRACE] staticProp 'sandbagbunker'
```

### 2. Write the entry

`mod/data/model_overrides/models.json`:

```json
{
  "overrides": [
    { "type":"model","class":"staticprop","replaces":"staticprop:hangar","source":"cooked/hangar_demo_box/hangar_demo_box.glb","renderOnly":true,"scale":1.0,"fallback":"stock" }
  ]
}
```

`source` is relative to the folder of this `models.json`. `type`, `renderOnly`, `scale` and `fallback` must have exactly these values.

### 3. Make the model

`mod/tools/make_placeholder_glb.py` writes the box with the standard library only:

```
py -3 docs/modding/examples/building-import/mod/tools/make_placeholder_glb.py work/hangar.glb
```

It gives a file identical to `mod/data/model_overrides/cooked/hangar_demo_box/hangar_demo_box.glb` (24 vertices, 12 triangles). Its docstring explains the conventions: the model's height runs along glTF Y from `-HEIGHT` to 0, and the material and image are named `a_hangar`, so the game uses its stock `a_hangar` texture and the mod needs no new one.

### 4. Lay out the mod

```
mod/
  mod.json
  data/
    model_overrides/
      models.json
      cooked/hangar_demo_box/
        hangar_demo_box.glb      <- the model the game loads
        manifest.json, materials.json, models.generated.json, staged.json   <- cook records
      source/
        hangar_demo_box.glb      <- authoring copy
  tools/
    make_placeholder_glb.py
```

Only `models.json` and the cooked `.glb` are used by the game. `mod/mod.json` sets `"id": "building-import"`, `"type": "campaign"` and `"version": "0.1.0"`.

### 5. Install it and start a mission with a hangar

```
xcopy /e /i /y docs\modding\examples\building-import\mod <game>\mods\building-import
```

Or pack and install it:

```
py -3 tools/mc2mod/mc2mod.py pack docs/modding/examples/building-import/mod --out work
py -3 tools/mc2mod/mc2mod.py install work/building-import-0.1.0.mc2mod --deploy <game>
```

Then, in a Command Prompt in `<game>`:

```
set MC2_ACTIVE_MOD=building-import
mc2.exe
```

## How it works

- `ModelOverrideRegistry::instance()` (`mclib/model_override_registry.cpp`) loads on first use, when a mission first loads a building or tree. It reads `data/model_overrides/models.json` of the stock data, then of each dependency, then of the active mod, and checks each entry in `parseManifest`. An entry that breaks a rule is dropped with a `[MODOVERRIDE] dropped` line.
- `BldgAppearanceType::init` (`mclib/bdactor_type.cpp`) asks the registry for `staticProp:<name>`, then `tree:<name>`. On a match it imports the `.glb` through the game's file layer, keeping the model's own pivot and not moving it to the ground, and draws it instead of the stock shape.
- Collision, pathing and the minimap use the stock building's data, which the entry does not touch.

## Check it worked

```
set MC2_ACTIVE_MOD=building-import
set MC2_DEV=1
set MC2_MODOVERRIDE_TRACE=1
set MC2_LOG=1
mc2.exe >stderr.log 2>&1
```

Without `MC2_LOG` the game discards its log output. After a mission with a hangar loads, `stderr.log` has:

```
[MODOVERRIDE] mods/building-import/data/model_overrides: 1 override(s), 0 condition pick(s) merged (total <n>)
[MODOVERRIDE] providers kept: data/model_overrides=<n> mods/building-import/data/model_overrides=1
[MODOVERRIDE_TRACE] staticProp 'hangar'
[MODOVERRIDE] staticProp 'hangar': render override applied (condition=pristine destroyed=stock)
[MODOVERRIDE_TEX] slot=0 name='a_hangar.tga' -> gosHandle=<n> alpha=1
```

Every hangar is a plain box, and units still path around it as before.

## Best practices

**Do**
- Get the appearance name from the trace, not from a guess.
- Check your mod against the others before starting: `py -3 tools/mc2mod/mc2mod.py check --deploy <game> --active building-import` lists `models.json` keys that more than one mod sets.
- Keep the authoring copy and the script that made the model in the mod, as here.

**Don't**
- Don't edit the game's own `data/model_overrides/models.json`; your mod's entries are merged with it.
- Don't use another `scale` than `1.0`; the entry is dropped. Scale the model itself.

**Debugging**
- No `mods/building-import/...` line among the `[MODOVERRIDE]` lines: the mod is not mounted or its `models.json` is not at `data/model_overrides/models.json`. Check the `[mod] [1/<n>] active` line.
- `missing 'overrides' array` or a parse error: look for a trailing comma in `models.json`.
- The trace names `hangar` but there is no `render override applied`: look for `[MODOVERRIDE] dropped 'staticprop:hangar': <reason>`.
- `staticProp 'hangar' intact: import failed (<path>), using stock render`: the `.glb` is missing at that path or is not valid glTF. The `[importer]` line before it has the reason.
- The box is untextured and `[MODOVERRIDE_TEX]` says `NOT FOUND`: the material or image name does not match a texture the game has.

## Limits

- Render-only: no new collision, footprint or damage states. The destroyed building is drawn stock (`destroyed=stock`).
- One level of detail only.
- `mod.json` says `"type": "campaign"` but the mod has no campaign file, so the game's menus do not list it, not even as an add-on. Start it with `MC2_ACTIVE_MOD`.

## Verification

- `pack` and `verify-lite` were run on this folder on 2026-12-08: `id=building-import  version=0.1.0  files=9  sha256=bc9df64f...`.
- `make_placeholder_glb.py` was run on 2026-12-08; its output was byte-identical to the cooked `.glb`.
- `py -3 tools/asset_cook/validate_asset_manifest.py` on `cooked/hangar_demo_box/manifest.json` printed `PASS manifest.json format=cook id=hangar_demo_box replaces=staticprop:hangar materials=1`. With `--check-files --deploy-root docs/modding/examples/building-import/mod` it reports one error, `data\tgl\128\a_hangar.ktx2 not found`, because the texture is in the game's data, not in the mod.
- The registry and the seam were read in `mclib/model_override_registry.cpp` and `mclib/bdactor_type.cpp`.
- Not run: the game with this mod. The box has not been seen in a mission.

## Related

- First time? Start with [replace-a-texture.md](../../../howto/replace-a-texture.md) if you only want the hangar to look different; it changes the hangar's texture and was checked in the game. Use this page to change its shape.
- [tree-import](../tree-import/README.md): the same registry for trees.
- [add-a-tree.md](../../../howto/add-a-tree.md) and `docs/content-pipeline.md`: the cook pipeline for real art with levels of detail.
- [mechanism-map.md](../mechanism-map.md#buildings-props-trees-vehicles): every override rule.

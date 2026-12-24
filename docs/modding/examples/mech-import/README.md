<!-- doc-status: current | reviewed:2026-12-08 -->
# Replace a mech's mesh with a glTF model

This example draws the stock Warhammer with a placeholder glTF model: six boxes for legs, torso, arms and head. It adds an `[Import]` block to a copy of the stock `data/tgl/warhammer.ini` that names the `.glb`. Only the closest level of detail (LOD0) changes; animations, weapon nodes and stats stay stock.

TODO(screenshot): a Warhammer in a mission with the mod on, from a low camera angle, drawn as the six-box placeholder.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed. `<game>` below is its folder |
| A source checkout | This repository. The example folders under `docs/modding/examples/` are not in the modkit |
| Python | 3.14 or newer (`py -3 --version`), only to re-make the model |
| Where to run | Repository commands: a Command Prompt at the repository root. Game commands: a Command Prompt in `<game>` |

## Concepts

- **Opt-in per mech.** A mech whose `.ini` has an `[Import]` block loads LOD0 from `data/tgl/<Source>.glb` (or `.fbx`). Without the block, or if the import fails, the stock `.ase` shape is used.
- **Import gate.** The game honours `[Import]` only when `MC2_DEV=1` and `MC2_ASSIMP_MECH_IMPORT=1` are set, or when the mod that owns the `.ini` declares the `imported_mechs` capability in `mod.json`. This example declares nothing, so it needs the variables.
- **Shape only.** This placeholder has no skeleton or clips, so the stock `Gestures0..N` blocks in the same `.ini` still drive the animation.

## Walkthrough

### 1. Add the `[Import]` block

`mod/data/tgl/warhammer.ini` is the stock file with one block added at the top:

```
[Import]
st Source = "warhammer_glb_demo"

[TGLData]
st FileName0 = "warhammer"
```

### 2. Make the model (optional)

From `docs\modding\examples\mech-import`:

```
py -3 generate_placeholder_glb.py mod\data\tgl\warhammer_glb_demo.glb
```

The script uses the standard library only and gives a file identical to the one in the folder (144 vertices, 72 triangles).

### 3. Lay out the mod

```
mod/
  mod.json
  data/
    tgl/
      warhammer.ini
      warhammer_glb_demo.glb
```

`mod/mod.json` sets `"id": "mech-import-example"` and `"type": "campaign"`, and has no `version`, so packs are named `-0.0.0`.

### 4. Install it and start the game

```
xcopy /e /i /y docs\modding\examples\mech-import\mod <game>\mods\mech-import-example
```

Or pack and install it:

```
py -3 tools/mc2mod/mc2mod.py pack docs/modding/examples/mech-import/mod --out work
py -3 tools/mc2mod/mc2mod.py install work/mech-import-example-0.0.0.mc2mod --deploy <game>
```

Then, in a Command Prompt in `<game>`:

```
set MC2_ACTIVE_MOD=mech-import-example
set MC2_DEV=1
set MC2_ASSIMP_MECH_IMPORT=1
mc2.exe
```

Play a mission with a Warhammer in it.

## How it works

- `Mech3DAppearanceType::init` (`mclib/mech3d_type.cpp`) reads the `.ini` through the game's file layer, so the mod's copy is used. If the `[Import]` block is present and the gate is open, LOD0 is loaded from `Source`.
- `TG_TypeMultiShape::LoadFromFile` (`mclib/msl_load.cpp`) tries `<Source>.glb`, then `<Source>.fbx`, then the `.ase`. The Assimp importer (`mclib/assimp_importer.cpp`) reads the file through the same file layer.
- Every other LOD and every mech without an `[Import]` block load the stock `.ase` shapes as before.

## Check it worked

```
set MC2_ACTIVE_MOD=mech-import-example
set MC2_DEV=1
set MC2_ASSIMP_MECH_IMPORT=1
set MC2_DIAG_TAGS=MECH_IMPORT
set MC2_LOG=1
mc2.exe >stderr.log 2>&1
```

Without `MC2_LOG` the game discards its log output. When a Warhammer loads, `stderr.log` has:

```
[MECH_IMPORT] timing '<path>\warhammer_glb_demo.glb': Assimp ReadFile <n> ms, import total <n> ms
```

If the file is missing or not valid glTF, it has `[importer] <path>: Assimp ReadFile failed: <reason>` instead and the Warhammer is drawn stock.

## Best practices

**Do**
- Start from the stock `.ini` of the same mech and only add the `[Import]` block.
- Give the model a new name (`warhammer_glb_demo`), so it never clashes with a stock file.
- For a mod you ship, declare `imported_mechs` in `mod.json` instead of asking players to set `MC2_ASSIMP_MECH_IMPORT`.

**Don't**
- Don't change the weapon nodes or gestures of the `.ini` for a shape-only swap.

**Debugging**
- The Warhammer looks stock and there is no `[MECH_IMPORT]` line: the mod is not mounted, or `MC2_DEV=1` and `MC2_ASSIMP_MECH_IMPORT=1` are not both set. Check the `[mod] [1/<n>] active` line.
- The model is turned or lying down: try `set MC2_GLTF_AXIS=0` to `3` and `set MC2_GLTF_YAW_DEG=90`.
- After adding files to a mod that was loaded before, start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1` ([the index cache](../getting-started.md#the-index-cache)).

## Limits

- LOD0 only; other distances draw the stock mesh.
- No skeleton or clips: the boxes do not bend with the walk. Real imported mechs ship a `<name>.package.json` with clips; see [add-a-mech.md](../../../howto/add-a-mech.md) and `tools/mech_import/README.md`.
- `mod.json` says `"type": "campaign"` but the mod has no campaign file, so the game's menus do not list it. Start it with `MC2_ACTIVE_MOD`.

## Verification

- `pack` and `verify-lite` were run on this folder on 2026-12-08: `id=mech-import-example  version=0.0.0  files=3  sha256=506cbe7b...`.
- `generate_placeholder_glb.py` was run on 2026-12-08; its output was byte-identical to the shipped `.glb`.
- `mod/data/tgl/warhammer.ini` was compared with the `warhammer.ini` of a current install: the same apart from the `[Import]` block and trailing spaces on two lines.
- The gate and the probe order were read in `mclib/mech3d_type.cpp` and `mclib/msl_load.cpp`.
- Not run: the game with this mod. The placeholder has not been seen in a mission.

## Related

- First time? Start with Part 2 of [add-a-mech.md](../../../howto/add-a-mech.md). It adds a new chassis with its own mesh that borrows the Werewolf's skeleton, and was seen in a mission. Use this page to see the `[Import]` block on its own.
- [variant-add](../variant-add/README.md): a new loadout on the stock mesh.
- [mechanism-map.md](../mechanism-map.md#mechs): every mech import rule.

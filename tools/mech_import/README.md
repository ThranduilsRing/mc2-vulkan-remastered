<!-- doc-status: current | reviewed:2026-12-08 -->
# Mech import tools reference

These scripts bring a mech model from another source into MechCommander 2 as a glTF (`.glb`) mesh the game's importer reads, and check and animate it. For a new chassis step by step, follow `docs/howto/add-a-mech.md`; for the tools in order, `docs/howto/editors/mech-import.md`. This page lists what each script does and the rules the game applies to an imported mech.

## Requirements

| What | Version |
|---|---|
| Python | 3.14 or newer, with NumPy (`fk_bake.py`, `gltf_to_agl.py`) and Pillow (`build_marauder.py`) |
| Blender | 5.1, only for `inspect_fbx.py`, `render_glb.py` and `build_marauder.py`. Found through the `BLENDER_EXECUTABLE` environment variable, then the standard install folders |
| FBX2glTF | only to convert an FBX source (Blender 5.1's FBX importer fails on some ripped FBX files) |

Run the commands from a Command Prompt in the `modkit` folder (or the source repository folder).

## Concepts

- **Rigid import.** An imported mech is a `.glb` whose node names are the shape ids that the mech's animation clips (`.agl`) drive. Each part moves as a whole with its node; there is no skinning in the game.
- **Opt-in by `[Import]`.** A mech uses the importer only when its `data/tgl/<mech>.ini` has an `[Import]` block with `Source`, and only for its nearest level of detail. Stock mechs, without the block, load exactly as before.
- **A mod must ask for it.** The game loads an imported mech from a mod only if that mod's `mod.json` lists the `imported_mechs` capability (or `MC2_DEV=1` and `MC2_ASSIMP_MECH_IMPORT=1` are set).

## The scripts

| Script | Does | Needs |
|---|---|---|
| `tgl_nodes.py <shape>.tgl [<clip>.agl ...] [--json]` | Lists the node tree of a stock mech shape and the nodes its clips drive, so a new mesh can copy the skeleton | Python |
| `lint_rig.py` | Checks a mech `.glb` against the node rules of the importer: unique names that fit a node id, every part and weapon socket present | Python |
| `gltf_to_agl.py` | Exports a glTF animation as a stock-format `.agl` clip | Python, NumPy |
| `fk_bake.py --src <skinned.glb> --out_glb <out.glb> [--albedo <png>] [--normal <png>] [--emissive <png>] [--embed_max N] [--target_height H] [--drop a,b]` | Bakes a skinned glTF in its rest pose into one static textured `.glb`, scaled to game size; the embedded colour image is named after `--albedo` so the game finds the matching `.tga` | Python, NumPy |
| `inspect_fbx.py` | Prints the objects, materials, images and UVs of an FBX or GLB | Blender |
| `render_glb.py` | Renders a GLB to PNG from the front and at three quarters, to look at it | Blender |
| `build_marauder.py` | One-shot driver for a BattleTech 2018 Marauder from your own game files: geometry pass, then the `.tga` textures. It prints the install steps and copies nothing | Blender, Pillow |

## How the game loads it

The `[Import]` block in the mech's `.ini`, from the stock Marauder example:

```
[Import]
st Source = "Madcat"
```

The game strips any extension from `Source` and looks for `<Source>.glb`, then `<Source>.fbx`, then falls back to the stock `.ase`. Textures are `.tga` files named after the embedded image, in `data/tgl/` and `data/tgl/<ObjectTextureSize>/`. In a mod, all of these go under `mods/<mod>/data/tgl/`.

Debug settings for orientation: `MC2_GLTF_AXIS` (axis mapping, 0 to 3) and `MC2_GLTF_YAW_DEG` (turn in degrees).

## Best practices

**Do**
- Ship the mech in a mod with `"capabilities": ["imported_mechs"]` (and `"package_chassis"` for a new chassis), as `docs/howto/add-a-mech.md` does.
- Run `lint_rig.py` before you start the game: a part with a wrong node name never moves, and nothing in the game says why.

**Don't**
- Flip V in the UVs: glTF uses the same convention on both sides, and `v = 1 - v` scrambles the texture.
- Copy imported files into the game's own `data/` folder: the game ignores a loose imported mech there unless `MC2_DEV=1` and `MC2_ASSIMP_MECH_IMPORT=1` are set.
- Share models from other games. Import them only from your own copy, for yourself.

## Related

- `docs/howto/add-a-mech.md`: a new variant or chassis, step by step
- `docs/howto/editors/mech-import.md`: the tools in order, with a demo model

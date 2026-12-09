# Tree maker reference

The tree maker builds a tree species (a broadleaf, a pine or a palm) from one JSON preset. Python bakes the bark and leaf textures; Blender, run in the background, builds the meshes, exports them as glTF (`.glb`) and renders the far-distance card. The output is a measured package that `cook.py` turns into game files. For the full job, from preset to a tree in the game, follow `docs/howto/add-a-tree.md`; for the tool itself, `docs/howto/editors/tree-maker.md`.

## Requirements

| What | Version |
|---|---|
| Python | 3.14 or newer, with NumPy and Pillow 10.1 or newer |
| Blender | 5.1 (tested with 5.1.1), with its bundled glTF add-on |
| `texconv.exe` | only for `cook.py`: Microsoft DirectXTex, with `MC2_TEXCONV` set to its full path |

Run the commands from a Command Prompt in the `modkit` folder (or the source repository folder).

## Concepts

- **Preset.** One JSON file describes one species. The fields and their limits are in [preset.schema.json](preset.schema.json); copy a file from [presets](presets/) to start.
- **Package.** `generate.py` writes one folder per species, `<output>/<species>/`, with four mesh levels (`lod0.glb` to `lod3.glb`), lossless PNG textures with full mip chains, and a `manifest.json` that records what was measured. A `SHA256SUMS` file in `<output>` covers every package.
- **Cook.** `cook.py` turns packages into the meshes, KTX2 textures and `models.json` records the game reads.

## Commands

Make one species:

```
py -3 tools/blender_pipeline/tree_maker/generate.py --blender "<path to blender.exe>" --output work/out --scratch work/scratch --preset tools/blender_pipeline/tree_maker/presets/palm.json
```

`--preset` may be given more than once. Without it, every preset in `presets/` is built. `--sheet <file>.png` also renders a proof sheet of all built species. Intermediate renders and Blender logs stay in the `--scratch` folder. Use a fresh `--output` folder when you change texture sizes, so old mip files cannot end up in the new package.

Check a package against its preset (standard-library Python only):

```
py -3 tools/blender_pipeline/tree_maker/budget.py work/out/palm --preset tools/blender_pipeline/tree_maker/presets/palm.json
```

The check rebuilds the expected file list from the preset, validates every PNG (chunk lengths and CRCs) and GLB (triangle counts, embedded image sizes, every mip level), rejects extra files and verifies the SHA-256 values in the manifest. The manifest format is in [manifest.schema.json](manifest.schema.json).

Cook packages for the game (output folder first, then one or more package folders):

```
py -3 tools/blender_pipeline/tree_maker/cook.py work/pack work/out/palm --cache work/cache
```

## Preset fields

| Setting | Effect |
|---|---|
| `species`, `form`, `seed` | Output folder name, branching style (`broadleaf`, `pine` or `palm`), and the integer random seed. |
| `trunk.height`, `radius`, `lean` | Height and base radius in metres. `lean` is the sideways shift as a fraction of the height. |
| `branches.count`, `spread` | Number of main limbs, pine whorl branches or palm fronds, and their reach in metres. |
| `leaf_card_set.color`, `scale` | Leaf colour as RGB bytes, and a size multiplier for the leaf sprays. |
| `bark_material.color` | Base bark colour as RGB bytes. |
| `target_triangles` | Four falling triangle ceilings, one per level. The last level is the far card and needs 4 triangles. |
| `texture_sizes.bark`, `leaf`, `far` | Square power-of-two sizes for the bark and leaf textures and the far-card renders. |
| `max_bytes` | Limit for all GLBs and PNGs of the package together. |

## How it works

- Bark and leaf colour, normal and opacity maps are procedural: periodic functions and drawn leaf shapes, with a full mip chain down to 1 pixel. Normal mips are renormalised; colour and opacity mips are box-filtered.
- Each mesh level spends its triangle budget on the trunk and branches first and uses the rest for bent leaf strips.
- The far card is two crossing quads with two orthographic RGBA renders of level 0, trimmed to the canopy and unlit (its lighting is fixed when it is rendered).
- The same Blender build, CPU settings, Pillow and NumPy versions give the same bytes; another Blender version may not.

## Related

- `docs/howto/add-a-tree.md`: a new species in the game, step by step
- `docs/howto/editors/tree-maker.md`: the tree maker page of the editors index
- The generator, geometry rules and texture patterns are original code of this project. Blender's [licensing FAQ](https://www.blender.org/support/faq/) covers the ownership of artwork made with it.

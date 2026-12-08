# How do I generate a new tree with the tree maker?

Goal: turn one small JSON preset into a four-level tree model with textures.

Status: generating and checking a pack is **verified by doing**. Getting the tree into the game is done by the cook and mod steps on [add-a-tree.md](../add-a-tree.md) (job B), which was run in game; this page stops at the generated pack.

## You need

- A source checkout of the project (download steps: "Before you start" in the [index](../README.md)). The tree maker is in `tools/blender_pipeline/tree_maker`. It is not in the release zip.
- Blender 5.1 (it ran headless with Blender 5.1).
- Python 3 with NumPy and Pillow 10.1 or later.

## Worked example: one oak

1. Create the preset `howto_oak.json`. The copy used here is in `docs/howto/examples/editors/tree-preset/`. Its key values:

   | Field | Value |
   |---|---|
   | `species`, `form` | `howto_oak`, `broadleaf` |
   | `seed` | `4417` |
   | `trunk` | height 7.5, radius 0.35, lean 0.05 |
   | `branches` | count 7, spread 3.2 |
   | leaf colour, bark colour | `[70,110,45]`, `[95,78,62]` |
   | `target_triangles` | `[8000, 3000, 800, 4]` |
   | `texture_sizes` | bark 512, leaf 512, far 256 |
   | `max_bytes` | `10485760` |

   The full field list is in `tools/blender_pipeline/tree_maker/preset.schema.json`.

2. Run the generator from the checkout folder:

   ```
   py -3 -B tools/blender_pipeline/tree_maker/generate.py --blender "C:/Program Files/Blender Foundation/Blender 5.1/blender.exe" --output out --scratch work --preset howto_oak.json
   ```

   It took a few minutes and finished with exit code 0.

3. Check the pack:

   ```
   py -3 -B tools/blender_pipeline/tree_maker/budget.py out/howto_oak --preset howto_oak.json
   ```

## Check it worked

The checker prints:

```
PASS howto_oak: [7996, 3000, 800, 4], 2969751 asset bytes
```

`out/howto_oak/` holds `lod0.glb` to `lod3.glb`, a `textures` folder with every mip level, and `manifest.json`. The triangle counts must stay at or under your `target_triangles`. The in-game picture is on [add-a-tree.md](../add-a-tree.md), for a different example tree.

## Common mistakes

- A missing preset file. The generator stops. Give the full path.
- Reusing an old output folder after changing texture sizes. Old mip files then stay in the package. Use a fresh folder.
- Texture sizes that are not square powers of two.

## Limits

- The tree maker writes GLB and PNG. The game reads them through a mod: `cook.py` turns the pack into engine meshes and KTX2 textures, and `make_tree_mod.py` writes the mod. Both steps are on [add-a-tree.md](../add-a-tree.md). The game's own updated trees are a separate pack in `data/tree_maker/` (a `mapping.json` from stock tree names to eight species); your mod's record wins over it.
- Day and night relighting, in-game LOD choice and engine-space scale are marked as integration work in the tool's own README.
- The complete route into the game is on [add-a-tree.md](../add-a-tree.md).

Back to the [editors index](README.md).

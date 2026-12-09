# Generate a new tree with the tree maker

The tree maker turns one small JSON preset into a tree package: four levels of detail as GLB models, bark and leaf textures with every mip level, and a manifest. This page writes a preset for an oak, generates its package and checks it against the preset's triangle and size budgets. Getting the tree into the game is on [add-a-tree.md](../add-a-tree.md).

![The tree maker's species sheet for the stock broadleaf preset: the four levels of detail, shaded and as wireframe](../images/tree-maker.jpg)

*The picture is the `--sheet` output for the stock `broadleaf` preset, not for the oak below.*

## Requirements

| What | Detail |
|---|---|
| The tools | The `modkit` folder of the release, or a source checkout. The tree maker is in `tools/blender_pipeline/tree_maker/`. |
| Blender | Blender 5.1. The generator runs it in the background; no Blender window opens. |
| Python | Python 3 with NumPy and Pillow 10.1 or later (`py -3 -m pip install numpy pillow`). |

## Concepts

- **Preset.** A JSON file that describes one species: its form, seed, trunk, branches, colours, triangle budget per level of detail, texture sizes and a byte budget. The full field list is `tools/blender_pipeline/tree_maker/preset.schema.json`.
- **Package.** The generator's output for one species: `lod0.glb` to `lod3.glb`, a `textures` folder and `manifest.json`.
- **Budget check.** `budget.py` compares a package with its preset and prints `PASS` or `FAIL`.
- **Stock presets.** Eight presets are in `tools/blender_pipeline/tree_maker/presets/`: broadleaf, conifer, fir, jungle_shrub, open_pine, palm, redwood and willow. They are good starting points for your own.

## Using the tool

Run every command from the `modkit` folder (or the checkout folder). The example preset is in the modkit, so the commands give its full path.

### 1. Write the preset

The example is `docs/howto/examples/editors/tree-preset/howto_oak.json`:

```json
{
  "species": "howto_oak",
  "form": "broadleaf",
  "seed": 4417,
  "trunk": { "height": 7.5, "radius": 0.35, "lean": 0.05 },
  "branches": { "count": 7, "spread": 3.2 },
  "leaf_card_set": { "color": [70, 110, 45], "scale": 1.0 },
  "bark_material": { "color": [95, 78, 62] },
  "target_triangles": [8000, 3000, 800, 4],
  "texture_sizes": { "bark": 512, "leaf": 512, "far": 256 },
  "max_bytes": 10485760
}
```

For your own tree, copy it, give `species` a new name and change the values.

### 2. Generate the package

```
py -3 -B tools/blender_pipeline/tree_maker/generate.py --blender "C:/Program Files/Blender Foundation/Blender 5.1/blender.exe" --output out --scratch work --preset docs/howto/examples/editors/tree-preset/howto_oak.json
```

- `--blender` is the path to your `blender.exe`.
- `--output` is where packages go, one folder per species (`out/howto_oak/`).
- `--scratch` holds Blender's working files and its log (`work/howto_oak/blender.log`).
- `--preset` can be given more than once. Without it the generator builds all eight stock presets.
- Add `--sheet sheet.png` to also draw a picture like the one at the top.

It takes a few minutes and ends with a line such as `howto_oak: [7996, 3000, 800, 4], 2969751 bytes`.

### 3. Check the package

```
py -3 -B tools/blender_pipeline/tree_maker/budget.py out/howto_oak --preset docs/howto/examples/editors/tree-preset/howto_oak.json
```

## How it works

The generator checks the preset, bakes the bark and leaf textures in Python, then runs Blender headless to build the four meshes and export them as GLB. It then writes the far-texture mips, measures the package into `manifest.json` and writes a `SHA256SUMS` file for the whole output folder.

## Check it worked

The checker prints:

```
PASS howto_oak: [7996, 3000, 800, 4], 2969751 asset bytes
```

`out/howto_oak/` holds `lod0.glb` to `lod3.glb`, the `textures` folder and `manifest.json`. Each triangle count is at or under the matching `target_triangles` value.

## Best practices

**Do**
- Give the preset's path from the folder you run in.
- Use a fresh output folder after you change texture sizes.
- Keep texture sizes square powers of two (256, 512, 1024).

**Don't**
- Reuse an old output folder after changing texture sizes: the old mip files stay in the package.
- Give two presets the same `species`: they write to the same folder.

**Debugging**
- `Blender failed (...), see .../blender.log`: open that log. A wrong `--blender` path also ends here.
- `FAIL: ...` from `budget.py`: the message names the budget that was missed. Lower `target_triangles` or the texture sizes, or raise `max_bytes`.

## Limits

- The tree maker writes GLB and PNG only. The game reads trees through a mod: `cook.py` turns the package into engine meshes and KTX2 textures, and `make_tree_mod.py` writes the mod. Both are on [add-a-tree.md](../add-a-tree.md).
- The game's own updated trees are a separate pack in `data/tree_maker/` (a `mapping.json` from stock tree names to eight species). A record in your mod wins over it.

## Verification

- Run for this page: the oak preset passes the tree maker's preset check.
- Run earlier with Blender 5.1: generate and check the oak package, with the `PASS` line above.
- Read in code: the generator's options, its output files and the `PASS` and `FAIL` lines.
- The in-game picture is on [add-a-tree.md](../add-a-tree.md), for a different example tree.

## Related

- [add-a-tree.md](../add-a-tree.md): cook the package and put the tree in the game
- [Editors and tools index](README.md)

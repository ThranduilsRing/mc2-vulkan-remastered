# Add a tree

This example makes a new tree species with the tree maker and puts it into the game: an orange autumn oak that replaces the palm trees of mission 1. It also shows the simpler job of placing a species the game already has into a map with the Mission Editor.

![Orange autumn oaks standing on the mission 1 island where the palms were, seen from the sea at a low angle](images/add-a-tree.jpg)

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed |
| Python | 3.14 or newer, with NumPy and Pillow (`py -3 -m pip install numpy Pillow`) |
| Blender | 5.1 (free, blender.org). Not included with the game |
| texconv | `texconv.exe` from Microsoft DirectXTex (github.com/microsoft/DirectXTex/releases). Not included with the game. Set `MC2_TEXCONV` to its full path |
| Tree maker | `tools/blender_pipeline/tree_maker/` in the `modkit` folder (see [editors/tree-maker.md](editors/tree-maker.md)) |
| Example files | `docs/howto/examples/add-a-tree/`: `autumn_oak.json` (the preset) and `make_tree_mod.py` (turns the cooked tree into a mod) |
| Where to run commands | a Command Prompt in the `modkit` folder (see "Before you start" in the [index](README.md)). `..` is then your game folder |
| Placing trees (part A) | the Mission Editor, see [editors/mission-editor.md](editors/mission-editor.md) |

## Concepts

- **Species.** Every tree in a map has a species name, such as `palm1`, `palms`, `pine1` or `tc1_1`. The map stores only the name; the mesh and textures come from the species.
- **Placement lives in the mission.** Where trees stand is stored in the mission's `.pak` file, which only the Mission Editor writes.
- **Render override.** A record in a mod's `data/model_overrides/models.json` gives a species a new mesh. The map does not change, but every tree of that species in every map does. The tree keeps the stock tree's footprint and collision.
- **The Trees option.** The game's own updated trees are used only when **Trees** is **Remastered** (Graphics Options, Display section; applies on mission load; saved as `UpdatedTrees` in `options.cfg`). A tree record in a mod applies with either setting.

## Walkthrough

### A. Place an existing species in a map

1. Open the map in the Mission Editor: double-click `Mission Editor.exe`, or run `mc2.exe --editor -mission mc2_01` in the game folder.
2. In **Tools**, open **Place Tool**, pick the tree under **Object type**, click **Place on map**, then click the terrain. [editors/mission-editor.md](editors/mission-editor.md) walks through exactly this with a birch.
3. Save with **Save As** under a new mission name, and carry the saved mission in your mod as [add-a-mission.md](add-a-mission.md) describes.

### B. Make a new species and replace a stock tree

#### 1. Write the preset

`docs/howto/examples/add-a-tree/autumn_oak.json` describes a broadleaf tree with seed 7001, orange leaves, brown bark and four levels of detail:

```json
{
  "species": "autumn_oak",
  "form": "broadleaf",
  "seed": 7001,
  "trunk": {"height": 9.0, "radius": 0.5, "lean": 0.03},
  "branches": {"count": 14, "spread": 3.6},
  "leaf_card_set": {"color": [214, 120, 30], "scale": 1.1},
  "bark_material": {"color": [96, 78, 60]},
  "target_triangles": [12000, 3000, 800, 4],
  "texture_sizes": {"bark": 512, "leaf": 512, "far": 256},
  "max_bytes": 10485760
}
```

The species name and the seed together name the result: `autumn_oak_7001`.

#### 2. Generate the tree with Blender

```
py -3 tools/blender_pipeline/tree_maker/generate.py --blender "<path to blender.exe>" --output work/out --scratch work/scratch --preset docs/howto/examples/add-a-tree/autumn_oak.json
```

This writes `work\out\autumn_oak\` with four meshes (`lod0.glb` to `lod3.glb`), their textures and a `manifest.json`, and prints the triangle counts, for example `autumn_oak: [11996, 3000, 800, 4], 3259857 bytes`.

#### 3. Cook it for the game

The output folder comes first, then the tree folder:

```
set MC2_TEXCONV=<full path to texconv.exe>
py -3 tools/blender_pipeline/tree_maker/cook.py work/pack work/out/autumn_oak --cache work/cache
```

This writes `work\pack\` with the game meshes (`tm_autumn_oak_7001_l0.glb` to `_l3.glb`), block-compressed KTX2 textures and a `models.json` with one record per level, and prints `Cooked ... asset bytes`.

#### 4. Make the mod

`make_tree_mod.py` takes the pack folder, the species and seed, the new mod folder, and the stock species to replace:

```
py -3 docs/howto/examples/add-a-tree/make_tree_mod.py work/pack autumn_oak_7001 ../mods/howto-autumn-tree palm1 palms
```

It prints `wrote ..\mods\howto-autumn-tree for palm1, palms` (Python on Windows prints the folder with backslashes). It copies the cooked meshes and textures into `data/model_overrides/` unchanged, writes `mod.json`, and writes one record per stock name. This is the part of `make_tree_mod.py` that builds the records:

```python
DISTANCES = [288.0, 432.0, 576.0]  # switch distances (world units) of LOD1, LOD2 and the far card LOD3
...
    base = models[f"tree:{variant}_l0"]
    lods = []
    for i, distance in enumerate(DISTANCES, start=1):
        level = models[f"tree:{variant}_l{i}"]
        lods.append({"lod": i, "source": level["source"], "distance": distance, "materials": level["materials"]})
    records = []
    for name in names:
        rec = {k: v for k, v in base.items() if k != "replaces"}
        rec["replaces"] = f"tree:{name}"
        rec["scale"] = 1.0
        rec["lods"] = lods
        records.append(rec)
```

Each record keeps the cooked level 0 fields (`"type": "model"`, `"renderOnly": true`, `"fallback": "stock"`, `source`, `materials`), points `replaces` at the stock species, and lists levels 1 to 3, each with its own `materials`, so the far card draws with its own texture.

#### 5. Start the game with the mod

In a Command Prompt in the game folder:

```
set MC2_ACTIVE_MOD=howto-autumn-tree
set MC2_MODOVERRIDE_TRACE=1
mc2.exe >stderr.log 2>&1
```

Load mission 1.

### C. Make a colour variant

A colour mod is the same recipe with only the colours of the preset changed. Keep the seed, sizes, triangle targets and every other field the same, so the two variants differ in colour alone. Change `species` so the output folders do not collide.

| Variant | `species` | `leaf_card_set.color` | `bark_material.color` | Look |
|---|---|---|---|---|
| A (recommended) | `autumn_oak` | `[214, 120, 30]` | `[96, 78, 60]` | autumn orange, the example above |
| B | `dark_oak` | `[38, 92, 40]` | `[70, 56, 44]` | dark forest green |

Run steps 2 to 5 again with the new preset and a new mod folder name. Two things to know before you pick a colour:

- The example replaces the stock palm geometry as well as the colour: the mod swaps `palm1` and `palms` for a broadleaf mesh. It is not a palette change on the palms. A colour-only mod that keeps the palm shape needs its own palm mesh and is not covered here.
- Keep foliage in natural greens, yellows, oranges and browns. Bright lime or teal leaves read as artificial in the low-angle game camera and were rejected in review.

The example applies the mod as the active mod (`MC2_ACTIVE_MOD=<mod>`, step 5). Mounted from the MODS column of a stock campaign instead, the stock-props guard keeps the stock `data/tgl/` props and buildings and drops pack overrides of them; mechs and vehicles are exempt. The guard does not touch the files this mod ships: `models.json` and the meshes and textures under `data/model_overrides/` stay mounted when the mod is a dependency, and the registry reads dependency folders too (see How it works). That is proven at the file level only. The unit test `MODDING-12.5/colour mod keys stay mounted through the stock props guard` in `tests/unit/test_mission_environment.cpp` shows that a dependency's `models.json`, mesh and texture are still opened from the pack beside their packed stock twins. It does not show that the trees then render, which has not been tried through the MODS column. The guard itself is covered by `MODDING-12.5/stock props guard` in the same file, for loose and packed stock, active and dependency mounts, and fresh and cached indexes.

## How it works

At start-up the game reads every `data/model_overrides/models.json` of the mounted mods and checks each record. A record is kept only if `type` is `"model"`, `renderOnly` is `true`, `fallback` is `"stock"`, `scale` is `1.0` (or left out) and `replaces` is `<class>:<name>` with the class `tree`, `staticProp` or `vehicle`. Anything else is dropped with a `[MODOVERRIDE] dropped '<key>': <reason>` line.

When a mission loads a species that has a record, the game imports the record's meshes in place of the stock ones. Tree-maker output is recognised by its `TreeMakerUnits` root node and read Y-up as written; another Y-up model can say `"upAxis": "y"` in its record. Textures are looked for beside the model first, then in `data/tgl/128/`.

## Check it worked

The palms on the beach are now orange oaks. They stand upright, have leaves and bark, and cast shadows.

`stderr.log` has one line per replaced species (printed with or without the trace):

```
[MODOVERRIDE] mods/howto-autumn-tree/data/model_overrides: 2 override(s), 0 condition pick(s) merged (total 2)
[MODOVERRIDE] tree 'palm1': render override applied (condition=pristine destroyed=stock)
[MODOVERRIDE] tree 'palms': render override applied (condition=pristine destroyed=stock)
```

`MC2_MODOVERRIDE_TRACE` adds a line per texture slot, such as `[MODOVERRIDE_TEX] slot=0 name='tm_autumn_oak_7001_l0_1.tga' -> gosHandle=497 alpha=0`, and a `[MODOVERRIDE_TRACE] tree '<name>'` line for every species a mission loads, which is how you find the stock names.

## Best practices

**Do**
- Read the stock species names from the `[MODOVERRIDE_TRACE] tree '<name>'` lines before you write `replaces`.
- Let `make_tree_mod.py` write the records: every level needs its own `materials`.
- Keep `scale` at `1.0` and size the tree in the preset.

**Don't**
- Hand-edit `renderOnly`, `fallback` or `scale`: any other value drops the record.
- Use a model that is not tree-maker output without `"upAxis": "y"` if it is authored Y-up.

**Debugging**
- `cook.py` stops with `texconv not found at ... (set MC2_TEXCONV ...)`: set `MC2_TEXCONV` to the full path of `texconv.exe`.
- Trees dark red with no leaves: the colour textures are missing. The log has `[MODOVERRIDE_TEX] ERROR model '...' texture '...' (or its .ktx2) not found; searched: ...` with every folder it tried.
- Brown flat panels in the distance: a level has no `materials` of its own and borrows level 0's.
- Nothing changed: check the `[MODOVERRIDE] dropped` lines, that `mod.json` and `models.json` are valid JSON, and the species name after `tree:`. After adding files to a mod that was loaded before, start once with `set MC2_REBUILD_MOD_CACHE=1`.

## Limits

- Replacing a species changes every tree of that name in every map. You cannot make one tree differ from its neighbours this way.
- A mod folder alone cannot add a species to a map. Placing needs the Mission Editor and a saved mission; placing a new species that way was not tried.
- Destroyed trees keep the stock look (`destroyed=stock` in the log).
- The game's own updated trees are a separate pack in `data/tree_maker`. A mod can replace that pack's files only whole, and a mod's own record wins over the pack's record.

## Verification

- Part B, steps 1 to 5, was run on a 0.1.3 build on 2026-12-08 in a fresh install: `generate.py`, `cook.py` and `make_tree_mod.py` as written above, then mission 1 with the mod active. The log lines above are from that run and the picture above was taken in it.
- `make_tree_mod.py` was run again on 2026-12-08 on a stand-in pack (pure Python, no Blender) and wrote the records as described.
- Part A was not repeated for this page; the same editor steps were run with a birch for [editors/mission-editor.md](editors/mission-editor.md).

## Related

- [editors/tree-maker.md](editors/tree-maker.md): presets and the tree maker itself
- [add-a-prop.md](add-a-prop.md): the same render override for buildings and props
- [add-a-mission.md](add-a-mission.md): carry an edited mission in a mod
- [package-a-mod.md](package-a-mod.md): share the mod

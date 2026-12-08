# How do I add a tree?

Goal: get a tree you made into a map. Two jobs: (A) use a tree species the game already has, (B) make a new species and replace stock trees with it.

Worked example: an orange autumn oak that replaces the palm trees of mission 1.

## You need

- The released game, installed.
- For job B only: Blender 5.1 (blender.org), Python 3.14 or newer with NumPy and Pillow, and the tree maker (`tools/blender_pipeline/tree_maker/`, in the `modkit` folder of the release; see "Before you start" in the [index](README.md) and [editors/tree-maker.md](editors/tree-maker.md)). Run the commands below from the `modkit` folder.
- For job B step 3 (cooking textures): `texconv.exe` from Microsoft's DirectXTex (github.com/microsoft/DirectXTex/releases, the file `texconv.exe`). It is not in the release. Put it anywhere and set `MC2_TEXCONV` to its full path before running `cook.py`; without it `cook.py` stops with `texconv not found`.
- The example files in `docs/howto/examples/add-a-tree/`: `autumn_oak.json` (the tree preset) and `make_tree_mod.py` (turns the maker's output into a mod).
- For job A: the Mission Editor. See [editors/mission-editor.md](editors/mission-editor.md).

## Background

- Every tree in a map has a species name, such as `palm1`, `palms`, `pine1`, `tc1_1`. The map stores the name. The mesh and textures come from the species.
- Where trees stand is stored in the mission's `.pak` file. Only the Mission Editor writes it.
- A mod can give a species a new mesh. The map does not change. Every tree of that species in every map changes.
- The game's own updated trees are used only when the graphics option **Trees** is set to **Remastered** (Graphics Options, Display section; applies on mission load; stored as `UpdatedTrees` in `options.cfg`). A tree record in a mod applies in both modes.

## A. Place an existing species in a map

1. Open the map in the Mission Editor (`mc2.exe --editor -mission mc2_01`, or double-click `Mission Editor.exe`).
2. In **Tools**, open **Place Tool**, choose the tree under **Object type**, click **Place on map**, then click the terrain. [editors/mission-editor.md](editors/mission-editor.md) walks through exactly this with a birch.
3. Save the mission with **Save As** under a new name. Put the saved `.pak` in your mod under `data/missions/`.

Status: the same editor steps were run with a birch on the editor page; this page did not repeat them with your species. Save under a new mission name, and see [add-a-mission.md](add-a-mission.md) for the mission files a mod carries. Check the result in the game.

## B. Make a new species and replace a stock tree

1. Make the preset. `autumn_oak.json` is the example. It is a broadleaf tree with seed 7001, orange leaves, brown bark and a few thousand triangles.

2. Generate the tree with Blender:

   ```
   py -3 tools/blender_pipeline/tree_maker/generate.py --blender "<path to blender.exe>" --output work/out --scratch work/scratch --preset docs/howto/examples/add-a-tree/autumn_oak.json
   ```

   This writes `work/out/autumn_oak/` with four mesh levels (`lod0.glb` to `lod3.glb`) and their textures.

3. Cook the textures into the game's pack format. The output folder comes first:

   ```
   py -3 tools/blender_pipeline/tree_maker/cook.py work/pack work/out/autumn_oak --cache work/cache
   ```

   This writes the cooked meshes, compressed KTX2 textures and a `models.json` into `work/pack/`.

4. Make the mod. The script takes the pack folder, the species and seed, the new mod folder, and the stock names to replace:

   ```
   py -3 docs/howto/examples/add-a-tree/make_tree_mod.py work/pack autumn_oak_7001 "<game folder>/mods/howto-autumn-tree" palm1 palms
   ```

   The script does these things for you:

   - copies the meshes and textures into `data/model_overrides/` unchanged (the game reads the maker's Y-up meshes as written and finds the textures beside them)
   - writes one record per stock name into `data/model_overrides/models.json`, with three more mesh levels, the far card included, each with its own materials
   - writes `mod.json`

   A record looks like this:

   ```json
   { "type": "model", "class": "tree", "replaces": "tree:palm1",
     "source": "tm_autumn_oak_7001_l0.glb", "renderOnly": true,
     "scale": 1.0, "fallback": "stock",
     "lods": [ { "lod": 1, "source": "tm_autumn_oak_7001_l1.glb", "distance": 288.0 },
               { "lod": 2, "source": "tm_autumn_oak_7001_l2.glb", "distance": 432.0 },
               { "lod": 3, "source": "tm_autumn_oak_7001_l3.glb", "distance": 576.0,
                 "materials": { "version": 2, "slots": [ "..." ] } } ] }
   ```

   The `renderOnly`, `scale` and `fallback` values must be exactly as shown. Any other value drops the record. The tree keeps the stock tree's footprint and collision.

5. Start the game with the mod:

   ```
   set MC2_ACTIVE_MOD=howto-autumn-tree
   set MC2_MODOVERRIDE_TRACE=1
   mc2.exe
   ```

   Load mission 1. The trace prints one line per replaced species, for example `tree 'palm1': render override applied`.

## Check it worked

The palms of the beach are now orange oaks. They stand upright, have leaves and bark, and cast shadows. Palm trees are gone from the foreground.

![Orange autumn oaks standing on the mission 1 beach](images/add-a-tree.jpg)

If a texture is missing, the log says `[MODOVERRIDE_TEX] ERROR model '...' texture '...' not found; searched: ...`, with every folder it tried.

## Status of this page

Works. Proof: `G:/mc2-proofs/mod-proofs-5/` (before: white bare trees; after: orange autumn oaks with leaves and bark, low-angle views of mission 1). The earlier white-oak bug was an engine bug, now fixed: a replaced tree whose textures differed from the species' defaults left the batched draw path for an untextured one. Needs a build that includes the `publishTo` fix (`mclib/tree_texture_bindings.h`).

How it was checked: `autumn_oak.json` through `generate.py`, `cook.py` and `make_tree_mod.py` as written above, mod active, mission 1, trace on. The trace shows `tree 'palm1': render override applied`; the picture shows orange oaks where the palms stood.

Engine behaviour worth knowing: no GLB patch (a mod's tree-maker output is detected from its `TreeMakerUnits` root node and read Y-up as written; any other Y-up model can say `"upAxis": "y"` in its record); textures are looked up beside the model first, then in `data/tgl/128/`; a lod entry may carry its own `materials`, which makes the far card draw with its own texture instead of the trunk's.

`modern-tree-pack-v1` is source-only: its output was not loaded in the game, so it is not shipped as a ready mod.

## Common mistakes

- Trees upside down or buried, from a model that is not tree-maker output. Add `"upAxis": "y"` to its record if it is authored Y-up. Stock-style models keep the old convention.
- Trees dark red with no leaves. The colour textures are not beside the meshes or in `data/tgl/128/`. The log names the missing file.
- Brown flat panels in the distance. A lod entry has no `materials` of its own, so it borrows level 0's. Give each lod entry the `materials` of its own record in `models.json` (the script does).
- White or untextured trees with the texture log clean. You are on a build older than the `publishTo` tree fix.
- Wrong species name. The name after `tree:` must be the stock name exactly. Use the trace to read the names a mission uses.
- Nothing changed. Check that the mod is active, and that `mod.json` and `models.json` are valid JSON.

## Limits

- Replacing the species changes every tree of that name in every map. You cannot make one tree different from its neighbours with this route.
- You cannot add a species that no map uses yet and place it from a mod folder alone. Placing needs the Mission Editor and a saved mission `.pak`. Placing a new tree this way was not verified.
- Needs Blender 5.1 (free, blender.org). The tree maker itself is in `modkit`; Blender is not included.
- The Remastered option is a whole-pack choice. The game's own updated trees are a separate pack in `data/tree_maker`. A mod can replace that pack's files, but only whole files at a time. A mod's own tree record wins over the pack's record.

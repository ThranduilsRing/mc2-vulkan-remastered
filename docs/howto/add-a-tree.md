# How do I add a tree?

Goal: get a tree you made into a map. Two jobs: (A) use a tree species the game already has, (B) make a new species and replace stock trees with it.

Worked example: an orange autumn oak that replaces the palm trees of mission 1.

## You need

- The released game, installed.
- For job B only: Blender 5.1, Python 3, and the tree maker (`tools/blender_pipeline/tree_maker/` in the source repository). See [editors/tree-maker.md](editors/tree-maker.md).
- The example files in `docs/howto/examples/add-a-tree/`: `autumn_oak.json` (the tree preset) and `make_tree_mod.py` (turns the maker's output into a mod).
- For job A: the Mission Editor. See [editors/mission-editor.md](editors/mission-editor.md).

## Background

- Every tree in a map has a species name, such as `palm1`, `palms`, `pine1`, `tc1_1`. The map stores the name. The mesh and textures come from the species.
- Where trees stand is stored in the mission's `.pak` file. Only the Mission Editor writes it.
- A mod can give a species a new mesh. The map does not change. Every tree of that species in every map changes.
- The game's own updated trees are used only when the graphics option **Trees** is set to **Remastered**. A tree record in a mod applies in both modes.

## A. Place an existing species in a map

1. Open the map in the Mission Editor.
2. Pick the tree in the object list and click on the terrain.
3. Save the mission. Put the saved `.pak` in your mod under `data/missions/`.

Status: not done for this page. The Mission Editor was not driven. If you do this job, check the result in the game.

## B. Make a new species and replace a stock tree

1. Make the preset. `autumn_oak.json` is the example. It is a broadleaf tree with seed 7001, orange leaves, brown bark and a few thousand triangles.

2. Generate the tree with Blender:

   ```
   py -3 tools/blender_pipeline/tree_maker/generate.py --blender "<path to blender.exe>" --output work/out --scratch work/scratch --preset autumn_oak.json
   ```

   This writes `work/out/autumn_oak/` with four mesh levels (`lod0.glb` to `lod3.glb`) and their textures.

3. Cook the textures into the game's pack format. The output folder comes first:

   ```
   py -3 tools/blender_pipeline/tree_maker/cook.py work/pack work/out/autumn_oak --cache work/cache
   ```

   This writes the cooked meshes, compressed KTX2 textures and a `models.json` into `work/pack/`.

4. Make the mod. The script takes the pack folder, the species and seed, the new mod folder, and the stock names to replace:

   ```
   py -3 make_tree_mod.py work/pack autumn_oak_7001 "<game folder>/mods/howto-autumn-tree" palm1 palms
   ```

   The script does these things for you:

   - copies the meshes into `data/model_overrides/` and turns them to the game's axis convention (a mod model is read upside down otherwise)
   - copies the colour textures into `data/tgl/128/`, where the game looks for them
   - writes one record per stock name into `data/model_overrides/models.json`, with two mesh levels
   - writes `mod.json`

   A record looks like this:

   ```json
   { "type": "model", "class": "tree", "replaces": "tree:palm1",
     "source": "tm_autumn_oak_7001_l0.glb", "renderOnly": true,
     "scale": 1.0, "fallback": "stock",
     "lods": [ { "lod": 1, "source": "tm_autumn_oak_7001_l1.glb", "distance": 288.0 },
               { "lod": 2, "source": "tm_autumn_oak_7001_l2.glb", "distance": 432.0 } ] }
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

![Orange autumn oaks standing on the mission 1 beach](img/add-a-tree.jpg)

If the trace lines say `NOT FOUND`, a texture is missing from `data/tgl/128/`.

## Common mistakes

- Trees upside down or buried. The mesh was not turned to the game's axis convention. Use the script, or give the root node scale `-5.01, -5.01, 5.01`. 5.01 is world units per metre.
- Trees dark red with no leaves. The colour textures are not in `data/tgl/128/`. The log says `[MODOVERRIDE_TEX] ... NOT FOUND`.
- Brown flat panels in the distance. The far "card" level (`lod3`) of the maker's output draws wrongly from a mod. The example leaves it out. Use only the first three levels.
- Wrong species name. The name after `tree:` must be the stock name exactly. Use the trace to read the names a mission uses.
- Nothing changed. Check that the mod is active, and that `mod.json` and `models.json` are valid JSON.

## Limits

- Replacing the species changes every tree of that name in every map. You cannot make one tree different from its neighbours with this route.
- You cannot add a species that no map uses yet and place it from a mod folder alone. Placing needs the Mission Editor and a saved mission `.pak`. Placing a new tree this way was not verified.
- The far card level of the maker's output is not usable from a mod today.
- Needs Blender 5.1 and the tree maker from the source repository. The released game does not include them.
- The Remastered option is a whole-pack choice. The game's own updated trees are a separate pack in `data/tree_maker`. A mod can replace that pack's files, but only whole files at a time. A mod's own tree record wins over the pack's record.

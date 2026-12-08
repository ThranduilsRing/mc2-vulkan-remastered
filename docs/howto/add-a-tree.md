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

![Orange autumn oaks standing on the mission 1 beach](img/add-a-tree.jpg)

If a texture is missing, the log says `[MODOVERRIDE_TEX] ERROR model '...' texture '...' not found; searched: ...`, with every folder it tried.

## Status of this page

UPDATE mod-proofs-3 (build 74c08e0d9, proof `G:/mc2-proofs/mod-proofs-3/tree/`): re-run with the glTF `baseColorFactor` now honoured for untextured materials. The picture is unchanged: the oaks still draw as white, bare trees on the horizon, so the cause is NOT the missing base colour (the oaks' materials are textured). The log is clean (`[MODOVERRIDE_TEX] slot=0 name='tm_autumn_oak_7001_l0_1.tga' -> gosHandle=497`, `slot=1 name='a_tm_autumn_oak_7001_l0_3.tga' -> gosHandle=498 alpha=1`, `tree registerStatic name=Palm1 ... lodCount=4`). THIS PAGE DOES NOT WORK AS WRITTEN YET: the mod loads but the trees do not look like orange oaks. Open problem for the static-prop/tree draw path (textures resolve, pixels are white).


The engine changes below are proven offline (unit tests, box build). In game (build cd819d319, proof `G:/mc2-proofs/mod-proofs-1/tree/`) the tree mod loads: the log shows the four mesh levels cooked, the textures found (`[MODOVERRIDE_TEX] ... gosHandle=...`, no error line) and `tree registerStatic name=Palm1 ... lodCount=4`. But the picture is NOT right: the palms of mission 1 appear as white, bare, spiky trees on the horizon, not orange oaks with leaves. So this page is NOT verified. The picture above shows the earlier, workaround version. Open problem: the trees draw white although every texture resolved.

What changed: no GLB patch (a mod's tree-maker output is detected from its `TreeMakerUnits` root node and read Y-up as written; any other Y-up model can say `"upAxis": "y"` in its record); textures are looked up beside the model first, then in `data/tgl/128/`; a lod entry may carry its own `materials`, which is what makes the far card draw with its own texture instead of the trunk's.

## Common mistakes

- Trees upside down or buried, from a model that is not tree-maker output. Add `"upAxis": "y"` to its record if it is authored Y-up. Stock-style models keep the old convention.
- Trees dark red with no leaves. The colour textures are not beside the meshes or in `data/tgl/128/`. The log names the missing file.
- Brown flat panels in the distance. A lod entry has no `materials` of its own, so it borrows level 0's. Give each lod entry the `materials` of its own record in `models.json` (the script does).
- Wrong species name. The name after `tree:` must be the stock name exactly. Use the trace to read the names a mission uses.
- Nothing changed. Check that the mod is active, and that `mod.json` and `models.json` are valid JSON.

## Limits

- Replacing the species changes every tree of that name in every map. You cannot make one tree different from its neighbours with this route.
- You cannot add a species that no map uses yet and place it from a mod folder alone. Placing needs the Mission Editor and a saved mission `.pak`. Placing a new tree this way was not verified.
- Needs Blender 5.1 and the tree maker from the source repository. The released game does not include them.
- The Remastered option is a whole-pack choice. The game's own updated trees are a separate pack in `data/tree_maker`. A mod can replace that pack's files, but only whole files at a time. A mod's own tree record wins over the pack's record.

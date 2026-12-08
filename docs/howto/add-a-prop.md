<!-- doc-status: current | mod-pages-1 2026-12-08 | status: verified in game (build ff9fab9be): the replaced lookout tower is visible in mission 1, proof G:/mc2-proofs/mod-pages-1/prop_tower/prop_tower_blue.png; placing a NEW prop in a map was not tried -->
# How do I add a prop or building?

Goal: show your own mesh and texture in place of a stock static building or prop.

Worked example: a water tower with four legs, a blue tank and a red cone roof replaces the lookout tower in mission 1.

## You need

- The released game, installed.
- Python 3. The example script needs nothing else.
- The example in `docs/howto/examples/add-a-prop/` (source repository, see "Before you start" in the [index](README.md)): `make_prop.py` makes the mesh, texture and the records.
- To place the prop in a mission: the Mission Editor. See [editors/mission-editor.md](editors/mission-editor.md).

## Background

- A prop has two parts. The game logic part (footprint, hit points, collision, what the map stores) is the object definition. The picture part is the mesh and texture.
- A mod can replace the picture part of a stock prop. The object definition and footprint stay as they were. This is the "render override".
- The map holds the prop's appearance name, such as `lookouttower`. Every prop of that name in every map gets the new mesh.

## Formats

- Mesh: glTF binary (`.glb`). Triangles only. One or more materials. UV coordinates on the mesh.
- Axis rule: the game reads a mod mesh with x and y negated. To get a prop standing on the ground, author the mesh with glTF Y from `-height` to `0`. The game turns this into height `0` to `+height`, base on the ground. The example does this for you.
- Units: one metre is 5.01 world units.
- Texture: a TGA (or KTX2) named after the glTF image. The game looks next to the model first, then in `data/tgl/128/`. A texture it cannot find is logged as `[MODOVERRIDE_TEX] ERROR ...` with the folders searched (checked in game, build cd819d319, `G:/mc2-proofs/mod-proofs-1/prop/`: with the TGA present the log shows `staticProp 'lookouttower': render override applied` and `[MODOVERRIDE_TEX] slot=0 name='howto_tower.tga' -> gosHandle=...`; with the TGA removed it shows `[MODOVERRIDE_TEX] ERROR model '...howto_tower.glb' texture 'howto_tower.tga' (or its .ktx2) not found; searched: ...`; mod-pages-1 then photographed it: the blue tank on four legs stands beside the water in mission 1, `G:/mc2-proofs/mod-pages-1/prop_tower/prop_tower_blue.png`). For an image called `howto_tower.png` the file is `howto_tower.tga`. A name that starts with `a_` has alpha.
- Record: one entry in `data/model_overrides/models.json`.

## Worked example

1. Find the appearance name. Start the game with `MC2_MODOVERRIDE_TRACE=1` and load the mission. The log has one line for each prop type that loads, with its name. Mission 1 has `lookouttower`.

2. Make the mod:

   ```
   py -3 docs/howto/examples/add-a-prop/make_prop.py "<game folder>/mods/howto-prop" lookouttower
   ```

   It writes:

   ```
   mods/howto-prop/mod.json
   mods/howto-prop/data/model_overrides/models.json
   mods/howto-prop/data/model_overrides/howto_tower/howto_tower.glb
   mods/howto-prop/data/tgl/128/howto_tower.tga
   ```

   The mesh has 192 vertices and 84 triangles. The texture is 64 x 64 with three colour panels: legs, tank, roof.

3. The record in `models.json`:

   ```json
   { "overrides": [ {
     "type": "model",
     "class": "staticProp",
     "replaces": "staticProp:lookouttower",
     "source": "howto_tower/howto_tower.glb",
     "renderOnly": true,
     "scale": 1.0,
     "fallback": "stock"
   } ] }
   ```

   `type`, `renderOnly`, `scale` and `fallback` must have these exact values. Any other value drops the record.

4. Start the game with the mod active and trace on:

   ```
   set MC2_ACTIVE_MOD=howto-prop
   set MC2_MODOVERRIDE_TRACE=1
   mc2.exe
   ```

   The log shows `staticProp 'lookouttower': render override applied`.

## Check it worked

The tower beside the water is now blue with a red roof and thin legs. It stands upright on the shore, at the stock tower's position.

![The water tower standing where the lookout tower was](img/add-a-prop.jpg)

## Common mistakes

- Prop upside down or in the ground. Author glTF Y from `-height` to `0`, not `0` to `height`.
- Prop black or untextured. The TGA is missing from `data/tgl/128/`, or its name does not match the glTF image name. The log says `NOT FOUND`.
- Record ignored. Look for a `[MODOVERRIDE] dropped` line at start-up. It names the reason.
- Wrong name. The part after `staticProp:` is the appearance name from the log, not the file name of the mesh.
- Prop looks the wrong size. The mesh is not scaled for you, and `scale` must stay `1.0`. Size the mesh in the modelling tool, at 5.01 units per metre.

## Limits

- This replaces how a stock prop looks. It does not add a new kind of object. The footprint, collision, hit points and damage states stay those of the stock prop. Damaged and destroyed looks stay stock.
- A new object type needs a new entry in the game's object tables (`object2.pak` and `buildings.csv`), written by tools from the source repository. This was not done for this page.
- Placing a prop in a mission is done in the Mission Editor and saved into the mission's `.pak`. Placing was not tried for this page. The `.fit` mission file lists units only, not buildings or props.
- Every prop of the replaced name changes, in every map.
- There is no per-prop detail layer. Surface detail is the prop's own texture. See [add-a-detail-texture.md](add-a-detail-texture.md).

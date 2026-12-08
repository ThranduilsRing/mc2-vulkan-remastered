<!-- doc-status: partial | mod-chassis-1 2026-12-07 | status: variant path verified in game; new chassis path built and unit-tested, in-game run pending -->
# How do I add a mech?

Goal: put a new mech in the game. There are two jobs of very different size:

1. A new variant (a new loadout) of an existing mech. This works today and is worked through below.
2. A new chassis (a new name, mesh and animations). A modder cannot finish this from the released game alone. The page says how far it gets and lists what is missing.

Related pages: [add-a-weapon.md](add-a-weapon.md) (the weapons the variant carries), [add-a-mission.md](add-a-mission.md) (field it), [add-a-pilot.md](add-a-pilot.md), [add-an-effect.md](add-an-effect.md), [package-a-mod.md](package-a-mod.md), and the tool page `editors/mech-import.md`.

## You need

- The released game and Python 3.14 or newer (`py -3`).
- `docs/howto/examples/add-a-mech/make_variant.py` and `docs/howto/examples/add-a-mission/extract_stock.py`.
- The weapon mod from [add-a-weapon.md](add-a-weapon.md) (`howto-weapons`) for this example's loadout.
- For the mesh route only: `docs/howto/examples/add-a-mech/mesh/` holds `generate_box_mech_glb.py` (pure Python, no packages; it writes a 144-vertex untextured box mech) and its output `howto_box.glb`.

## Part 1: a new variant of an existing mech (works)

How it is stored. Each mech has a chassis table `data/objects/<mech>.csv` (here `werewolf.csv`). The file is a list of 97-row blocks, one block per variant. The name of variant n is on row 23 + 97n. Inside a block, the loadout items use column 5 (the component number from `compbas.csv`). A mission picks a variant by `VariantNumber`, counted from 0 in block order. So a new variant is a new block appended at the end, never inserted.

1. Extract the stock table (and make the weapons, if you have not yet):
   ```
   py -3 docs/howto/examples/add-a-mission/extract_stock.py <game> work data/objects/werewolf.csv
   ```
2. Append a variant: copy block 0 (the stock Werewolf), name it "Werewolf Burst", and swap three loadout rows for the new weapons (item row 30 gets component 66, the Burst Laser; item 22 gets 67, the LRM10 Rack; item 24 gets 68, its ammo). The script also removes the stock Hidden flag so the variant is listed:
   ```
   py -3 docs/howto/examples/add-a-mech/make_variant.py work/data/objects/werewolf.csv <game>/mods/howto-werewolf --base 0 --name "Werewolf Burst" --swap 30=66:"Burst Laser" --swap 22=67:"LRM10 Rack" --swap 24=68:"LRM10 Rack Ammo"
   ```
   It prints that the stock file has 1 variant block, that the new one is number 1, and the row holding its name (row 120).
3. The mod folder holds `mod.json` and `data/objects/werewolf.csv`. Activate it together with `howto-weapons` (list that in its `dependencies`, or use both with the mod picker).
4. Field it. [add-a-mission.md](add-a-mission.md) sets `VariantNumber = 1` on the first Werewolf, and adds the weapons to the purchase list so the player can also buy them.

Check it worked. The run of the example mission reports 0 content errors, and the log shows `data/objects/werewolf.csv` coming from `mods/howto-werewolf` (`[mod-hit]`). The mech in the screenshot is the new variant.

![The Werewolf Burst variant in the Howto Ridge mission](img/add-a-mission-howto-ridge.jpg)

I did not open the mech lab or the purchase screen, so the display of the new name and weapons there is unverified.

## Part 2: a new chassis (reuse a stock skeleton)

STATUS: built and covered by offline tests (`scripts/tests/test_mod_chassis.py`); the in-game run (mission load, walking screenshot) was NOT done by the lane that wrote this, because the engine change below needed a full build that did not finish. Treat steps 1-4 as untested in game until a run of `howto_chassis_01` is recorded here.

The idea: a new chassis does not need an animation exporter if it borrows a stock mech's skeleton. The glb carries the host's node names and parents (the clips bind by node name), and `AnimHost` in the `[Import]` block names the host whose gesture clips and timing are used.

Engine pieces this relies on (this branch):
- `mclib/assimp_importer.cpp`: a glb whose empty nodes carry the glTF extra `{"mc2_helper": true}` imports them as TG helper nodes (joints, weapon sockets) next to the mesh shapes, parent first. Stock glb import is unchanged when no such node exists.
- `mclib/mech3d_type.cpp`: lower LODs and the shadow come from glb files by name: `FileName1 = "<name>_lod1"` loads `data/tgl/<name>_lod1.glb`.

Steps (all scripts are in `docs/howto/examples/add-a-mech/chassis/`; `<game>` is the install):
1. Build the mod from the stock Werewolf rig (the script reads the host tgl, ini and csv from the game's pak):
   ```
   py -3 docs/howto/examples/add-a-mech/chassis/make_chassis_mod.py <game> <game>/mods/howto-chassis
   ```
   It writes `howto_box.glb` and `howto_box_lod1.glb` (43 nodes, 12 box meshes), `data/tgl/howto_boxwalker.ini` (`[Import] Source="howto_box"`, `AnimHost="werewolf"`), `data/objects/howto_boxwalker.csv`, `data/defs/chassis/howto/boxwalker/chassisdef.fit` and a `mod.json` with the `imported_mechs` and `package_chassis` capabilities. The ChassisId must be a qualified non-core id (`howto:boxwalker`); the log then shows `[PACKAGE_CHASSIS] registered howto:boxwalker`.
2. Check the rig: `py -3 tools/mech_import/lint_rig.py <mod>/data/tgl/howto_box.glb --host <extracted werewolf.tgl>` (names unique and at most 24 bytes, host nodes and parents present, LOD siblings carry the same nodes).
3. Field it: `py -3 docs/howto/examples/add-a-mech/chassis/make_chassis_mission.py <game> <game>/mods/howto-chassis-mission` (mission `howto_chassis_01`, first player mech `st CSVFile = "howto_boxwalker"`, `ul VariantNumber = 0`).
4. Run with `MC2_ACTIVE_MOD=howto-chassis-mission`.

Your own mesh: replace the box generator output with a glb of your own that keeps the node names (`py -3 tools/mech_import/tgl_nodes.py <host>.tgl` lists them). Level of detail: `<name>.glb` is LOD0, `<name>_lod1.glb` is LOD1, and so on, named in the ini `FileNameN`; the shadow shape loads from the glb named by `ShadowName`.

## Part 3: your own animation (new clips)

`tools/mech_import/gltf_to_agl.py` turns a glTF animation into a stock-format `.agl` clip (per-node rotation per frame, the root also a position; axis map and rules are in its header). Example, with an original walk cycle:
```
py -3 docs/howto/examples/add-a-mech/chassis/make_chassis_mod.py <game> <game>/mods/howto-chassis --own-walk
```
This also writes `data/anim_overrides/howto_walk.agl` and an `anims.json` that points the `Walk` gesture of `howto_boxwalker` at it ([modding-animations.md](../modding-animations.md)). Frame count must match the stock clip the ini's Gestures block expects (31 for Walk). Tested offline only (clip round trip, axis map, refusals); not seen in game.

## What is left

- An in-game run and screenshot of Parts 2 and 3 (see the status line above).
- Skeletons other than a stock one: the gesture table in the ini is frame-indexed, so a new skeleton needs its own `Gestures` frame numbers; `gltf_to_agl.py` makes the clips, the ini block is still hand work.
- `mc2_modlint` (C++) is still not shipped; `lint_rig.py` covers the rig checks.
- Mech paint schemes and decals are not covered.

## Common mistakes

- Inserting a variant block in the middle: every mission that refers to a later variant number now gets the wrong mech. Append only.
- A row count other than 97 per block, or a name on a row other than 23 + 97n.
- Using a component that is `undefined` in `compbas.csv`: the loadout loads with an empty slot. Build the weapon first.
- Basing a new mech or example on an add-on mech such as the Jenner: its mesh is not in the stock game and the mission loads with 2 content errors (`data/tgl/jenner.ase` missing).
- Expecting the mod picker to list a mech: mech mods are `assets`. See [add-a-campaign.md](add-a-campaign.md) for a mod the picker shows.
- Forgetting `MC2_REBUILD_MOD_CACHE=1` after editing a file inside an already-indexed mod.

## Limits

- Variant: tested by log and one screenshot; the mech lab and purchase UI were not opened.
- New chassis: Parts 2 and 3 are offline-tested only; no in-game proof yet.

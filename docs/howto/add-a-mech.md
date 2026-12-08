<!-- doc-status: current | howto-b 2026-12-07 | status: variant path verified; new chassis path not achieved end to end -->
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

## Part 2: a new chassis (how far it gets)

What the game needs for a mech that does not exist yet, as found in the code and the repository's own docs (`tools/mech_import/README.md`, `docs/modding/examples/mech-import/`):

1. A mesh. The game loads `data/tgl/<name>.ase`, or a `.glb` or `.fbx` named in an `[Import]` block of `data/tgl/<name>.ini`. Only the first level of detail (LOD0) is imported from a glTF file. If the import fails the game falls back to the `.ase`.
2. A skeleton and animation. The game uses frame-indexed `Gestures0..N` blocks in the `.ini`. Animation comes from files in the `.ase`/`.agl` naming convention, or from an `anims.json`. glTF animation is ignored and no exporter exists.
3. A chassis table `data/objects/<name>.csv` (Part 1 format) and a row in `buildings.csv` for the object, with an id at or above the number of packets in `object2.pak`, so the game does not take it for a stock object. The other route is a package chassis (`chassisdef.fit` and the `capabilities` entry in `mod.json`, see `docs/mod-package-format.md`).
4. Textures and paint schemes, then a pilot and a mission, as in the other pages.

What I did. I tried the mesh part on an existing mech: a mod `howto-mesh` carrying `data/tgl/werewolf.ini` (the stock file plus an `[Import]` block with `st Source = "howto_box"`) and `data/tgl/howto_box.glb` (the 144-vertex placeholder box mech from the repository's generator). I built the mod but did not get a run of it: the test harness did not find the mission through a stacked mod, and I ran out of time. So the mesh swap is untested by me; the repository example `docs/modding/examples/mech-import` documents the same mechanism (it needs `MC2_ASSIMP_MECH_IMPORT=1` or the `imported_mechs` capability).

What is missing for a modder with only the released game:

- No complete worked path for a brand-new chassis name. The buildings.csv and object-pack route is described in the code but I did not complete it, so I do not claim it works.
- No animation exporter. A new mesh needs the old frame-indexed animation of some existing mech, which means the new mech must reuse a host mech's skeleton.
- No import tool or lint in the released install: `tools/mech_import` and the mod lint are in the source repository only.
- Only LOD0 comes from glTF; lower levels of detail and the shadow shape keep stock names.
- Mech paint schemes and decals are not covered here.

## Common mistakes

- Inserting a variant block in the middle: every mission that refers to a later variant number now gets the wrong mech. Append only.
- A row count other than 97 per block, or a name on a row other than 23 + 97n.
- Using a component that is `undefined` in `compbas.csv`: the loadout loads with an empty slot. Build the weapon first.
- Basing a new mech or example on an add-on mech such as the Jenner: its mesh is not in the stock game and the mission loads with 2 content errors (`data/tgl/jenner.ase` missing).
- Expecting the mod picker to list a mech: mech mods are `assets`. See [add-a-campaign.md](add-a-campaign.md) for a mod the picker shows.
- Forgetting `MC2_REBUILD_MOD_CACHE=1` after editing a file inside an already-indexed mod.

## Limits

- Variant: tested by log and one screenshot; the mech lab and purchase UI were not opened.
- New chassis: see the lists above. Treat it as not possible from the released game yet.

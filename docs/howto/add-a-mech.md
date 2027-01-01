<!-- doc-status: current | reviewed:2026-12-08 -->
# Add a mech

This sample puts new mechs in the game in two sizes of job. **Part 1** adds a variant, a new loadout of an existing mech: the "Werewolf Burst", which carries the weapons from [add-a-weapon.md](add-a-weapon.md). **Part 2** adds a new chassis with its own name and mesh, the "Box Walker", which borrows the stock Werewolf's skeleton and animations so it walks without an animation exporter. **Part 3** gives the new chassis its own walk clip; that part loads but is not yet proven on screen.

![The mechs of the Howto Ridge mission; the first player mech is the Werewolf Burst variant](images/add-a-mission-howto-ridge.jpg)

![The Box Walker chassis (orange, no texture) walking in the Box Walker Ridge mission, low oblique camera](images/add-a-mech-chassis-boxwalker.jpg)

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2 Vulkan Remaster 0.1.3 (the 0.1.2 base zips plus the 0.1.3 update) |
| Python | 3.14 or newer (`py -3 --version`); no extra packages, no Blender |
| Scripts | `docs/howto/examples/add-a-mech/` (`make_variant.py`, `chassis/*.py`), `docs/howto/examples/add-a-mission/extract_stock.py`, `tools/mech_import/` (`lint_rig.py`, `tgl_nodes.py`, `gltf_to_agl.py`), all in the `modkit` folder |
| Part 1 also needs | the `howto-weapons` mod from [add-a-weapon.md](add-a-weapon.md) |
| Where to run | A Command Prompt in the `modkit` folder. `..` is then the game folder |

## Concepts

- **Chassis table.** Each mech has `data/objects/<mech>.csv` (here `werewolf.csv`). The first 19 rows describe the chassis. Then come 97-row blocks, one per variant; the name of variant `n` is on row 23 + 97n, and loadout item `i` is on block row 6 + i.
- **Variant number.** A mission picks a variant with `VariantNumber`, counted from 0 in block order. A new variant is appended, never inserted, so existing numbers keep their meaning.
- **Package chassis.** A mod can add a whole chassis: a definition in `data/defs/chassis/<ns>/<name>/chassisdef.fit` with a qualified `ChassisId` (`howto:boxwalker`), a mesh in `data/tgl/`, and the `imported_mechs` and `package_chassis` capabilities in `mod.json`.
- **Borrowed skeleton.** Stock clips drive nodes by name. A glb that carries the host mech's node names and parents, with `AnimHost` set in its `.ini`, walks with the host's clips.
- **Object numbers.** A mission part names its chassis by `ObjectNumber`. A package chassis has no fixed number; the game hands one out at start-up and prints it.

## Walkthrough

### Part 1: a new variant of an existing mech

#### 1. Extract the stock chassis table

```
py -3 docs/howto/examples/add-a-mission/extract_stock.py .. work data/objects/werewolf.csv
```

Variant 0 of the stock Werewolf starts at row 20:

```
VariantInfo,,,,,,,,,,,,,,,,
Identification,,,,,,,,,,,,,,,,
VariantID,0000,,,,,,,,,,,,,,,
VariantName,Razorback Prime,,,,,,,,,,,,,,,
,,,,,,,,,,,,,,,,
MasterComponentID,Load#,MechBay X,MechBay Y,CompBas#,Name,Range,Heat,Weight,1Hit Damage,...
Item0MasterId,91,-1,-1,1,Fusion Engine,NA,NA,0.00,NA,NA,0,0,ALWAYS a Fusion Engine.  DO NOT CHANGE.  ALWAYS 1,
```

The fifth column, `CompBas#`, is the row number in `compbas.csv`.

#### 2. Append the variant

`make_variant.py` copies block 0, renames it, swaps three loadout items for the new weapons (item 30 becomes row 66, item 22 becomes row 67, item 24 becomes row 68), and drops the stock `Hidden` flag so the variant is listed:

```
py -3 docs/howto/examples/add-a-mech/make_variant.py work/data/objects/werewolf.csv ..\mods\howto-werewolf --base 0 --name "Werewolf Burst" --swap 30=66:"Burst Laser" --swap 22=67:"LRM10 Rack" --swap 24=68:"LRM10 Rack Ammo"
```

It prints:

```
stock file has 1 variant block(s); the new one is number 1
wrote ..\mods\howto-werewolf\data\objects\werewolf.csv (213 rows; name on row 120)
```

The swap itself, from `make_variant.py`:

```python
    for swap in a.swap:
        item, rest = swap.split("=", 1)
        comp, label = rest.split(":", 1)
        row = block[6 + int(item)]  # block row 6 is Item0MasterId
        if not row[0].startswith(f"Item{item}MasterId"):
            print("unexpected row for item", item, row[:2])
            return 1
        row[4] = comp
        row[5] = label
```

#### 3. Make the weapons come with it

The variant names rows 66 to 68, which exist only in the `howto-weapons` mod. Open `..\mods\howto-werewolf\mod.json` and list that mod as a dependency (the script writes an empty list):

```json
  "dependencies": ["howto-weapons"]
```

Without it, the three slots load empty. The mission in step 4 already depends on both mods, so it works either way.

#### 4. Field it

[add-a-mission.md](add-a-mission.md) builds the mission "Howto Ridge", whose first player Werewolf has `ul VariantNumber = 1`, the new variant.

### Part 2: a new chassis on a stock skeleton

#### 1. Build the chassis mod

`make_chassis_mod.py` reads the Werewolf's `.tgl` (node tree), `.ini` (gesture timing) and `.csv` from the game's `stock.mc2pak`, writes a box mesh with the Werewolf's node names, and writes the chassis files:

```
py -3 docs/howto/examples/add-a-mech/chassis/make_chassis_mod.py .. ..\mods\howto-chassis
```

It prints `wrote data/tgl/howto_box.glb (43 nodes, 12 meshes)`, the same for `howto_box_lod1.glb`, and `wrote ..\mods\howto-chassis`. The `.ini` it writes starts with the import block that opts the mech into the glb importer and borrows the Werewolf's clips:

```
[Import]
st Source = "howto_box"
st AnimHost = "werewolf"


[TGLData]
st FileName0 = "howto_box"
f Distance0 = 0.0

st FileName1 = "howto_box_lod1"
f Distance1 = 1500.0
```

and the chassis definition `data/defs/chassis/howto/boxwalker/chassisdef.fit` gives it a qualified id:

```
[Chassis]
st ChassisId = "howto:boxwalker"
st Stem = "howto_boxwalker"
f Scale = 1.0
f Tonnage = 30.0
```

The example mesh has no texture. Its one material carries a `baseColorFactor` (0.604, 0.188, 0.026, linear RGB), which the game draws as orange.

#### 2. Check the rig

Extract the host skeleton and lint the new mesh against it:

```
py -3 docs/howto/examples/add-a-mission/extract_stock.py .. work data/tgl/werewolf.tgl
py -3 tools/mech_import/lint_rig.py ..\mods\howto-chassis\data\tgl\howto_box.glb --host work/data/tgl/werewolf.tgl
```

A good rig prints `[LINT_RIG] ...howto_box.glb: 0 error(s), 0 warning(s)`. The lint checks that node names are unique and at most 24 bytes, that the host's nodes and parents are present, and that the LOD files carry the same nodes.

#### 3. Build a mission that fields it

```
py -3 docs/howto/examples/add-a-mission/extract_stock.py .. work data/missions/mc2_01.fit data/missions/mc2_01.abl data/missions/mc2_01.pak data/textures/mc2_01.lst data/textures/mc2_01.burnin.tga.ktx2
py -3 docs/howto/examples/add-a-mech/chassis/make_chassis_mission.py work ..\mods\howto-chassis-mission
```

The mission `howto_chassis_01` is a copy of `mc2_01` whose first player mech becomes the Box Walker. From `make_chassis_mission.py`:

```python
        ('[Part1]\r\nul ObjectNumber = 45\r\n', f'[Part1]\r\nul ObjectNumber = {number}\r\n'),
        ('st CSVFile = "Werewolf"\r\nul VariantNumber = 0', 'st CSVFile = "howto_boxwalker"\r\nul VariantNumber = 0'),
```

`number` defaults to 1188, the number the released game gave this chassis. If your log (step 4) prints another `objType=`, run the script again with that number as a third argument. The file named by `CSVFile` decides: when an installed package chassis has that name the mission fields it whatever number the part carries, and the number only counts when no package chassis has the name. A stock chassis has no package entry, so its number still decides: leaving the stock number 45 with a stock name fields a stock Werewolf.

#### 4. Run it

The mission is not part of a campaign, so start it directly, from the game folder:

```
set MC2_ACTIVE_MOD=howto-chassis-mission
mc2.exe -mission howto_chassis_01 >stderr.log 2>&1
```

### Part 3: your own walk clip (loads; not yet proven on screen)

`tools/mech_import/gltf_to_agl.py` turns a glTF animation into a stock-format `.agl` clip. Build the chassis mod with an original walk cycle:

```
py -3 docs/howto/examples/add-a-mech/chassis/make_chassis_mod.py .. ..\mods\howto-chassis --own-walk
```

It prints `wrote data/tgl/howto_walk.agl (8 node tracks, 31 frames); the .ini names it as WalkClip`, and the chassis `.ini` gets one more line in its `[Import]` block:

```
st WalkClip = "howto_walk"
```

`WalkClip` and `IdleClip` name a clip file in `data/tgl/` (`<name>.agl` or `<name>.ase`), no path. They replace the walk (and reverse) or idle gesture; every other gesture keeps the host's clip. A name that is not a bare file name, or a file that is not there, is reported once as a content error on the mech (`[MODCLIP] WalkClip '<name>' ...; keeping the stock clip`) and the host clip plays. The frame count must match what the `.ini`'s gesture block expects (31 for `Walk`). To remap one gesture of an existing mech, use `anims.json` ([modding-animations.md](https://github.com/ThranduilsRing/mc2-vulkan-remastered/blob/main/docs/modding-animations.md), source repository).

## How it works

- **Variant.** The game reads every block of `<mech>.csv` and keeps them in order. `VariantNumber` in a mission part indexes that list. The loadout rows name `compbas.csv` rows, so the weapons come from whichever `compbas.csv` is mounted.
- **Chassis import.** `mclib/mech3d_type.cpp` sees `[Import] Source` and loads `data/tgl/<Source>.glb`; `FileName1 = "howto_box_lod1"` loads `data/tgl/howto_box_lod1.glb` as the next LOD, and an optional `ShadowName` names a glb shadow shape. `mclib/assimp_importer.cpp` turns empty glb nodes with the glTF extra `{"mc2_helper": true}` into helper nodes (joints, weapon sockets), so the host's clips find the names they drive.
- **Object number.** At start-up `code/package_chassis_registry.cpp` sorts the package chassis by `ChassisId`, numbers them after the stock objects, and prints one line each. Other mods that add chassis shift the numbers.

## Check it worked

- **Variant**: with `set MC2_DEV=1` and `set MC2_LOG_FILE_RESOLVE=1`, the run of the example mission prints `[mod-hit] [howto-werewolf] data/objects/werewolf.csv -> ...` and the test harness report says `Content errors: howto_01=0`.
- **Chassis**: `stderr.log` prints `[PACKAGE_CHASSIS] registered howto:boxwalker stem=howto_boxwalker objType=1188 ...` and the Box Walker stands and walks in the mission, as in the picture above.
- **Own clip**: `stderr.log` has no `[MODCLIP]` line.

## Best practices

**Do**
- Append variant blocks; keep 97 rows per block and the name on row 23 + 97n.
- Build the weapons first, and list their mod in `dependencies`.
- Read the chassis's object number from the `[PACKAGE_CHASSIS]` line before you write a mission for it.
- Keep a new mesh's node names identical to the host's (`py -3 tools/mech_import/tgl_nodes.py work/data/tgl/werewolf.tgl` lists them).
- Credit the model's author: a `[ModelCredit]` block with `st Author = "..."` and `st Source = "..."` in the mech's `.ini` makes the mech lab show `Model by: <author> (<source>)` at the top of the preview; with either field empty no label shows. `make_chassis_mod.py --credit "Author|Source"` writes it; `docs/howto/examples/add-a-mech/credit/make_credit_mod.py` adds it to a stock mech as a small override mod.

**Don't**
- Insert a variant in the middle: every mission that names a later variant then gets the wrong mech.
- Use a `compbas.csv` row that is `undefined` in the mounted table: the slot loads empty.
- Base an example on an add-on mech such as the Jenner: its mesh is not in the stock game and the mission loads with content errors (`data/tgl/jenner.ase` missing).

**Debugging**
- No change after editing a mod: start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1`.
- A stock Werewolf where the Box Walker should be: the mission's `ObjectNumber` is not the `objType` in your log.
- `lint_rig.py` errors: compare against the host's node list from `tgl_nodes.py`.

## Limits

- A mission names a package chassis by its runtime object number, not by `ChassisId`.
- A new skeleton needs its own frame-indexed `Gestures` block in the `.ini`; `gltf_to_agl.py` makes the clips, the `.ini` block is hand work.
- Paint schemes and decals are not covered.
- `docs/howto/examples/add-a-mech/mesh/` holds an older, unrigged box mech (`generate_box_mech_glb.py` and its output `howto_box.glb`, 144 vertices). This page does not use it; it shows a mesh without a skeleton.

## Verification

- Part 1 ran on a 0.1.2-era test install: the example mission loads with 0 content errors, `werewolf.csv` comes from the mod, and the picture above is that run.
- Part 2 ran in game on a build that draws `baseColorFactor`: `[PACKAGE_CHASSIS] registered howto:boxwalker`, 0 content errors, and the Box Walker walks (picture above). `scripts/tests/test_mod_chassis.py` (source repository) tests the scripts offline.
- The mech lab and a stock mission were run with Part 2's mod (2026-12-11, build b44d6be181; repeated 2026-12-14 on 45f749f41a with the same result; in that lab picture the chassis dropdown shows the host's chassis name and the 3D viewport is blank, so it proves the variant label, not the model): the log shows one `[PACKAGE_CHASSIS] registered howto:boxwalker stem=howto_boxwalker objType=1188`, the bay lists "Box Walker Prime", an auto-purchase buys and deploys it (`pilot=1 deployed=slot1`), and the mech lab opens on it with no "undefined" label. Launching stock mission `mc2_03` from that bay spawns it (`[SPAWN_COST v1] obj=1188`, printed with `MC2_DIAG_TAGS=SUPPORT_PRELOAD_LATE`) and the mission loads without a crash. A mission file that names it still needs its `ObjectNumber` (see Limits). To repeat: set `MECH_PREVIEW_CHASSIS=howto_boxwalker` and `MC2_MOD_DEPS=howto-chassis`, then run `run_visual_capture.py --screen loadout@30` (source repository) (lab) or `run_smoke.py --via-menu --via-bay mc2_03` (source repository) (mission).
- Part 3: `WalkClip` binds the clip by name from `data/tgl/` (the earlier `anims.json` route did not show the clip playing; read in code, its `.agl` is looked up under `data/tgl/`, not beside the manifest). Unit-tested offline (`scripts/tests/test_mod_chassis.py`, `tests/unit/test_mod_clip_fields.cpp`); on-screen walk captured 2026-12-17 on build 668dd88ddb: in the howto mission the Box Walker, ordered to walk (`order move x y walk`; a run order plays the host's Run clip, which `WalkClip` does not bind), shows a visibly different gait with `--own-walk` than without (arm held out, different leg phase, 12 and 25 degrees and pulled back), with 0 `[MODCLIP]` lines, `[PACKAGE_CHASSIS] registered howto:boxwalker` and `[mod-hit] data/tgl/howto_walk.agl` in the log. The mech lab shows the Model credit strip at the top of the preview (a mod ships the `[ModelCredit]` block, see `make_chassis_mod.py --credit`); wait about 300 frames before a lab capture, the 30-frame default is too early for the preview to load.
- All the scripts on this page were re-run on 2026-12-08 against the released `stock.mc2pak` and print what is quoted here.
- The `mc2.exe -mission` start is read from the code (`code/mechcmd2_cmdline.cpp`); the recorded runs used the test harness.

## Related

- [add-a-weapon.md](add-a-weapon.md): the weapons the variant carries.
- [add-a-mission.md](add-a-mission.md): the mission that fields the variant.
- [add-a-pilot.md](add-a-pilot.md), [add-an-effect.md](add-an-effect.md), [package-a-mod.md](package-a-mod.md).
- [editors/mech-import.md](editors/mech-import.md): the mech import tools.

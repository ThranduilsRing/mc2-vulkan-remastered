<!-- doc-status: current | reviewed:2026-12-08 -->
# Add a mission

This sample makes a new mission, "Howto Ridge", as an edited copy of the stock first mission `mc2_01`. It gets a new name, a 15 minute time limit and its own script, and its first player mech becomes the "Werewolf Burst" variant from [add-a-mech.md](add-a-mech.md). Copying a stock mission is the quickest way to a playable mission: the map, the unit layout and the objectives come with it, and you change only what you need.

![The Howto Ridge mission; the first player mech is the Werewolf Burst variant](images/add-a-mission-howto-ridge.jpg)

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2 Vulkan Remaster 0.1.3 (the 0.1.2 base zips plus the 0.1.3 update) |
| Python | 3.14 or newer (`py -3 --version`). Older Python cannot open the game's `.mc2pak` packs |
| Scripts | `docs/howto/examples/add-a-mission/extract_stock.py` and `make_mission_mod.py`, in the `modkit` folder |
| Mods | `howto-weapons` from [add-a-weapon.md](add-a-weapon.md) and `howto-werewolf` from [add-a-mech.md](add-a-mech.md), in the game's `mods` folder; the mission depends on them |
| Where to run | A Command Prompt in the `modkit` folder. `..` is then the game folder |

## Concepts

- **The stem.** Every file of a mission is found by the mission's name, its stem (`howto_01` here):

  | File | What it is |
  |---|---|
  | `data/missions/<stem>.fit` | Mission settings (FIT text): display name, time limit, script name, every placed unit with its chassis file, variant and pilot |
  | `data/missions/<stem>.pak` | Terrain and object placement |
  | `data/missions/<stem>.abl` | The mission script (objectives, triggers) in the game's ABL language; its first `module <stem> :` line must match the stem |
  | `data/textures/<stem>.lst`, `data/textures/<stem>.burnin.tga.ktx2` | Terrain texture list and baked ground colour |
  | `data/missions/<purchase>.fit` | The purchase list: which components, mechs and pilots a campaign offers before the mission |

- **Campaign mod.** A mod with `"type": "campaign"` brings missions and a campaign file ([add-a-campaign.md](add-a-campaign.md)). Its `dependencies` mount the mods it needs.

## Walkthrough

### 1. Extract the stock mission

```
py -3 docs/howto/examples/add-a-mission/extract_stock.py .. work data/missions/mc2_01.fit data/missions/mc2_01.abl data/missions/mc2_01.pak data/missions/purchase01.fit data/textures/mc2_01.lst data/textures/mc2_01.burnin.tga.ktx2
```

It prints one `extracted ...` line per file.

### 2. Build the mod

`make_mission_mod.py` makes four edits to the `.fit`. From the script:

```python
    sub('st MissionName = "mc2_01"\r\nb MissionNameUseResourceString = TRUE',
        'st MissionName = "Howto Ridge"\r\nb MissionNameUseResourceString = FALSE')
    sub("f TimeLimit = -1.000000", "f TimeLimit = 900.000000")
    sub('st ScenarioScript = "mc2_01"', f'st ScenarioScript = "{STEM}"')
    # First player mech (Part1) is a Werewolf: ask for variant number 1, the new one.
    sub('st CSVFile = "Werewolf"\r\nul VariantNumber = 0', 'st CSVFile = "Werewolf"\r\nul VariantNumber = 1')
```

`MissionNameUseResourceString = FALSE` makes the game show your text instead of a string-table name. The script then renames the `module` line of the `.abl`, copies the `.pak` and the two texture files under the new stem, and writes a purchase list `howto_purchase.fit` that adds the three new weapons:

```
l Component12 = 120		//LRM5 Rack
l Component13 = 66		//Burst Laser
l Component14 = 67		//LRM10 Rack
l Component15 = 68		//LRM10 Rack Ammo
```

Run it:

```
py -3 docs/howto/examples/add-a-mission/make_mission_mod.py work ..\mods\howto-campaign
```

It prints `wrote ..\mods\howto-campaign`.

### 3. The finished mod

```
mods/howto-campaign/
  mod.json                          "type": "campaign", "dependencies": ["howto-weapons", "howto-werewolf"]
  data/missions/howto_01.fit, .abl, .pak
  data/missions/howto_purchase.fit
  data/textures/howto_01.lst, howto_01.burnin.tga.ktx2
  data/campaign/howto.fit           the one-mission campaign, see add-a-campaign.md
```

`howto-weapons`, `howto-werewolf` and `howto-campaign` must all sit in the game's `mods` folder.

### 4. Play it

From the game folder, start the mission directly:

```
set MC2_DEV=1
set MC2_LOG_FILE_RESOLVE=1
set MC2_ACTIVE_MOD=howto-campaign
mc2.exe -mission howto_01 >stderr.log 2>&1
```

Or start it from the menu through its campaign ([add-a-campaign.md](add-a-campaign.md)). In a source checkout, the test harness runs it for 20 seconds and writes a report:

```
set MC2_ACTIVE_MOD=howto-campaign
py -3 scripts/run_smoke.py --exe <game>/mc2.exe --mission howto_01 --allow-any-mission --duration 20
```

## How it works

The game asks for `data/missions/howto_01.fit`; the active mod has it, so the mod's copy is used. The `.fit` names `ScenarioScript = "howto_01"`, so the game loads `howto_01.abl`, and the stem finds the `.pak` and the textures. Part 1's `CSVFile = "Werewolf"` with `VariantNumber = 1` loads the second block of `werewolf.csv`, which comes from `howto-werewolf`, and its weapons resolve against the `compbas.csv` of `howto-weapons`. Both are mounted because the campaign mod lists them under `dependencies`.

## Check it worked

- The harness report says `Content errors: howto_01=0`.
- `stderr.log` has `[mod-hit]` lines for `data/missions/howto_01.fit`, `.pak`, `.abl` and the textures from `howto-campaign`, and for `data/objects/compbas.csv` and `data/objects/werewolf.csv` from the other two mods.
- In the mission, the first player mech is the Werewolf Burst (picture above).

## Best practices

**Do**
- Rename every piece together: `.fit`, `.pak`, `.abl` (and its `module` line), and the textures. The pieces are matched by stem.
- Keep the stock `\r\n` line ends when you edit by hand.
- Point a unit only at variant numbers that exist (counted from 0 in the order of the chassis file).

**Don't**
- Base a mission on an add-on mech such as the Jenner: its mesh is not in the stock game and the mission loads with content errors.
- Run a harness mission with non-default game rules without `--allow-nondefault-rules` ([change-game-rules.md](change-game-rules.md)).

**Debugging**
- No change after editing the mod: start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1`.
- A content error in the report names the piece the game could not find; check its stem.

## Limits

- The map, unit layout and objectives are those of the mission you copy. A new map or layout needs the Mission Editor ([editors/mission-editor.md](editors/mission-editor.md)); changing the script needs ABL, which this page does not teach.
- The example campaign file switches the logistics screens off ([add-a-campaign.md](add-a-campaign.md)), so its purchase list is not shown when you play it that way. The purchase list matters when the mission is part of a campaign that plays the purchase screen.

## Verification

- Run through the test harness on a 0.1.2-era test install: the mission loads and runs for 20 seconds with `Content errors: howto_01=0`; the picture above is that run. It was not played to the end by hand.
- The scripts were re-run on 2026-12-08 against the released `stock.mc2pak` and produce the files listed in step 3.
- The `mc2.exe -mission` start is read from the code (`code/mechcmd2_cmdline.cpp`), not run for this page.

## Related

- [add-a-mech.md](add-a-mech.md): the Werewolf Burst variant.
- [add-a-weapon.md](add-a-weapon.md): the weapons on the purchase list.
- [add-a-campaign.md](add-a-campaign.md): put the mission in a campaign.
- [add-a-pilot.md](add-a-pilot.md): offer a new pilot in the purchase list.
- [change-game-rules.md](change-game-rules.md), [editors/mission-editor.md](editors/mission-editor.md).

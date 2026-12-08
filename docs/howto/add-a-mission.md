<!-- doc-status: current | howto-b 2026-12-07 -->
# How do I add a mission?

Goal: make a new mission, "Howto Ridge", as a renamed copy of the stock first mission with a different name, a 15 minute time limit, its own script and a new Werewolf variant as the first player mech, and play it.

Related pages: [add-a-mech.md](add-a-mech.md) (the variant), [add-a-weapon.md](add-a-weapon.md), [add-a-campaign.md](add-a-campaign.md) (put it in a campaign), [change-game-rules.md](change-game-rules.md), [add-a-pilot.md](add-a-pilot.md).

## You need

- The released game and Python 3.14 or newer (`py -3`).
- `docs/howto/examples/add-a-mission/extract_stock.py` and `make_mission_mod.py` from this repository.
- The two example mods from [add-a-weapon.md](add-a-weapon.md) and [add-a-mech.md](add-a-mech.md) (`howto-weapons` and `howto-werewolf`); the mission depends on them.
- You can not build a new terrain with these tools. The example reuses the stock map. A new map needs the mission editor (see `editors/mission-editor.md`).

## How a mission is made of files

Files are found by mission name (the "stem"), `howto_01` here:

| File | What it is |
|---|---|
| `data/missions/<stem>.fit` | Mission settings (FIT text): display name, time limit, script name, every placed unit with its chassis file, variant number and pilot |
| `data/missions/<stem>.pak` | Terrain, object placement and the like, as a packet file |
| `data/missions/<stem>.abl` | The mission script (objectives, triggers, reinforcements), a text file in the game's ABL language; its first line `module <stem> :` must match the name |
| `data/textures/<stem>.lst` and `<stem>.burnin.tga.ktx2` | Terrain texture list and baked ground colour |
| `data/missions/<purchase>.fit` | The purchase list: which components can be bought before the mission |

## Worked example

1. Extract the stock mission files, mission `mc2_01`, from your install (`<game>`):
   ```
   py -3 docs/howto/examples/add-a-mission/extract_stock.py <game> work data/missions/mc2_01.fit data/missions/mc2_01.abl data/missions/mc2_01.pak data/missions/purchase01.fit data/textures/mc2_01.lst data/textures/mc2_01.burnin.tga.ktx2
   ```
2. Build the mod. Four things happen: the `.fit` gets a new name (`st MissionName = "Howto Ridge"`, and the "use resource string" flag becomes FALSE so your text is shown), `f TimeLimit = 900.000000`, `st ScenarioScript = "howto_01"`, and the first Werewolf is switched to `ul VariantNumber = 1`. The script's module line is renamed; the `.pak` and textures are copied under the new name; the purchase list gets components 66, 67 and 68 (the weapons from [add-a-weapon.md](add-a-weapon.md)):
   ```
   py -3 docs/howto/examples/add-a-mission/make_mission_mod.py work <game>/mods/howto-campaign
   ```
3. The mod's `mod.json` has `"type": "campaign"` and depends on `howto-weapons` and `howto-werewolf`. All three folders must sit in `<game>/mods/`.
4. Play it. The simplest check is the test harness from a source checkout:
   ```
   set MC2_ACTIVE_MOD=howto-campaign
   py -3 scripts/run_smoke.py --exe <game>/mc2.exe --mission howto_01 --allow-any-mission --duration 20
   ```
   Without a source checkout, set `MC2_ACTIVE_MOD=howto-campaign` and start the game, or pick the campaign (see [add-a-campaign.md](add-a-campaign.md) for how far that got).

## Check it worked

The report of the run says `Content errors: howto_01=0`. The log shows `[mod-hit]` lines for `data/missions/howto_01.fit`, `.pak`, `.abl` and the textures from `mods/howto-campaign`, and `compbas.csv` and `werewolf.csv` from the other two mods. The screenshot is a low camera on the new Werewolf variant in the mission map.

![The Werewolf variant in the Howto Ridge mission](images/add-a-mission-howto-ridge.jpg)

## Common mistakes

- Renaming the `.fit` but not the `.pak`, textures or script. The pieces are matched by stem. A missing piece shows up as a content error in the run report.
- The script's first line `module <stem> :` not matching the file name.
- Editing `\r\n` files with a tool that turns them into `\n`. Keep the stock line ends.
- Pointing a unit at a variant number that does not exist (variants are numbered from 0 in the order of the chassis file).
- Changing the mod, then not seeing the change: set `MC2_REBUILD_MOD_CACHE=1` once.
- Starting the mission through a harness that runs non-default game rules without `--allow-nondefault-rules`. See [change-game-rules.md](change-game-rules.md).
- Basing the example on a mech that only exists in an add-on (for example the Jenner). It has no mesh in the stock game and the mission loads with content errors. The page uses the Werewolf for that reason.

## Limits

- The map, unit placement and objectives are those of the mission you copy. A new map, new objectives or a new unit layout need the mission editor; changing the script by hand needs knowledge of ABL, which this page does not teach.
- I played the mission through the test harness (it loads and runs 20 seconds with no content errors). I did not play it to the end by hand.
- A mission needs a campaign or a solo-start path to be reachable from the menus. See [add-a-campaign.md](add-a-campaign.md).

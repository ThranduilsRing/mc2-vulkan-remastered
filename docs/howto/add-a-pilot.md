<!-- doc-status: current | reviewed:2026-12-08 -->
# Add a pilot

This sample adds a new MechWarrior, "Ridge" (callsign RIDGE, piloting 70, gunnery 75), to the game's pilot roster. A pilot is one FIT text file plus one line in the roster list, so the mod copies a stock pilot, changes her name and skills, and appends her to the list. Being on the roster does not yet put her in your lance: a mission's purchase file decides which pilots a campaign offers, and the page shows that step too.

TODO(screenshot): the pilot selection screen of a campaign mission listing RIDGE. No capture exists yet.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2 Vulkan Remaster 0.1.3 (the 0.1.2 base zips plus the 0.1.3 update) |
| Python | 3.14 or newer (`py -3 --version`). Older Python cannot open the game's `.mc2pak` packs |
| Scripts | `docs/howto/examples/add-a-mission/extract_stock.py` and `docs/howto/examples/add-a-pilot/make_pilot_mod.py`, in the `modkit` folder |
| Where to run | A Command Prompt in the `modkit` folder. `..` is then the game folder |

## Concepts

- **The roster.** `data/objects/pilots.csv` lists one pilot file name per line, with no header. The stock list has 26 `pmw*` pilots (the campaign's MechWarriors) and 26 `pmp_*` pilots (the pre-made players of the original scenarios).
- **The pilot file.** Each name has a file of the same name, `data/missions/warriors/<name>.fit`. `[General]` holds `Name`, `Callsign`, `ID`, `DescIndex`, `PictureIndex` (portrait), `pilotAudio` (voice set) and `pilotVideo`; `[Skills]` holds `Piloting`, `Sensors` and `Gunnery`.
- **Display name.** A `DescIndex` above 0 takes the name from the game's string table. With `DescIndex = 0` the game shows `Name` from the file, which is what a mod without its own strings wants.
- **Availability.** In a campaign, a pilot on the roster becomes selectable when the mission's purchase file names it in its `[Pilots]` block.

## Walkthrough

### 1. Extract the stock files

```
py -3 docs/howto/examples/add-a-mission/extract_stock.py .. work data/missions/warriors/pmwflash.fit data/objects/pilots.csv
```

### 2. Build the mod

`make_pilot_mod.py` copies the stock pilot Flash and changes six values. From the script:

```python
    for pattern, repl in (
        (r'(st Name =\s+)"Flash"', r'\1"Ridge"'),
        (r'(st Callsign =\s+)"FLASH"', r'\1"RIDGE"'),
        (r"(ul ID =\s+)80", r"\g<1>200"),
        (r"(l DescIndex =\s+)42005", r"\g<1>0"),   # 0 = use the Name above, not a string-table entry
        (r"(c Piloting =\s+)54", r"\g<1>70"),
        (r"(c Gunnery =\s+)45", r"\g<1>75"),
    ):
```

Run it:

```
py -3 docs/howto/examples/add-a-pilot/make_pilot_mod.py work ..\mods\howto-pilot
```

It prints `wrote ..\mods\howto-pilot`. The new `pmwhowto.fit` starts like this:

```
[General]
st Brain = "pbrain"
st Name =                                                  "Ridge"
l Rank =                                                    0
st Callsign =                                              "RIDGE"
ul ID =                                                     200
l NameIndex =                                               29
l DescIndex =                                               0
...
st pilotAudio =                                            "pilotg"
st pilotVideo =                                            "PILOT29"
l PictureIndex = 6
```

### 3. The finished mod

```
mods/howto-pilot/
  mod.json                               "id": "howto-pilot", "type": "assets"
  data/objects/pilots.csv                the stock roster plus a last line, pmwhowto
  data/missions/warriors/pmwhowto.fit    the pilot
```

### 4. Offer her in a mission

The stock campaign's purchase files list only stock pilots, so on its own the mod adds Ridge to the roster but never to your lance. To offer her, a campaign mod lists her in a mission's purchase file. The stock `data/missions/purchase01.fit` ends with:

```
[Pilots]

st Pilot0 = "PMWChopper"
st Pilot1 = "PMWCreep"
...
st Pilot14 = "PMWMeat"

FITend
```

Add `st Pilot15 = "pmwhowto"` before `FITend` in your own campaign's purchase file (for example `howto_purchase.fit` from [add-a-mission.md](add-a-mission.md)), and add `howto-pilot` to that campaign mod's `dependencies`. The name match ignores case.

## How it works

At start-up, and again when the active mod changes, `code/logisticsdata_init.cpp` reads `pilots.csv` line by line and opens each pilot file from `data/missions/warriors/`. A line whose file cannot be opened is skipped and counted. It then prints one line:

```
[PILOTS] loaded=53 skipped=1 roster=data/objects/pilots.csv
```

`code/logisticsdata_availability.cpp` marks a pilot available when the current purchase file names it under `[Pilots]`. A mission started without the pilot screen uses the pilot its `.fit` names in each `[WarriorN]` block (`st Profile = "pmwflash"`).

## Check it worked

From the game folder:

```
set MC2_ACTIVE_MOD=howto-pilot
mc2.exe >stderr.log 2>&1
```

`stderr.log` shows `[PILOTS] loaded=53 skipped=1 roster=data/objects/pilots.csv`. The stock game prints `loaded=52 skipped=1` (the skipped line is the empty last line of the file). The 53rd pilot is Ridge.

## Best practices

**Do**
- Put the pilot file in `data/missions/warriors/`.
- Keep `ID` unique and the skills between 0 and 100 (they are single bytes).
- Set `DescIndex` to 0 unless you ship your own string.

**Don't**
- Glue the new name to the last stock name: the roster must end with a line break before you append. The script adds it.
- Reuse a stock pilot's `ID`: mission scripts that name a pilot by ID can break.

**Debugging**
- `loaded=52 skipped=2` and `Couldn't open file pmwhowto`: the pilot file is not in `data/missions/warriors/` (a first attempt put it in `data/missions/profiles/`).
- Ridge is on the roster but never offered: no purchase file names her (step 4).

## Limits

- A new portrait is not covered. Portraits are an indexed set (`PictureIndex`), plus a name-to-image map for the pilot icons in `data/art/pilots/manifest.json`; adding to either was not tested.
- A new voice needs new audio, and streamed voice and music do not go through the mod system in this version ([add-a-sound.md](add-a-sound.md)). Use an existing `pilotAudio` set such as `pilotg`.
- The stock campaign has no pilot-hire list (only campaigns with the MCO economy have one).

## Verification

- The `[PILOTS] loaded=53 skipped=1` line was seen with the mod active on a 0.1.2-era test install. The scripts were re-run on 2026-12-08 against the released `stock.mc2pak` and produce the files listed in step 3.
- Not run: step 4 (the purchase file entry), the pilot screen, the portrait for `PictureIndex` 6 (it is Flash's), and Ridge flying a mission. Step 4 and "How it works" are read from the code.

## Related

- [add-a-mission.md](add-a-mission.md): the purchase file of a new mission.
- [add-a-campaign.md](add-a-campaign.md): a campaign that can offer her.
- [add-a-mech.md](add-a-mech.md), [add-a-sound.md](add-a-sound.md), [package-a-mod.md](package-a-mod.md).

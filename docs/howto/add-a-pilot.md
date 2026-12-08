<!-- doc-status: current | howto-b 2026-12-07 -->
# How do I add a pilot?

Goal: add a new MechWarrior, "Ridge" (callsign RIDGE, piloting 70, gunnery 75), to the roster of pilots you can hire.

Related pages: [add-a-mech.md](add-a-mech.md), [add-a-mission.md](add-a-mission.md), [add-a-campaign.md](add-a-campaign.md), [add-a-sound.md](add-a-sound.md).

## You need

- The released game and Python 3.14 or newer (`py -3`) to read the stock pack `paks/stock.mc2pak`.
- `docs/howto/examples/add-a-mission/extract_stock.py` and `docs/howto/examples/add-a-pilot/make_pilot_mod.py` from this repository.

## How a pilot is defined

- The roster is `data/objects/pilots.csv`: one pilot file name per line, no header. Lines starting with `pmw` are the pilots on offer in the campaign; the file also lists `pmp_*` pilots (the pre-made players of the original scenarios).
- Each name has a pilot file of the same name, `data/missions/warriors/<name>.fit`, in the game's FIT text format. The block `[General]` holds `Name`, `Callsign`, `ID`, `PictureIndex` (which portrait), `pilotAudio` (which voice set, for example `pilotg`) and `pilotVideo` (the video clip name); `[Skills]` holds `Piloting`, `Sensors`, `Gunnery` (0-100); `[SpecialtySkills]` holds 0/1 flags; `[Awards]`, `[Affinities]` and `[Status]` are the career record.
- `DescIndex` is a number in the game's string table. Stock pilots use it for the display name. Set it to `0` and the game shows the `Name` text from the file instead, which is what a mod without its own string table wants.
- The portrait comes from `PictureIndex` (an index into the pilot portrait set) and the voice from `pilotAudio` (existing voice sets only; see Limits).

The game reads the roster at start-up and again whenever the active mod changes. It logs `[PILOTS] loaded=N skipped=M`: a roster line whose pilot file cannot be opened is skipped and counted.

## Worked example

1. Extract the two stock files you need:
   ```
   py -3 docs/howto/examples/add-a-mission/extract_stock.py <game> work data/missions/warriors/pmwflash.fit data/objects/pilots.csv
   ```
2. Build the mod. It copies the stock pilot Flash, renames her Ridge with callsign RIDGE, gives her ID 200 and skills 70/75, and appends `pmwhowto` to the roster:
   ```
   py -3 docs/howto/examples/add-a-pilot/make_pilot_mod.py work <game>/mods/howto-pilot
   ```
3. The mod folder now holds `mod.json`, `data/objects/pilots.csv` (stock list plus the last line `pmwhowto`) and `data/missions/warriors/pmwhowto.fit`.
4. Start the game with `MC2_ACTIVE_MOD=howto-pilot` (or choose the mod in the picker) and read the log (`--keep-logs` with the test harness, or the console).

## Check it worked

The log of the run shows the roster read from the mod:

```
[PILOTS] loaded=53 skipped=1 roster=data/objects/pilots.csv
```

The stock game prints `loaded=52 skipped=1`. The 53rd pilot is Ridge. While building this page the first attempt put the file under `data/missions/profiles/` and the game ended with `Couldn't open file pmwhowto` and `loaded=52 skipped=2`: the pilot file must be in `data/missions/warriors/`.

No screenshot of the hiring screen was captured for this page (the test harness starts a mission directly and never opens it). The picture is the mission page's screenshot in [add-a-mission.md](add-a-mission.md); to see Ridge yourself, start a New Campaign and open the hiring screen.

## Common mistakes

- Pilot file in the wrong folder (`profiles/` instead of `warriors/`): the roster line is skipped.
- Forgetting the trailing line break before appending to `pilots.csv`, which glues the new name to the last stock name. The script adds it.
- Using `ul ID` of an existing pilot. Keep IDs unique.
- Leaving `DescIndex` at a stock number: the display name then comes from the stock string table and not from your `Name`.
- Piloting and gunnery are single bytes. Keep them 0-100.

## Limits

- Not verified by me: the hiring screen itself, the portrait for `PictureIndex` 6 (it is Flash's), and the new pilot flying a mission.
- A new portrait image is not covered here. Portraits are an indexed set (`PictureIndex`), plus a name-to-image map for the pilot icons in `data/art/pilots/manifest.json`. I did not test adding to either.
- A new voice needs new audio, and streamed voice and music audio does not go through the mod system in this version. See [add-a-sound.md](add-a-sound.md). Use an existing `pilotAudio` set.
- Mission scripts that name a pilot by ID can break if two pilots share it.

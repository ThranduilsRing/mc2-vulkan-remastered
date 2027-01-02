<!-- doc-status: current | reviewed:2026-12-23 -->
# Import your own mechs

This page turns the mechs of a game you own, BattleTech (2018) or MechWarrior 5: Mercenaries, into mech packs for your own MechCommander 2. The tool reads the models, textures and animations from your installed copy of that game and writes one pack per game into your game folder's `mods`: `bt2018_mechs` and `mw5_mechs`. Nothing of either game ships with MechCommander 2: only the tool and our own tables do. The packs you build are for your own use; do not share them.

TODO(screenshot): an imported mech standing in a mission. The pictures of the test run stay on the test PC: they show the other game's model, which this page may not carry.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2 Vulkan Remaster with its `modkit` folder, installed in a folder you can write to |
| A game to import from | BattleTech (2018) from Steam or GOG, or MechWarrior 5: Mercenaries from Steam or Epic, installed on this PC |
| Python | 3.14 or newer (`py -3 --version`), with NumPy, SciPy, Pillow and pygltflib |
| For BattleTech | UnityPy, the version pinned in `tools/bt2018_import/requirements.txt` |
| For both games | KTX-Software 4.4 or newer (`ktx`), to pack the textures |
| For MechWarrior 5 | the .NET 8 SDK and UE Viewer (`umodel_64.exe`) |
| Where to run | A Command Prompt in the `modkit` folder. `..` is then the game folder |

You do not have to work this list out yourself: step 1 checks every piece and prints the command or page for each one that is missing.

## Concepts

- **Your files, your install.** The tool only reads the other game's folder and never writes there. It writes the packs into `..\mods` and its work files into your temporary folder, never into `modkit`.
- **One pack per game.** All BattleTech mechs go into `mods\bt2018_mechs`, all MechWarrior 5 mechs into `mods\mw5_mechs`. A later run adds mechs to the pack and keeps the ones already there. For MechWarrior 5 a second import only builds what changed; `--rebuild` builds everything. A file of that pack that you changed or added yourself, or that an older version of this tool wrote, is copied to `mods\_set_aside\mw5_mechs` before an import replaces it, and the run says so at its end.
- **Import only what you own.** Whether you own an add-on of the other game (a DLC) cannot be read from its files. A mech whose files are not in your copy is not an error: the run prints one line, for example `left out: needs the DLC Rise of Rasalhague`, and goes on with the rest. BattleTech mechs that only a DLC carries say `left out: needs Flashpoint / Urban Warfare / Heavy Metal`. The run still ends well when only such mechs are missing. The last line of a MechWarrior 5 run names the chassis of your game that this kit has no recipe for yet.
- **MechWarrior 5 is Windows only.** Its reader and UE Viewer are Windows programs. On Linux, Steam Deck and Mac the run says `MechWarrior 5: Windows only`; BattleTech works there.
- **Colours of MechWarrior 5 mechs.** By default every mech wears the camouflage palette. `--paint mw5` (in the window: **MW5 colours**) gives each chassis its own default colours: `py -3 tools/import_mechs.py --install .. --only atlas --paint mw5`.
- **Add-on packs.** A pack adds new mechs; it changes no stock mech. You switch it on as an add-on when you start a campaign ([package-a-mod.md](package-a-mod.md)).
- **Personal use.** Every pack says "(personal use)" in its name and "Personal use, do not share." in its description. The tool adds that note if a pack lacks it.

## Walkthrough

### 1. Check what is installed

```
py -3 tools/import_mechs.py --install .. --check
```

The tool looks for your games in Steam and Epic and in the usual game folders on every drive, then lists every piece it needs. It changes nothing. On a PC with only BattleTech and no extras, it prints this (the Python path is your own):

```
GAMES
  found    BattleTech     ...\BATTLETECH
  missing  MechWarrior 5  not found: pass --mw5 <game folder>
TOOLS
  found    Python 3.14 or newer       for BattleTech and MechWarrior 5
  MISSING  Python package numpy       for BattleTech and MechWarrior 5
           Install Python dependency: ...\python.exe -m pip install numpy
  MISSING  Python package scipy       for BattleTech and MechWarrior 5
           Install Python dependency: ...\python.exe -m pip install scipy
  MISSING  Python package Pillow      for BattleTech and MechWarrior 5
           Install Python dependency: ...\python.exe -m pip install Pillow
  MISSING  Python package pygltflib   for BattleTech and MechWarrior 5
           Install Python dependency: ...\python.exe -m pip install pygltflib
  MISSING  Python package UnityPy 1.25.4 for BattleTech
           Install bundle reader: ...\python.exe -m pip install -r ...\modkit\tools\bt2018_import\requirements.txt
  MISSING  KTX-Software 4.4+ (ktx)    for BattleTech and MechWarrior 5
           Install KTX-Software 4.4.2 from https://github.com/KhronosGroup/KTX-Software/releases/tag/v4.4.2 ; put ktx on PATH or set KTX to ktx.exe
  MISSING  UE Viewer (umodel_64)      for MechWarrior 5
           Attachments still need UE Viewer (MIT): https://www.gildor.org/en/projects/umodel ; set UMODEL to umodel_64.exe (not bundled)
  MISSING  .NET 8 SDK (dotnet)        for MechWarrior 5
           Install .NET 8 SDK: https://dotnet.microsoft.com/download/dotnet/8.0 ; restart the terminal
Not ready: install what is MISSING for your game, then run --check again
```

Install what the list calls `MISSING` for your game, then run `--check` again until it prints `Ready`. A piece needed only by the game you do not have does not stop you. If your game is installed somewhere the tool does not look, name the folder yourself, for example `--bt "D:\My Games\BATTLETECH"` or `--mw5 "D:\Epic\MW5Mercs"`. A folder you name turns the search off, so name both games if you have both.

### 2. Build one mech first

A first run with one mech is quicker and shows that every tool works:

```
py -3 tools/import_mechs.py --install .. --only atlas
```

It prints the game and folder it uses, then one line per mech:

```
Work/logs: ...\Temp\mc2-import-mechs-ux4555gu
Detected: BattleTech = ...\BATTLETECH
RESULT  GAME           MECH           DETAIL
PASS    BattleTech     atlas          log: ...\Temp\mc2-import-mechs-ux4555gu\bt\build\build.log
Turn the packs on in the game: New Campaign > Game Rules > MODS. They are for your own use: do not share them.
```

`--only` takes mech names separated by commas, for example `--only atlas,hunchback`. A name the tool does not know is refused before anything is built. A mech of a game the tool did not find gets a `FAIL` line that names the folder to pass.

### 3. Build the rest

Without `--only` the tool builds every mech it knows for each game it found. One mech that fails gets its own `FAIL` line; the others are still built.

```
py -3 tools/import_mechs.py --install ..
```

### 4. Switch the pack on

Start `mc2.exe`, choose **New Campaign**, pick a campaign, switch **BattleTech 2018 Mechs (personal use)** or **MechWarrior 5 mechs (personal use)** **ON** in the **MODS** column of the **Game Rules** screen, and press **LAUNCH**. The pack's mechs can then be used in that campaign.

## How it works

For BattleTech the tool reads each mech's asset bundle from `BattleTech_Data/StreamingAssets/data/assetbundles` and converts it to a glTF model with its animations. For MechWarrior 5 it builds a small .NET reader once, then reads the mech from the game's `.pak` files, using UE Viewer for the attachments. Both then pack the textures with `ktx`, write the chassis tables and names in MechCommander 2's own formats from our tables (`tools/bt2018_mechs/data/`, `tools/mw5_mechs/recipes/`), check the pack, and swap it into `..\mods` in one step, so a failed build never leaves half a pack behind.

The game finds the pack's chassis at start-up. With `set MC2_LOG=1` the log shows the pack being mounted with the `[mod]` lines that [package-a-mod.md](package-a-mod.md) describes.

## Check it worked

- The last lines of the run say `PASS` for the mechs you asked for, and `..\mods\bt2018_mechs\mod.json` (or `mw5_mechs`) exists.
- In the game, with the pack switched on, the mech is offered in the mech lab.
- Every `FAIL` line names what went wrong and the log to read. The work folder printed at the start (`Work/logs:`) keeps every step's log.

## Best practices

**Do**

- Run `--check` first, and once more after you install anything.
- Start with `--only atlas`, then build the rest.
- Keep the other game installed and up to date: the tool reads from it each time.

**Don't**

- Don't share the packs, upload them or put them in a mod you give to others. They hold the other game's models and textures.
- Don't copy the packs into another player's install; they are built from your own copy.
- Don't put the tool or your temporary folder inside the other game's folder: the tool refuses to run that way.

**Debugging**

- `No games detected`: pass `--bt` or `--mw5` with your game folder.
- `must be separate` or `must be outside the tool folder`: the game folder, the MechCommander 2 folder and your temporary folder overlap. Install the games side by side.
- A `FAIL` line with `see <log>`: open that log; the last lines say which step stopped.

## Limits

- Only the mechs our tables describe can be built. A mech the tool does not list cannot be added from this folder.
- The packs are add-ons for new campaigns; they do not change a campaign already in progress.

## Verification

- Run on 2026-12-23 on an install shaped like the release (stock data only in `paks/stock.mc2pak`, no root `*.fst`), with the `modkit` folder staged exactly as the release packager stages it, from a Command Prompt in `modkit`, with a new Python 3.14 that had only the packages named in step 1.
- Step 1 on that Python, before anything was installed, printed every line above in one run. Paths are shortened with `...`; one line for a helper that exists only on the test PC (`psutil`) is left out.
- Step 2 with BattleTech built `atlas` in under three minutes and left the BattleTech folder and `modkit` unchanged. An Atlas built the same way by an earlier build of the tool (the pack differed only in its description text) stood in a stock mission with the pack on; the pack from this run was not loaded in a mission.
- Not run: MechWarrior 5 (installed on the test PC only on a drive this test may not touch), step 3 for every mech, and switching the pack on from the Game Rules screen (the test used `MC2_MOD_DEPS=bt2018_mechs`, which mounts the same add-on).

## Related

- [package-a-mod.md](package-a-mod.md): switching a mod on, load order, checking it loaded
- [add-a-mech.md](add-a-mech.md): new variants and chassis by hand

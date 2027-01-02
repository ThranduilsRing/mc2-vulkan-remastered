# MechCommander 2 — Remastered (Vulkan)

Release version: `project(mc2 VERSION ...)` in `CMakeLists.txt`; the release
tag must match it. The startup build fingerprint identifies the exact commit.

A modernized build of MechCommander 2: PBR terrain, real-time shadows,
tessellation, modern post-processing, an in-game campaign/mod picker, and a Mission
Editor. Original gameplay and missions are unchanged. Plays the stock campaign
plus bundled MC2X and MCO community campaigns. See the
[campaign inventory](docs/release-campaigns.md).

## Requirements

- Windows 10 or 11 (64-bit), or the experimental Linux or macOS package
- A GPU and current driver supporting Vulkan 1.2, descriptor indexing,
  timeline semaphores, buffer device address, dynamic rendering and
  synchronization2. Unsupported devices fail at startup; there is no GL fallback.
- The Microsoft Visual C++ runtime ships app-local with the engine; no
  redistributable install is needed. Install GPU drivers separately;
  vulkan-1.dll is not bundled.
- No Python needs to be installed on Windows: the package holds its own (`modkit\python`).

## Install

Finish your mission or save the campaign before you update: quick saves made in 0.1.4 may be refused.

Download all @BASE_COUNT@ base archives (required), the campaign archives if you want the community campaigns
(optional), and `SHA256SUMS.txt`. The base game needs about @BASE_FREE_GB@ GB free while unpacking
(@BASE_DOWNLOAD_GB@ GB of downloads and @BASE_INSTALLED_GB@ GB installed); with every archive, about @FREE_GB@ GB
(@DOWNLOAD_GB@ GB of downloads and @INSTALLED_GB@ GB installed).

@ZIP_LIST@

Verify every download against `SHA256SUMS.txt` (`Get-FileHash .\mc2-*.zip -Algorithm SHA256` in
PowerShell). Extract all of them, base game first, into one NEW, EMPTY folder; merge folders and allow
replacement when prompted. Never extract over an older install (0.1, a test build or a mod folder).

Install both campaign archives or neither; the second archive alone can list
campaigns whose required content is absent.

The game-data parts contain stock assets under the accompanying Microsoft
license terms (see EULA.txt), including non-commercial restrictions.

## Run

Run **`mc2.exe`**; it opens the main menu. **New Campaign** lists the stock
campaign and every installed community campaign. After you pick one, a page opens with
**VANILLA ONLY** switched on. To use an optional unit pack, switch VANILLA ONLY off and tick the
box of the pack. For other add-ons and for cheats press **ADVANCED**: its **MODS** column lists
the add-ons. **BACK** returns to the campaign list and **START** begins the campaign.
**Options** holds graphics, display and Remastered/Classic art.
Starting a campaign from another mod switches to it in the same session.

Remastered buildings are a separate download, not part of the standard package. Install the building kit
so that `mods/remastered-buildings/mod.json` exists, then switch on **Options > Graphics > Remastered
buildings** and restart the game. Without the kit the option has nothing to show. To try the kit for one
run only, start `mc2.exe --remastered-assets`.

The campaigns that ship with the game are already in place. Import uses the Python 3 CLI
shipped under `tools/`. On Windows it runs with the Python in the package. From the installed game
folder, import your MC2X or MCO source (the game also runs this on campaigns dropped into `mods/`):

```
modkit\python\python.exe tools\import_campaign.py "SOURCE" --deploy .
```

`tools/mc2_import/import_tool.py auto` imports the base game only and skips the MCO
mech roster. On Linux and macOS there is no packaged Python: use `python3` (3.14 or newer, with Pillow)
instead of `modkit\python\python.exe`. Ctrl+C cancels; check warnings/missing-file counts,
then open **New Campaign** again. Extract legacy installer EXEs into a separate
source folder first. The game migrates legacy launcher options into `options.cfg`
on startup and logs invalid/unknown entries with `MC2_LOG=1`.

### Import from another game (Mods window)

If you own MechCommander 1 (Gold) or MechWarrior 4: Mercenaries, open **Mods** in the main menu and
open **Import from another game**. Choose the old game's folder (for MechCommander 1 the one that holds
`MISSION.FST` and `DATA`), wait until the check under it says the folders are right, then press **IMPORT**.
It takes 20 to 60 minutes for campaigns; all mechs of MechWarrior 5 take one to several hours, and an import started again does not redo finished mechs. MechWarrior 5 needs KTX-Software 4.4 or newer, the .NET 8 SDK and UE Viewer installed first. It needs about 10 GB free (MechWarrior 4: 12 GB). Your copy is only read; what is
made is for you alone. MechCommander 1 also needs both campaign downloads and, once, the internet. Keep the
game open and do not start a mission; then choose the campaign under **New Campaign**.

If you own BattleTech (2018) or MechWarrior 5, `modkit/tools/import_mechs.py` turns their mechs into packs for
your own game (nothing of either game ships here; never share the packs): see `modkit/docs/howto/import-your-own-mechs.md`.

To capture a bug report log, open Command Prompt in the game folder, run
`set MC2_LOG=1`, then run `mc2.exe >stderr.log 2>&1`.

On first launch `hiprefs.cfg` seeds `options.cfg`; the initial resolution comes
from the desktop. Pick the graphics card in Options. Crash dumps
are written below `crashes/` beside the executable; user data lives in
`%USERPROFILE%/.mechcommander2`. Campaign saves use logistics version 10004. A save gets 10005 only when it
holds a variant on a package chassis whose LayoutRev is above 1. A new mission save (such as a
quicksave) uses the container `MC2SAVE.V2`. Older builds refuse 10005 saves and `MC2SAVE.V2` saves, so do
not move them back to an older build. Older saves are filtered out and compatibility may change until
the final release. Add-ons are activated from the campaign options pages, not by sitting in `mods/`.

## Mission Editor

> Mission Editor and UI Editor by [@Methuselas](https://github.com/Methuselas)

The editor is built into the game. `Mission Editor.exe` (and `run-editor.bat`) in the install folder start it by running
`mc2.exe --editor`; both must stay beside `mc2.exe`. The editor runs on the same GPU-driven rendering pipeline as the game and can
open any campaign mission. Save and Save As are in the editor menu; treat it as a preview, because asset-import polish is still in progress.

## Toggles (in-game)

| Key | Effect |
|-----|--------|
| RAlt+F2 | Shadow debug overlay |
| RAlt+F3 | Toggle shadows |
| RAlt+F5 | Terrain draw killswitch |
| RAlt+5 | Cycle HUD scale (1.0 → 0.90 → 0.85 → 0.80) |

RAlt+5 works for every player. The other keys in this table, and the developer and cheat keys and windows (Ctrl+R, Ctrl+Shift+T/G/I/F/P and others), do nothing unless you start the game with `MC2_DEBUG_KEYS=1`. Ctrl+Alt+Shift+W (win) and Ctrl+Alt+Shift+L (lose) always end a single-player mission.

## Known issues / limitations

- **Some static props pop in and out** — edge-case in the GPU visibility cull
  for small props near tile boundaries.
- **Multiplayer is experimental.** Both players need the same version; expect rough edges and report them.
  While a campaign is open, Multiplayer in the main menu is grey; it opens again when the campaign or a
  single mission has ended, or when you restart the game.
  Before both players are Ready, the host sends the other PC every eligible simulation file that the guest
  lacks or has changed: missions the host did not select, and `.pak` files in `data/missions`, included.
  Recognized private imports and equipment-addition packs switch this transfer off; then both players need
  exactly the same content. Play with people you know.
- **Second campaign:** each new campaign keeps its own autosaves; a second start of the same campaign gets
  the next free name. Two games loaded from saves of an older version still share their autosaves, as before.
- **Mission Editor:** on some NVIDIA cards it can lock up the PC when the map appears (issue #65, cause not found yet).
  Save your work in other programs before you open it.
- **Widescreen**: the 3D scene renders at the window's native aspect ratio.
- Imported-campaign cosmetic edge cases (deploy-screen skill/rank icon
  scale on some campaigns, `<missing-string>` labels on a few MC2X
  campaigns).

### Tracked GitHub issues

Reports on GitHub as of 2026-12-24; the [issue list](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues) has the current state.

| # | Title | Status |
|---|-------|--------|
| [#61](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/61) | Armor/JJ Tab in Mechlab Causes Immediate Crash | Fixed in 0.2.0 |
| [#60](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/60) | Mad Cats and Vulture mechs are not taken into missions | Fixed in 0.2.0 |
| [#59](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/59) | Missing mech preview on team weight limit selection screen | Open |
| [#58](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/58) | Removing and re-adding Jump Jets causes an instant crash | Fixed in 0.2.0 |
| [#57](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/57) | Attempting to equip ECM Suite or Clan Sensors instantly crashes MC2 | Fixed in 0.2.0 |
| [#56](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/56) | Autocannons appear to have wrong grid size | Fixed in 0.2.0 |
| [#55](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/55) | Title: Recurring MechLab access violation when modifying BattleMechs – build dc3f1f195278 | Open |
| [#53](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/53) | Missing graphical elements | Open |
| [#51](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/51) | I'm making a MacOS Port from your baseline! | Open |
| [#37](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/37) | Expanded Terrain | Open |
| [#32](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/32) | Data Files: Patches Applied? | Open |
| [#17](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/17) | 'Mechs sometimes seem reluctant to fire weapons | Open |
| [#10](https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/10) | Enemies missing scripted moves | Open |

## Troubleshooting

**Black screen / immediate crash:** update your graphics driver. To create a log, open Command Prompt
in the game folder, run `set MC2_LOG=1`, then `mc2.exe >stderr.log 2>&1`. Inspect
`stderr.log` for `[VK_PROFILE]` and `[RENDER_BACKEND] FATAL`. All required Vulkan
features must be available; there is no OpenGL fallback. Check that the required
base-game zips and `shaders/vulkan/*.spv` were extracted into the install folder.

**Black terrain on an imported campaign:** that campaign is missing its
colormaps — re-import it with the CLI from its original install.

**Wrong textures / scrambled icons:** do not replace `data/art/` files from
third-party mods that predate this release. Some icon atlas files are
resolution-sensitive and must stay at their original sizes.

**No sound:** SDL3_mixer requires audio to be available at startup. Check that
your default audio device is active before launching. If you unplug the sound device you picked in Options, the game
stays silent until you restart it.

**Editor won't launch:** `Mission Editor.exe` only starts `mc2.exe --editor` from its own folder; keep it beside `mc2.exe`.
If nothing happens, run `run-editor.bat` and attach `editor-stderr.log`.

**Stale after an update:** close the game fully before re-installing (a
running `mc2.exe` can't be overwritten).

## Credits
- **Original game**: Microsoft / FASA Interactive (2001)
- **OpenGL port, Linux support, and engine bug fixes**: [alariq/mc2](https://github.com/alariq/mc2) — without this there is no remaster
- **D3F font loader, multi-monitor mouse grab, SDL window-event dispatch fix, FMV reference**: [Alexbeav](https://github.com/Alexbeav) — code cherry-picked from [MechCommander2-Restoration-Project](https://github.com/Alexbeav/MechCommander2-Restoration-Project)
- **TechBrain AI, the UI, Mission Editor and UI Editor**: [@Methuselas](https://github.com/Methuselas)
- **Play-test feedback and bug reports**: /u/Night_Thastus — thank you for the excellent feedback
- **Everyone who opened an issue on GitHub, thank you**: av8tr1, barry-denby, Boomstick183, carson-nr, HighDiceRoller, hobbityhob, ILyaCyclone, me93-ghb, Methuselas, Oblibibrator, RRR784, trayuslord and Tyler799
- **Community Creators**: [MechCommander Omnitech by magic](https://www.moddb.com/mods/mechcommander-omnitech) and [MC2X by Wolfman](https://mc2x.net/)
- **Visual remaster + Mission Editor bring-up**: ThranduilsRing
- **Development**: [Claude Code](https://claude.ai/code) (Anthropic)
- **Main menu backdrop**: ["Carina Nebula Complex"](https://science.nasa.gov/asset/roman/carina-nebula-complex/), NASA Nancy Grace Roman Space Telescope. Image: NASA, STScI, Caltech/IPAC; Image Processing: Joseph DePasquale (STScI), Alyssa Pagan (STScI), Robert Hurt (Caltech/IPAC), Dario Fadda (STScI), Maxime Rizzo (NASA-GSFC)

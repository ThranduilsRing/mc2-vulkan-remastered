# How-to pages: modding MechCommander 2

These pages are worked examples for changing MechCommander 2: Vulkan Remaster. Each page is one job with one finished example: what you make and why, a picture of the result, the real files step by step, how the game uses them, and how to check that it worked. Each page also says plainly what is not possible yet and which steps were run on a release. All pages share one layout, described in [STYLE.md](STYLE.md).

Start with [package-a-mod.md](package-a-mod.md): every other page builds on it.

## Before you start

**The modkit.** The pages, their example scripts and the modding tools ship with the game in a folder called `modkit`, in your game folder next to `mc2.exe` (release 0.1.3 and later). Nothing else needs downloading. If you read this on GitHub, the same files are in the source repository: https://github.com/ThranduilsRing/mc2-vulkan-remastered.

**What you need installed.**

| Tool | Needed for | Check it |
|---|---|---|
| Python 3.14 or newer | every example script (`py -3 ...`). Older Python cannot open the game's `.mc2pak` archives, which are compressed with Zstandard | `py -3 --version` |
| Pillow (`py -3 -m pip install Pillow`) | the texture page and the tree maker | `py -3 -c "import PIL"` |
| NumPy (`py -3 -m pip install numpy`) | the detail texture page, the tree maker and the mech import demo | `py -3 -c "import numpy"` |
| Blender 5.1 (free, blender.org) | only the tree maker and the mech import tools | |
| `texconv.exe` (Microsoft DirectXTex) | only the tree maker's cook step; see [add-a-tree.md](add-a-tree.md) | |

**Where to run the commands.**

1. Example scripts and tools run in a Command Prompt in the `modkit` folder (in File Explorer: open `modkit`, click the address bar, type `cmd`, press Enter). `modkit` mirrors the source layout, so `docs/howto/examples/...` and `tools/...` in a command are the folders inside `modkit`, and `..` is your game folder: a mod is written to `..\mods\<mod>`.
2. The game runs in a Command Prompt in the game folder. Several pages set environment variables first; a `set` lasts only for that window. To keep the log, start the game like this:

   ```
   set MC2_LOG=1
   mc2.exe >stderr.log 2>&1
   ```

   The log lines the pages quote (`[mod]`, `[MODOVERRIDE]`, `[FXDEF]` and so on) are then in `stderr.log`. Without `MC2_LOG` the game throws its log away.

   Some pages also say `set MC2_DEV=1`. Without it the game ignores most `MC2_*` switches, such as `MC2_REBUILD_MOD_CACHE`, `MC2_LOG_FILE_RESOLVE`, `MC2_MODOVERRIDE_TRACE` and `MC2_FX_FORCE_SPAWN`. `MC2_LOG`, `MC2_ACTIVE_MOD`, `MC2_MOD_DEPS` and `MC2_UNIT_PROFILE_DATA` work without it. `MC2_DEV=1` also turns on the developer and cheat keys, so use it to test a mod, not to play. A mod you ship must not need it.
3. Working from a source checkout instead? Run the same commands from the repository folder. The repository also has the developer test harness (`scripts/run_smoke.py`), which some pages mention as an optional check; the modkit does not include it.

**Turn a mod on.** There are two ways, and they are not the same:

- `set MC2_ACTIVE_MOD=<folder name>` before `mc2.exe` makes the mod the active mod. Every kind of file in it is used. The pages use this way because it is exact.
- In the game: **New Campaign**, pick a campaign, then switch the mod **ON** in the **MODS** column of the **Game Rules** screen and press **LAUNCH**. This mounts the mod as an add-on to the stock campaign. Two kinds of file are not used this way: replaced textures and models of stock props and buildings (the stock look is kept), and effect definitions. Mods can be changed only there, when you start a campaign.

**If a change does not show.** The game remembers which files a mod holds. After you add or edit files in a mod that was loaded before, start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1`, then check the log lines the page names.

## Concepts

- A mod is a folder in `mods/` in your game folder, with a `mod.json` (it must have an `id`, equal to the folder name) and a `data/` folder.
- A file in the mod's `data/` replaces the game's file at the same path, whole. The one exception is `data/model_overrides/models.json`, whose records are combined across mods.
- Lookup order, first match wins: the active mod, then the mods it lists under `dependencies` in that order, then the base game (loose files, then the `.mc2pak` archives).

[package-a-mod.md](package-a-mod.md) covers all three in full.

## Pages

### Packaging

| Page | What it covers |
|---|---|
| [package-a-mod.md](package-a-mod.md) | Folder layout, `mod.json`, load order, switching a mod on, sharing it as a `.mc2mod` file, checking it loaded |

### World

| Page | What it covers |
|---|---|
| [replace-a-texture.md](replace-a-texture.md) | Swap a stock texture for your own: sizes, formats, loose files and packs |
| [add-a-tree.md](add-a-tree.md) | Place a tree species in a map, or make a new species with the tree maker |
| [add-a-prop.md](add-a-prop.md) | Give a building or prop a new model: mesh, texture, render override |
| [non-mech-units.md](non-mech-units.md) | Place a VTOL and a dropship in a mission as mission parts, and make them patrol |
| [add-a-detail-texture.md](add-a-detail-texture.md) | Terrain detail and normal layers |

### Units

| Page | What it covers |
|---|---|
| [add-a-mech.md](add-a-mech.md) | A new variant of a stock mech, or a new chassis from a glTF model |
| [add-a-weapon.md](add-a-weapon.md) | Define a new weapon and mount it |
| [add-a-pilot.md](add-a-pilot.md) | Add a pilot to the roster |
| [import-your-own-mechs.md](import-your-own-mechs.md) | Turn the mechs of your own BattleTech (2018) or MechWarrior 5 into packs for your game, for your own use |

### Missions

| Page | What it covers |
|---|---|
| [add-a-mission.md](add-a-mission.md) | Build a new mission and ship it in a mod |
| [add-a-campaign.md](add-a-campaign.md) | Chain missions into a campaign |

### Presentation and rules

| Page | What it covers |
|---|---|
| [add-an-effect.md](add-an-effect.md) | Add or change a particle or visual effect |
| [add-a-sound.md](add-a-sound.md) | Add or replace a sound or music track |
| [change-game-rules.md](change-game-rules.md) | Change game rules and balance values |

### Editors and tools

| Page | What it covers |
|---|---|
| [editors/README.md](editors/README.md) | The Mission Editor, UI editor, asset viewer, tree maker, mech import, launcher and options, and the debug tools |

## Conventions

- Paths in the text are relative to your game folder unless a page says otherwise; paths in commands are relative to the folder the page says to run them from.
- Example files are in `docs/howto/examples/<page>/` of `modkit`. They are small and original, so you may copy them freely. The scripts write the finished example mods; the release does not ship them. The `examples\mods\` folder in your game folder holds other small sample mods (`sample_variant`, `sample_equipment` and more) to copy from.
- "Verified" on a page means the steps were run on a release install and the result was looked at. A page says when a step was only read in the code.

## Related

- [STYLE.md](STYLE.md): how these pages are written
- The longer modding reference (file formats, weapons and effects fields, more examples) is in the source repository: https://github.com/ThranduilsRing/mc2-vulkan-remastered/blob/main/docs/modding-guide.md and https://github.com/ThranduilsRing/mc2-vulkan-remastered/tree/main/docs/modding/examples

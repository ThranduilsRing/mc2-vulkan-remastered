# How do I? Modding

Short worked examples for changing MechCommander 2: Vulkan Remaster. Each page is one job, with real file names, exact steps and a check at the end. Each page also says plainly what is not possible yet.

Looking for the tools (Mission Editor, UI editor, asset viewer, launcher)? See the [editors and tools index](editors/README.md).

## Before you start (read this once)

**Two things, not one.** The game you play comes from the release zips. The how-to pages, their example scripts and the modding tools come with it in a folder called `modkit`, in the game folder next to `mc2.exe` (the base zip carries it; if you are reading this on GitHub, the same files are in the source repository). Nothing else needs downloading.

1. Open a Command Prompt in the `modkit` folder (in File Explorer: open `modkit`, click the address bar, type `cmd`, press Enter). Run the commands from there. `modkit` mirrors the source layout, so `docs/howto/examples/...` and `tools/...` in a command are exactly the folders inside `modkit`.
2. Where a page says `<game>` or `mods/...` it means your installed game folder (the one with `mc2.exe`), one level above `modkit`. The finished example mods are in `examples/mods/` in the game folder.
3. Working from the source repository instead (https://github.com/ThranduilsRing/mc2-vulkan-remastered, **Code**, **Download ZIP** or `git clone`)? Same thing: run the commands from the repository folder. The repository also has the developer test harness (`scripts/run_smoke.py`), which the pages mention as an optional check; the kit does not include it.

**What you need installed.**

| Tool | Needed for | Check it |
|---|---|---|
| Python 3.14 or newer | every example script (`py -3 ...`). Older Python cannot read the game's `.mc2pak` archives | `py -3 --version` |
| Pillow (`py -3 -m pip install Pillow`) | the texture pages | |
| NumPy (`py -3 -m pip install numpy`) | the detail texture page and the tree maker | |
| Blender 5.1 (free, blender.org) | only the tree maker and the mech import tools | |

**Where the mods folder is.** `mods/` sits in the game folder next to `mc2.exe`. A mod is a sub-folder of it with a `mod.json` file. You make the sub-folder yourself.

**Run the game from a Command Prompt.** Several pages set an environment variable before starting. Open Command Prompt in the game folder (in File Explorer: click the address bar, type `cmd`, press Enter), then type the `set` lines and `mc2.exe`. A `set` lasts only for that window. To keep the output of a run, start it as `mc2.exe >stderr.log 2>&1` after `set MC2_LOG=1`: the lines the pages quote (`[MODOVERRIDE]`, `[mod]`, `[FXDEF]` and so on) are in `stderr.log`.

**Turn a mod on.** Either way works:

- In the game: **New Campaign**, pick a campaign, and the **Game Rules** screen opens. Its **MODS** column (right side) lists the add-ons found in `mods/`. Click a row to switch it on, then **LAUNCH**. Mods can only be changed there, when you start a campaign. (Driven for real in release 0.1.3 with the example detail texture mod: it was listed, switched on and mounted at LAUNCH, and its file showed in the mission. One catch: mods switched on this way are add-ons for the stock campaign, and the game keeps the stock look of the stock props and buildings, so a replaced building or prop texture such as the hangar example in [replace-a-texture.md](replace-a-texture.md) does not show this way. Use `MC2_ACTIVE_MOD` for that one.) A mod is listed only if its `mod.json` is valid JSON. These are never listed as add-ons: folders whose name starts with `sample_`, mods with `"hidden": true`, texture packs (`"type": "textures"`; they belong to Graphics Options) and campaign mods (`"type": "campaign"`; they appear under New Campaign instead).
- Or `set MC2_ACTIVE_MOD=<folder name>` before `mc2.exe`, which skips the menu. The pages use this one because it is exact.

**If a change does not show.** The game remembers which files a mod holds. After you add or edit files in a mod that was already loaded once, start with `set MC2_REBUILD_MOD_CACHE=1`, then check the log lines the page names.

## How a mod is laid out

A mod is a folder inside `mods/` in your game folder:

```
mods/my-mod/
  mod.json        name, id, version, optional "dependencies"
  data/           files that shadow the game's own data/ files
```

The game looks a file up by its path. If the active mod has a file at the same path, the mod's file is used. The whole file is replaced. Files are not merged line by line. The one exception is `models.json`, where records from all mounted mods are combined.

Lookup order, first match wins:

1. the active mod
2. the mods it lists under `dependencies`, in the order listed
3. the base game (loose files, then the `.mc2pak` archives)

You turn a mod on in the game menu, or with the environment variable `MC2_ACTIVE_MOD` set to the folder name. See [package-a-mod.md](package-a-mod.md).

## World

| Page | What it covers |
|---|---|
| [add-a-tree.md](add-a-tree.md) | Place a tree species in a map, or make a new species with the tree maker |
| [add-a-prop.md](add-a-prop.md) | Add a static building or prop: mesh, texture, object definition, placement |
| [add-a-detail-texture.md](add-a-detail-texture.md) | Terrain detail and normal layers, and what exists for props |
| [replace-a-texture.md](replace-a-texture.md) | Swap a stock texture for your own: sizes, formats, loose files and packs |

## Units

| Page | What it covers |
|---|---|
| [add-a-mech.md](add-a-mech.md) | Bring a new mech into the game |
| [add-a-weapon.md](add-a-weapon.md) | Define a new weapon and mount it |
| [add-a-pilot.md](add-a-pilot.md) | Add a pilot to the roster |

## Missions

| Page | What it covers |
|---|---|
| [add-a-mission.md](add-a-mission.md) | Build a new mission |
| [add-a-campaign.md](add-a-campaign.md) | Chain missions into a campaign |

## Presentation

| Page | What it covers |
|---|---|
| [add-an-effect.md](add-an-effect.md) | Add a particle or visual effect |
| [add-a-sound.md](add-a-sound.md) | Add or replace a sound or music track |
| [change-game-rules.md](change-game-rules.md) | Change game rules and balance values |

## Packaging

| Page | What it covers |
|---|---|
| [package-a-mod.md](package-a-mod.md) | Folder layout, load order, switching a mod on, sharing it, checking it loaded |

## Editors and tools

| Page | What it covers |
|---|---|
| [editors/README.md](editors/README.md) | Index of the Mission Editor, UI editor, asset viewer, tree maker, mech import, launcher and debug tools |

## Conventions used in these pages

- Paths are relative to your game folder unless a page says otherwise.
- Example files are in `docs/howto/examples/<topic>/` of `modkit` (see "Before you start"). They are small and original, so you may copy them freely.
- "Verified" means the steps were run in a clean copy of the released game and the result was looked at.

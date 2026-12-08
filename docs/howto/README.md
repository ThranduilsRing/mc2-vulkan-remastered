# How do I? Modding

Short worked examples for changing MechCommander 2: Vulkan Remaster. Each page is one job, with real file names, exact steps and a check at the end. Each page also says plainly what is not possible yet.

Looking for the tools (Mission Editor, UI editor, asset viewer, launcher)? See the [editors and tools index](editors/README.md).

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
- Example files are in `docs/howto/examples/<topic>/`. They are small and original, so you may copy them freely.
- "Verified" means the steps were run in a clean copy of the released game and the result was looked at.

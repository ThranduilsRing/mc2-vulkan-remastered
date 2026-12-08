# How do I package a mod?

Goal: lay out a mod folder, switch it on, share it as one file, and check that the game loaded it.

Worked example: the hangar texture mod from [replace-a-texture.md](replace-a-texture.md), shared as a `.mc2mod` file, and a second mod that pulls it in as a dependency.

## You need

- The released game, installed.
- To share as one file: `tools/mc2mod/mc2mod.py` from the `modkit` folder (see "Before you start" in the [index](README.md)), and Python 3. A zip of the mod folder also works for people who unpack it by hand.

## Folder layout

```
<game folder>/
  mods/
    howto-hangar-texture/
      mod.json
      data/
        tgl/128/a_hangar.tga
```

`mod.json` fields:

| Field | Needed | Meaning |
|---|---|---|
| `id` | no | The mod's name. Falls back to the folder name. Keep it equal to the folder name. |
| `name` | no | Name shown in the game menu |
| `version` | no | Used in the package file name. Defaults to `0.0.0` |
| `description` | no | One line shown under the name |
| `dependencies` | no | Other mod folders to mount underneath, in order |
| `type` | no | `"campaign"` lists the mod under New Campaign. Leave it out for an add-on |

Files you put under `data/` have the same paths as in the base game. A mod file shadows the base file whole. The one exception is `data/model_overrides/models.json`: the records of all mounted mods are combined.

## Load order

First match wins:

1. the active mod
2. its `dependencies`, first entry first
3. the base game: loose files, then the `.mc2pak` archives

So a mod always beats the game, and the first dependency beats the second.

Example. `howto-pack/mod.json`:

```json
{
  "id": "howto-pack",
  "name": "How-to: two mods in one",
  "version": "1.0.0",
  "dependencies": ["howto-hangar-texture"]
}
```

Activating `howto-pack` also mounts `howto-hangar-texture` underneath it.

## Switch it on

- In the game menu: put the folder in `mods/` and start the game. Campaign mods (`"type": "campaign"`) are under **New Campaign**. Add-ons: **New Campaign**, pick a campaign, then in the **Game Rules** screen click the mod's row in the **MODS** column (right side) and press **LAUNCH**. The row shows the mod's `name` from `mod.json`; a mod with no valid `mod.json`, a folder starting with `sample_`, `"hidden": true`, or `"type": "textures"` is not listed. This route is from reading the code; it was not driven for this page. See "Before you start" in the [index](README.md).
- By environment variable, before starting the game:

  ```
  set MC2_ACTIVE_MOD=howto-hangar-texture
  mc2.exe
  ```

  Use the folder name. Extra mods with no `mod.json` dependency link can be listed in `MC2_MOD_DEPS`.

## Share it

Pack the folder into one file, check it, and install it on another copy of the game:

```
py -3 tools/mc2mod/mc2mod.py pack mods/howto-hangar-texture --out out
py -3 tools/mc2mod/mc2mod.py verify-lite out/howto-hangar-texture-0.0.0.mc2mod
py -3 tools/mc2mod/mc2mod.py install out/howto-hangar-texture-0.0.0.mc2mod --deploy "<other game folder>"
```

`pack` prints the id, version, file count and a checksum. `verify-lite` prints `PASS`. `install` unpacks the mod to `<other game folder>/mods/howto-hangar-texture/` and writes an install receipt. `uninstall <id> --deploy <folder>` removes it again.

Without the tool: zip the mod folder so that `mod.json` is at the top of its own folder, and tell people to unzip it into `mods/`.

## Check it worked

The mod is loaded when the game shows its changes. To see the load itself, start with the file log on:

```
set MC2_LOG_FILE_RESOLVE=1
set MC2_ACTIVE_MOD=howto-pack
mc2.exe
```

The log prints `[mod]` lines: which mods were mounted, in what order, and how many new files each one holds. For this example:

```
[mod] load order (lowest to highest priority): base < ... < howto-hangar-texture < howto-pack
[mod] [2/5] dep 'howto-hangar-texture': 1 new files
```

The right-most name wins. The `...` stands for other mods that were mounted in the same test install.

![The hangar texture mod loaded through a dependency](images/package-a-mod.jpg)

## Common mistakes

- Folder and `id` differ. `MC2_ACTIVE_MOD` takes the folder name.
- A `data` folder with the wrong depth. Files must be at `mods/<id>/data/...`.
- The mod holds a file that only restates the game's own. A whole-file shadow of a changed game file hides the game's newer version for everyone using your mod. Ship only the files you changed.
- Two mods change the same file. Only the higher one in the load order is used.
- `mc2mod.py install` refuses some folders. It will not write into the developers' own test installs. Point `--deploy` at your own copy of the game.

## Limits

- No line-by-line merge. Files shadow whole, except `models.json`.
- The mod menu route and `MC2_MOD_DEPS` were not driven for this page. The `dependencies` field in `mod.json` was.
- `mc2mod.py` is in the `modkit` folder (`modkit/tools/mc2mod/`), not in the game folder itself.

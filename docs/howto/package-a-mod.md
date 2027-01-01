# Package a mod

This page shows how a mod is laid out, how the game finds its files, the two ways to switch it on, and how to share it as one `.mc2mod` file. The example is the hangar texture mod from [replace-a-texture.md](replace-a-texture.md), plus a second mod that pulls it in as a dependency. Every other how-to page builds on this one.

![The Game Rules screen of release 0.1.3: in the MODS column on the right, the add-on "How-to: detail layer" is switched ON](images/package-a-mod.jpg)

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed. Your game folder is the one with `mc2.exe` |
| Python | 3.14 or newer (`py -3 --version`). Only for packing and installing `.mc2mod` files |
| Packer | `tools/mc2mod/mc2mod.py` in the `modkit` folder (in your game folder) |
| Example mod | `howto-hangar-texture`, made in [replace-a-texture.md](replace-a-texture.md). Any mod folder works the same way |
| Where to run commands | the `mc2mod.py` commands in a Command Prompt in the `modkit` folder (`..` is then your game folder); `mc2.exe` in a Command Prompt in the game folder |

## Concepts

- **A mod is a folder** in `mods/` in your game folder, with a `mod.json` file and a `data/` folder. You make both folders yourself.
- **Files shadow whole.** A file at `mods/<mod>/data/<path>` is used instead of the game's own `data/<path>`. The whole file is replaced; files are never merged line by line. The one exception is `data/model_overrides/models.json`, whose records are combined across all mounted mods.
- **Load order.** The active mod comes first, then its `dependencies`, then the base game. The first file found wins.
- **Active mod or add-on.** `MC2_ACTIVE_MOD` makes a mod the active mod. The **MODS** column of the Game Rules screen mounts mods as add-ons to the stock campaign instead, which behaves differently for a few kinds of file (see "How it works").
- **A `.mc2mod` file** is the mod folder packed into one archive with a checksum, made and installed by `mc2mod.py`.

## Walkthrough

### 1. Lay out the folder

The example mod has one texture:

```
<game folder>\
  mods\
    howto-hangar-texture\
      mod.json
      data\
        tgl\128\a_hangar.tga
```

Its `mod.json`, from `docs/howto/examples/replace-a-texture/mod/mod.json`:

```json
{
  "id": "howto-hangar-texture",
  "name": "How-to: hangar texture",
  "description": "Replaces the hangar texture with hazard stripes.",
  "minGameVersion": "0.2.5"
}
```

The fields the game and `mc2mod.py` read:

| Field | Needed | Meaning |
|---|---|---|
| `id` | **yes** | The mod's id. Make it equal to the folder name. Without it the game ignores the whole `mod.json` when the mod is active: it uses the folder name and drops the `dependencies` |
| `name` | no | The name shown in the game menu |
| `description` | no | One line shown under the name in the MODS column |
| `version` | no | Used in the `.mc2mod` file name. Defaults to `0.0.0` |
| `minGameVersion` | no | The oldest game version the mod works with, three numbers such as `"0.2.5"`. On an older game the MODS window shows "Needs game version ... or newer" and a campaign of the mod cannot be started |
| `dependencies` | no | Other mod folders to mount under this one, highest priority first |
| `type` | no | `"campaign"`: a campaign, listed under **New Campaign** (see [add-a-campaign.md](add-a-campaign.md)). `"textures"`: a texture pack, picked under **Texture pack** in the **MODS** window of the main menu. Left out: an add-on |
| `hidden` | no | `true` keeps the mod out of the MODS column |
| `capabilities` | no | Switches on content the game does not load from a mod by default, for example `"imported_mechs"` and `"package_chassis"` for a new chassis (see [add-a-mech.md](add-a-mech.md)) |

### 2. Add a dependency

A second mod can mount the first one under itself. `mods/howto-pack/mod.json`:

```json
{
  "id": "howto-pack",
  "name": "How-to: two mods in one",
  "version": "1.0.0",
  "dependencies": ["howto-hangar-texture"]
}
```

Making `howto-pack` the active mod also mounts `howto-hangar-texture` under it.

### 3. Switch it on

With an environment variable, from a Command Prompt in the game folder. Use the folder name:

```
set MC2_LOG=1
set MC2_ACTIVE_MOD=howto-pack
mc2.exe >stderr.log 2>&1
```

`MC2_LOG=1` keeps the game's log; without it the log is thrown away. A `set` lasts only for that Command Prompt window.

Or in the game: **New Campaign**, pick a campaign, and the **Game Rules** screen opens. Click the mod's row in the **MODS** column (right side) so it shows **ON**, then press **LAUNCH**. A mod is listed there only if its `mod.json` is valid JSON. Folders whose name starts with `sample_`, mods with `"hidden": true`, texture packs and campaign mods are never listed.

### 4. Share it as one file

From a Command Prompt in the `modkit` folder, pack the mod, check the file, and install it into another copy of the game:

```
py -3 tools/mc2mod/mc2mod.py pack ..\mods\howto-hangar-texture --out ..\out
py -3 tools/mc2mod/mc2mod.py verify-lite ..\out\howto-hangar-texture-0.0.0.mc2mod
py -3 tools/mc2mod/mc2mod.py install ..\out\howto-hangar-texture-0.0.0.mc2mod --deploy "<other game folder>"
```

`pack` prints the id, version, file count and checksum:

```
pack: ...\out\howto-hangar-texture-0.0.0.mc2mod
  id=howto-hangar-texture  version=0.0.0  files=2  sha256=...
```

`verify-lite` prints `verify-lite PASS: id=howto-hangar-texture  version=0.0.0  files=2  pkg_sha256=...`. `install` unpacks the mod to `<other game folder>\mods\howto-hangar-texture\` with a `.install-receipt.json` and ends with `installed: howto-hangar-texture 0.0.0 -> ...`. `uninstall howto-hangar-texture --deploy "<other game folder>"` removes it again.

Without Python: zip the mod folder so that the zip holds `howto-hangar-texture\mod.json`, and tell people to unzip it into `mods\`.

## How it works

At start-up the game reads the active mod's `mod.json`, adds the folders named in `MC2_MOD_DEPS` (comma-separated) after its `dependencies`, and indexes the `data/` folders highest priority first. The comment in the engine's `mclib/vfs.cpp` states the rule:

```cpp
// Priority order: base data < dep[N-1] < ... < dep[0] < active mod.
// Index is first-wins, so scan highest priority first.
```

The game remembers which files each mod holds. After you add or remove files in a mod that was loaded before, start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1`.

The MODS column mounts the chosen mods as add-ons to the stock campaign (the log says `[mod] stock campaign + add-ons mode`). In that mode:

- stock props and buildings keep their stock textures and models (`[mod] stock-props guard: kept ... stock data/tgl prop/building file(s) over pack overrides`), so the hangar texture of this example does not show. Use `MC2_ACTIVE_MOD` for it;
- effect definitions (`data/effects/defs/`) are not read; they load only from the mod named by `MC2_ACTIVE_MOD` (see [add-an-effect.md](add-an-effect.md)).

## Check it worked

After the run in step 3, `stderr.log` in the game folder lists the mounted mods, lowest priority first, and what each one adds:

```
[mod] load order (lowest to highest priority): base < howto-hangar-texture < howto-pack
[mod] [2/2] dep 'howto-hangar-texture': 1 new files
```

The name on the right wins. If the game mounts other packs by itself, they appear in the order line too and the count after the slash is higher. Then look at the change in the game; for this mod, the hangar on mission 1.

## Best practices

**Do**
- Keep the folder name, `id` and the `MC2_ACTIVE_MOD` value the same.
- Ship only the files you changed. A whole copy of a game file hides any newer version of that file in a later release.
- Test the packed file: `verify-lite`, then `install` into a second copy of the game.

**Don't**
- Put game files directly in the mod folder: they go under `mods\<mod>\data\` with the game's own paths.
- Let two mods change the same file and expect both changes: only the higher one in the load order is used.
- Leave out `id`: the mod still lists in the menu, but as the active mod its `dependencies` are ignored.

**Debugging**
- `[mod] no mod.json for '<folder>'; folder name as id, deps from MC2_MOD_DEPS`: `mod.json` is missing, or has no `id`.
- `[mod] dep '<name>' not found at ..., skipping`: a dependency names a folder that is not in `mods\`.
- `[mod] conflict: ...`: a report of files that more than one mounted mod holds, and which one wins.
- No `[mod]` lines at all: `MC2_LOG` was not set, or the output was not redirected to a file.
- A change does not show after you edited the mod: start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1`.

## Limits

- Files shadow whole, except `data/model_overrides/models.json`. There is no line-by-line merge of csv or `.fit` files.
- The MODS column can be changed only when you start a campaign.
- `mc2mod.py` is in the `modkit` folder, not in the game folder itself.

## Verification

- Release 0.1.3: the MODS column route was driven with the detail texture example mod (listed, switched on, mounted at **LAUNCH**, visible in the mission); the picture above is from that run.
- The `pack`, `verify-lite` and `install` commands above were run on 2026-12-08 from the `modkit` folder of the 0.1.3 update zip, into a scratch game folder; the outputs quoted are from that run.
- The `[mod]` lines are quoted from the engine source (`mclib/vfs.cpp`). The dependency example (`howto-pack`) was run in game before 0.1.3 and not repeated for 0.1.3.

## Related

- [README.md](README.md): before you start, and the list of pages
- [replace-a-texture.md](replace-a-texture.md): the example mod
- [add-a-campaign.md](add-a-campaign.md): campaign mods
- [editors/README.md](editors/README.md): the editors and tools

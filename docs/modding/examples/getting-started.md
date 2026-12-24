<!-- doc-status: current | reviewed:2026-12-08 -->
# Make and run your first data mod

A data mod is a folder under the game's `mods/` folder whose `data/` tree holds files that replace stock files at the same paths. This page sets one up, starts the game with it, checks in the log that the game used your file, and packs it as a single `.mc2mod` file to share. Every example in this folder builds on it. No compiler and no C++ are involved.

TODO(screenshot): a File Explorer window showing `<game>\mods\my-cool-mod\` with `mod.json` and `data\objects\compbas.csv`.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed. `<game>` below is its folder |
| Python | 3.14 or newer (`py -3 --version`), for `mc2mod.py` |
| `mc2mod.py` | `tools/mc2mod/` in the modkit or in a source checkout |
| Where to run | `mc2mod.py` commands: a Command Prompt in the folder that holds `tools/`. Game commands: a Command Prompt in `<game>` |

## Concepts

- **Data mods change files, not code.** Anything under the game's `data/` tree can be replaced: tables, `.fit` files, textures, sounds, models. `shaders/` and `mc2.exe` cannot. Changing the engine is [engine modding](../../modding-guide.md).
- **Stock data.** A current install keeps its stock files in `paks/stock.mc2pak`. `docs/howto/examples/add-a-mission/extract_stock.py <game> <out> <member>...` copies members out so you can edit them; `--list <text>` finds names.
- **The active mod.** `MC2_ACTIVE_MOD` names the folder under `mods/` to mount. The folder name must equal the `id` in its `mod.json`.

## Walkthrough

### 1. Make the mod folder

```
<game>/
  mc2.exe
  mods/
    my-cool-mod/
      mod.json
      data/
        objects/
          compbas.csv        <- replaces data/objects/compbas.csv
```

Only files under `mods/<id>/data/` are used. The game writes `.modindex-cache` next to `mod.json`; leave it alone and do not ship it.

### 2. Write `mod.json`

```json
{
  "id": "my-cool-mod",
  "name": "My Cool Mod",
  "type": "assets",
  "version": "1.0.0",
  "description": "One-line blurb shown in the mod lists.",
  "dependencies": []
}
```

| Field | Notes |
|---|---|
| `id` | The value of `MC2_ACTIVE_MOD`; must equal the folder name. Without it, the folder name is used |
| `name` | Shown in the menus |
| `type` | `"campaign"`: listed under New Campaign, but only when the mod ships a `data/campaign/*.fit`. `"dependency"`: a base other mods name in `dependencies`. Other types, such as `"assets"`, are offered as add-ons in the Game Rules dialog |
| `version` | Used in the package name `<id>-<version>.mc2mod`; `0.0.0` when missing |
| `description` | Shown in the menus |
| `dependencies` | Other mod ids mounted under this one, highest priority first |
| `capabilities` | Opt-ins, such as `imported_mechs` and `equipment_add` |
| `hidden` | Read by the menus (`mclib/campaign_mod_catalogue.h`) |

### 3. Whole-file shadowing and priority

Copy the whole stock file into the mod and change it there. A mod file replaces the stock file whole; nothing is merged, so changing one row of a table means shipping the whole table. The game picks each file from the first layer that has it:

```
.scratch  >  active mod  >  dependencies, in order  >  stock data
```

Paths match regardless of case and of `/` or `\`. Two mods that ship the same file cannot both win; the log reports it (see "Check it worked").

### 4. Start the game with the mod

In a Command Prompt in `<game>`:

```
set MC2_ACTIVE_MOD=my-cool-mod
mc2.exe
```

The variable is read when the game starts. To go back to the stock game, run `set MC2_ACTIVE_MOD=` and start it again. Players can also pick a mod in the game's menus when its `type` puts it in a list (step 2); the choice is saved as `ActiveMod` in `options.cfg`.

### 5. Packaging and installing with `mc2mod.py`

```
py -3 tools/mc2mod/mc2mod.py pack <mod folder> --out <output folder>
py -3 tools/mc2mod/mc2mod.py verify-lite <output folder>/<id>-<version>.mc2mod
py -3 tools/mc2mod/mc2mod.py install <output folder>/<id>-<version>.mc2mod --deploy <game>
py -3 tools/mc2mod/mc2mod.py uninstall <id> --deploy <game>
```

`pack` leaves out names that start with a dot and gives the same hash for the same files every time. `install` checks the package, installs it as `<game>/mods/<id>/` with an `.install-receipt.json`, and keeps the previous version under `mods/.trash/`. `uninstall` uses the receipt and refuses to remove files you changed since, unless you add `--force`. `check --deploy <game> --active <id>` predicts which mod wins each file without starting the game. [package-a-mod.md](../../howto/package-a-mod.md) covers sharing the file.

## How it works

- `InitModSearchPaths` (`mclib/vfs.cpp`) reads `MC2_ACTIVE_MOD`, the active mod's `dependencies` and `MC2_MOD_DEPS` (extra mods, comma or semicolon separated), and builds one index of every file under each mod's `data/`. `File::open` (`mclib/file.cpp`) asks that index before the stock data.
- The menus set `MC2_ACTIVE_MOD` from the saved `ActiveMod` only when the variable is not already set.

### The index cache

Each mod gets `mods/<id>/.modindex-cache`, so a later start reads one file instead of walking the folder. The cache stores the number of files under `data/` and the newest modification time; a change to either makes the game walk the folder again. Edits, additions, removals and renames at any depth are caught. To force a fresh walk, for example after a tool restored old file times, start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1`.

## Check it worked

The game discards its log unless `MC2_LOG` is set. In a Command Prompt in `<game>`:

```
set MC2_ACTIVE_MOD=my-cool-mod
set MC2_LOG=1
set MC2_DEV=1
set MC2_LOG_FILE_RESOLVE=1
mc2.exe >stderr.log 2>&1
```

`stderr.log` then has, among others:

```
[mod] load order (lowest to highest priority): ...
[mod] [1/<n>] active 'my-cool-mod': <count> files
[mod] ready: active='my-cool-mod' total=<n> files
[mod-hit] [my-cool-mod] data/objects/compbas.csv -> <the file under mods\my-cool-mod>
```

`<count>` counts the files under `data/`. A `[mod-hit]` line appears the first time the game opens each file a mod supplies. `[mod-cache] hit`, `miss` or `refresh` says whether the index cache was used. `[mod-dup]` lines name files that two mounted mods both ship. With no active mod the log says `[mod] base game mode (MC2_ACTIVE_MOD not set, MC2_MOD_DEPS not set)`.

`MC2_LOG_FILE_RESOLVE=2` (with `MC2_DEV=1`) and `MC2_RESOLVE_TRACE_FILE=<path>` also writes one JSON line per file the game looks up.

## Best practices

**Do**
- Give the folder and the `id` the same name, in lower case with dashes.
- Keep a copy of each stock file you change, to compare later.
- Use your own copy of the game for testing.

**Don't**
- Don't edit files in the game folder or its paks; put every change in a mod.
- Don't ship `.modindex-cache` or anything you did not change.

**Debugging**
- The log is empty: `MC2_LOG` is not set, or you did not redirect with `>stderr.log 2>&1`.
- `[mod] no mod.json for '<name>'`: the folder has no `mod.json`, so the folder name is the id and dependencies come only from `MC2_MOD_DEPS`.
- A different mod is mounted than you expect: `MC2_ACTIVE_MOD` is not set in this window and the menus used the saved `ActiveMod`. Set the variable.

## Limits

- Whole files only: there is no patch format for single rows or keys.
- `shaders/` and `mc2.exe` cannot be changed by a mod.
- `install` refuses the maintainers' own development installs, by design.
- `install` prints a "MATCHED-TUPLE ADVISORY" that lists `exe_sha256` and the shaders as ABSENT; it checks the install's staging folder, so it says nothing about your game folder.

## Verification

- On 2026-12-08, `pack`, `verify-lite`, `install` and `uninstall` were run with every example mod in this folder against an empty game folder.
- The log lines were read in `mclib/vfs.cpp` and `mclib/vfs_index.cpp`; the `MC2_LOG` redirect in `GameOS/gameos/gameosmain.cpp`.
- Not run: the game. The log lines are quoted from the code.

## Related

- First time? Start with [docs/howto/README.md](../../howto/README.md) and [package-a-mod.md](../../howto/package-a-mod.md). They cover the same ground for the modkit, with samples that were run in the game. Use this page with the examples in this folder.
- [README.md](README.md): the examples in this folder, easiest first.
- [mechanism-map.md](mechanism-map.md): where the game reads each kind of data.

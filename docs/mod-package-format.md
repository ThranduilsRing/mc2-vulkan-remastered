# Mod package format reference

This page is the reference for how a mod folder is laid out, for the `package.json` file that describes a packed mod, and for the `.mc2mod` archive. Read it if you share a mod as one file, install one, or check that two mods do not fight over the same file. To make and pack your first mod step by step, follow [howto/package-a-mod.md](howto/package-a-mod.md).

## Concepts

- **`mod.json` is what the game reads.** The engine reads `mod.json` and never `package.json`. A folder with neither file still loads; its folder name is its id.
- **`package.json` is what the tools read.** `mc2mod.py pack` writes it into the archive, and `install` writes it into the installed folder. It lists every file in the mod with its size and SHA-256 hash, so a copy can be checked byte for byte.
- **A `.mc2mod` file is a ZIP.** Its paths start at the mod's root (`mod.json`, `data/...`), with no folder named after the id around them.
- **Installs are reversible.** `install` keeps the version it replaces, and `rollback` swaps it back.
- **Two tools.** `tools\mc2mod\mc2mod.py` packs, installs and checks mods; it ships in the `modkit` folder. `tools\validate_mod_package.py` checks a mod folder against this format; it ships in the `modkit` folder and in the game's `tools` folder.

## Folder layout

A mod you are working on, an installed mod and an unpacked `.mc2mod` share one layout:

```text
mods/<id>/mod.json                 runtime identity and dependencies
          package.json             packaging identity, version and file hashes
          data/...                 loose overlay, mirroring the game's data/
          src/...                  optional authoring sources; not packed
          out/...                  optional generated outputs; not packed
          .scratch/data/...        local editor overlay; not packed
          .modindex-cache          engine cache; not packed
          .install-receipt.json    written by install; not packed
```

A file under `data/` replaces the game file with the same path. Only `data/model_overrides/models.json` is combined across mods; every other file is won by the highest-priority mod that has it (see [modding-guide.md](modding-guide.md#switching-a-mod-on)).

## package.json fields

The schema name is `mc2-package/1`. `pack` generates the file; you do not write it by hand.

| Field | Required | Rule |
|---|---|---|
| `schema` | yes | Always `mc2-package/1`. |
| `id` | yes | Matches `[a-z0-9][a-z0-9._-]*` and equals `id` in `mod.json`. |
| `name` | yes | A string. |
| `version` | yes | One to four dot-separated numbers, with an optional `-` or `+` suffix: `1.0.0`, `2.1-beta`. |
| `dependencies` | no | Ordered `{"id", "version"}` objects. The ids must match the `dependencies` strings in `mod.json`, in the same order. `*` is the version `pack` writes. The tools do not resolve versions. |
| `files` | yes | A non-empty array, one entry per file, sorted by path. |

Each `files` entry has:

| Field | Rule |
|---|---|
| `path` | Relative, forward slashes. No absolute paths, no `.` or `..` segments, no Windows reserved characters, no two paths that differ only in case. No `src/`, `out/` or dot-prefixed entries, and no entry for `package.json` itself. |
| `size` | Byte count, a whole number of 0 or more. |
| `sha256` | 64 lowercase hex characters. |

Every file you distribute is listed, `mod.json` included. Other fields are ignored: they do not register assets or change what the game does.

## mc2mod.py commands

Run these from the `modkit` folder. `..` is the game folder, which holds `mods\`.

| Command | What it does |
|---|---|
| `pack [--out DIR] <mod_dir>` | Packs the mod and a fresh `package.json` into `<id>-<version>.mc2mod`; the mod folder is not changed. Prints `pack: <file>` and `id= version= files= sha256=`. Without `--out` the file goes beside the mod folder. Refuses while the mod has a `.scratch` folder. |
| `verify-lite <package>` | Checks every file in the archive against its `package.json`. Prints `verify-lite PASS: <file>`. |
| `install <package> --deploy <game>` | Unpacks into `mods\.staging\`, checks the whole folder, then moves it into `mods\<id>\`. A version already there moves to `mods\.trash\<id>-<version>-<unique>\`. Prints `installed: <id> <version> -> <folder>`. |
| `uninstall <id> --deploy <game> [--force]` | Deletes the files named in `.install-receipt.json`. Refuses if any were edited or are missing, unless you add `--force`. Files you added yourself stay. |
| `rollback <id> --to <version> --deploy <game>` | Swaps the installed version with one kept in `mods\.trash\`, after checking both against their receipts. The version it replaces is kept. |
| `list --deploy <game>` | Shows each installed folder, its version and whether it has a receipt. Changes nothing. |
| `check --deploy <game> --active <id> [--deps a,b] [--log FILE]` | Predicts which mod wins each file in the chain you name (see below). |
| `publish (--mod-dir DIR \| --package FILE) --registry DIR` | Copies a verified package into a local registry folder and updates `registry.json`. No network. |

`install` and `rollback` refuse, and leave the installed folder as it was, when a version is missing or ambiguous, a file was edited after install, the target is a mod that was copied in by hand, or the folder is a link. If the final rename fails, the previous folder is put back. The two renames survive an ordinary error but not a power cut, and two commands on one game folder at the same time are not supported. Versions in `mods\.trash\` stay until you delete them. No command changes saves or base game files.

## Conflict check

`check` follows the engine's load order for the chain you give it: `.scratch` overlay, then `--active`, then that mod's `mod.json` dependencies, then the `--deps` list (the same list as `MC2_MOD_DEPS`). The first mod in that order wins. Mods outside the chain are ignored. `check` hashes the files as they are on disk, so hand-copied mods and local edits count.

- Two mods with the same bytes for a path: `INFO`.
- Two mods with different bytes for a path: `WARN`.
- Two `models.json` manifests that replace the same `class:appearanceName`: `WARN`.

Warnings do not fail the check (exit code 0). For each collision `check` prints the line the engine prints:

```text
[mod-dup] <path>  winner=[<id>]  loser=[<id>]
```

The game prints these lines to its console when `MC2_LOG_FILE_RESOLVE=1` is set. To compare, start the game with the same `MC2_ACTIVE_MOD`, `MC2_MOD_DEPS` and scratch folder, add `MC2_REBUILD_MOD_CACHE=1` so the index is rebuilt, save the console output to a file, and pass it with `--log`. `check` exits 1 if any collision is missing from either side. It predicts which file wins; what the engine then does with that file is not checked.

## validate_mod_package.py

| Option | Meaning |
|---|---|
| `<folder> ...` | One or more mod folders to check against this format. |
| `--check-files` | Also check each listed file's size and hash, and fail on files that are not listed or that point outside the folder. |
| `--legacy-install` | List hand-copied mods that have no `package.json`. They print `LEGACY`, never `PASS`, because nothing records what their files should be. |

It prints `PASS <folder>:` for each folder that passes. Exit code 0 means no errors; 1 means at least one error. It does not read FIT, PAK, TGL or FST contents.

## Examples

The test fixture `tests/fixtures/mods/minimal-mod/mod.json` is the smallest working `mod.json`:

```json
{"id":"minimal-mod","name":"Minimal mod","version":"1.0.0","dependencies":[]}
```

The fixture's `package.json` (one line in the file, wrapped here; `pack` writes the same fields indented and in a different order):

```json
{"schema": "mc2-package/1", "id": "minimal-mod", "name": "Minimal mod", "version": "1.0.0",
 "dependencies": [],
 "files": [{"path": "data/example.txt", "size": 7, "sha256": "36c8168624b0b6e3a623e064b82730af1c30c1dae97ab260237a800c39707941"},
           {"path": "mod.json", "size": 78, "sha256": "4590865c7504f989ecbb1a9ad9239da6ef22fd5a4d244099e59fdd6d6c3c30fb"}]}
```

Pack, check and install a mod, from the `modkit` folder:

```bat
py -3 tools\mc2mod\mc2mod.py pack --out out ..\mods\my-mod
py -3 tools\mc2mod\mc2mod.py verify-lite out\my-mod-1.0.0.mc2mod
py -3 tools\mc2mod\mc2mod.py install out\my-mod-1.0.0.mc2mod --deploy ..
py -3 tools\validate_mod_package.py ..\mods\my-mod --check-files
```

Go back to the base game: clear the active mod in the same Command Prompt before you start the game.

```bat
set MC2_ACTIVE_MOD=
```

## Related

- [howto/package-a-mod.md](howto/package-a-mod.md): make, pack and share a mod, step by step
- [modding-guide.md](modding-guide.md): how mods are switched on and the load order
- [examples/mods/README.md](../examples/mods/README.md): five small example mods
- `tests/fixtures/mods/minimal-mod/`: the fixture used above

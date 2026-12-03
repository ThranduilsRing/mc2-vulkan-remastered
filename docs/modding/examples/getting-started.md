<!-- doc-status: current | reviewed:2026-12-03 -->
# Chapter 0 — Getting Started With MC2 Data Mods

> **AVAILABILITY**
> - **Works on:** this checkout (any branch that has the mod overlay in `mclib/vfs.cpp`, `tools/mc2mod/mc2mod.py`, and the in-game mod picker in `GuiRuntime/PlayerFrontEnd.cpp`). The standalone launcher was retired; its picker now lives in the game's main menu.
> - **Core env var:** `MC2_ACTIVE_MOD` — unset by default. Unset with no add-ons mounted (`MC2_MOD_DEPS` empty, no installed content pack) = base game, `g_modIndex` stays empty, zero overlay overhead.
> - **Diagnostics env vars:** `MC2_LOG_FILE_RESOLVE` (0/1/2, default 0 = off), `MC2_RESOLVE_TRACE_FILE` (path, only read when `MC2_LOG_FILE_RESOLVE=2`), `MC2_REBUILD_MOD_CACHE` (any value = force rebuild, default off).
> - **No build required.** Everything in this chapter is data-only and works against a compiled `mc2.exe` you already have — you never touch `shaders/` or C++ source.
> - Two env vars you may see referenced elsewhere — `MC2_EQUIPMENT_ADD` and `MC2_UNIT_PROFILE_DATA` — **do not exist on this checkout.** They live only on the unmerged local branch `claude/unit-profile-seam` (tip `59f16541`). If an example doc in this collection marks a feature "Coming soon", that's why.

---

## 1. Three different things people call "modding MC2"

This collection is about exactly one of these three:

| Kind | What it touches | Needs a C++ rebuild? | Docs |
|---|---|---|---|
| **Data mods** (this collection) | Files under a game's `data/` tree only — CSVs, `.fit` ini-style files, textures, glTF meshes, JSON manifests | No | You're reading it |
| **Engine-source modding** | C++ engine code, build system, shader compile flags | Yes | [`docs/modding-guide.md`](../../modding-guide.md) |
| **Renderer contributor docs** | Frame pipeline internals, render-contract buckets, debugging GPU issues | Yes (you're editing the renderer) | [`docs/modding/rendering-overview.md`](../rendering-overview.md), [`docs/modding/renderer-feature-flags.md`](../renderer-feature-flags.md), [`docs/modding/debugging-render-issues.md`](../debugging-render-issues.md) |

If you just want to swap a weapon stat, add a mech variant, or drop in a replacement building model, you're in the right place and you will never need Visual Studio.

## 2. What a "mod" is here

A data mod is a folder under the game's `mods/` directory (next to `mc2.exe`) that **shadows** files in the base game's `data/` tree. When the mod is active, any file the mod ships at a given relative path is used *instead of* the base game's file at that same path — whole file, no merging, no diffing. Files the mod doesn't ship fall through to the base game unchanged.

This is implemented in `mclib/vfs.cpp` (`InitModSearchPaths`), which builds an in-memory index (`g_modIndex`) at startup and consults it before any base-game file lookup.

### Folder anatomy

```
<game-folder>/
  mc2.exe
  mods/
    my-cool-mod/
      mod.json              <- optional but recommended
      data/
        objects/
          compbas.csv        <- shadows data/objects/compbas.csv
        tgl/
          atlas.ini          <- shadows data/tgl/atlas.ini
      .modindex-cache        <- auto-generated, do not hand-edit or commit
```

Only files under `mods/<id>/data/` are indexed and considered for overlay — `mod.json` itself lives one level up, at `mods/<id>/mod.json`, not inside `data/`.

### `mod.json` schema

```json
{
  "id": "my-cool-mod",
  "name": "My Cool Mod",
  "type": "campaign",
  "description": "One-line blurb shown in the mod picker.",
  "dependencies": ["some-shared-asset-pack"]
}
```

| Field | Read by | Required? | Notes |
|---|---|---|---|
| `id` | engine (`ReadModJson`, `mclib/vfs.cpp`) + picker | No — falls back to the folder name if `mod.json` is missing or `id` is blank | This is the value you pass to `MC2_ACTIVE_MOD` |
| `name` | engine (display name) + picker | No | Display name in the picker; the folder name is used when absent |
| `type` | picker (`GuiRuntime/PlayerFrontEnd.cpp`, `mclib/campaign_mod_catalogue.h`) | No | `"campaign"` mods are listed as campaigns under **New Campaign**. `"dependency"` mods (for example the compatibility bases) are mounted automatically when a campaign that lists them in `dependencies` is selected. A mod without `type: "campaign"` and without a `campaign` key is an add-on the player turns on in the mod rows of the game rules dialog; `"hidden": true` keeps a mod out of that list |
| `description` | picker | No | Shown under the mod name in the add-on list |
| `dependencies` | engine (`ReadModJson`, `InitModSearchPaths`) | No | Array of other mod folder names to mount underneath this mod, in the order given |

If `mod.json` is entirely missing, the engine still works — it treats the folder name as the mod id; its dependencies then come only from `MC2_MOD_DEPS` (you'll see `[mod] no mod.json for '<name>'; folder name as id, deps from MC2_MOD_DEPS` on stdout).

## 3. Whole-file shadowing and priority

Priority, highest to lowest:

```
active mod  >  dependency[0]  >  dependency[1]  >  ...  >  base data/  >  FastFiles  >  CD
```

- The **active mod** (the one named by `MC2_ACTIVE_MOD`) always wins.
- Its declared `dependencies` are indexed next, in the order listed in `mod.json` — the first dependency in the array outranks the second, and so on.
- Anything none of those ship falls through to the base game's `data/` tree, then packed FastFiles, then (practically unreachable on a modern install) the original CD path.
- Indexing is **first-wins**: once a relative path (e.g. `data/objects/compbas.csv`) is claimed by a higher-priority layer, a lower-priority layer's file at the same path is simply never looked at. There is no field-level or line-level merging — if you want to change one row of a CSV, you ship the *entire* CSV.
- Matching is case-insensitive and backslash/forward-slash-insensitive (`NormalizeKey`, `mclib/vfs.cpp`).

The overlay is rebuilt on every mount (`InitModSearchPaths` re-reads `MC2_ACTIVE_MOD` and `MC2_MOD_DEPS` each time), which is how the in-game picker switches layers without a restart. Setting the variable in your shell only takes effect at the next `mc2.exe` start.

## 4. Setting `MC2_ACTIVE_MOD`

### Option A — PowerShell (manual / scripting)

```powershell
cd <path-to-your-game-folder>
$env:MC2_ACTIVE_MOD = "my-cool-mod"
.\mc2.exe
```

To go back to the base game in the same shell:

```powershell
Remove-Item Env:MC2_ACTIVE_MOD
.\mc2.exe
```

The shell variable is read when `mc2.exe` starts (and again on each mount); changing it in your shell while `mc2.exe` is already running does nothing, so restart the process.

### Option B — the in-game picker (recommended for players)

`mc2.exe` scans `<install>/mods/*/mod.json` (`GuiRuntime/PlayerFrontEnd.cpp`) and lists the campaign mods under **New Campaign** next to the stock campaign. Picking one mounts the mod and its dependencies and sets `MC2_ACTIVE_MOD` for the session; `type: "dependency"` mods are mounted as the base a campaign asks for and are not listed. Add-ons (mods that are not campaigns) are switched on in the mod rows of the game rules dialog.

Drop your mod folder into `<game-folder>/mods/`, run `mc2.exe`, and pick it from **New Campaign**.

## 5. Packaging and installing with `mc2mod.py`

`tools/mc2mod/mc2mod.py` is the packager/installer for sharing a mod as a single file.

```powershell
# Pack a mod project directory into <id>-<version>.mc2mod (zip)
py -3 tools/mc2mod/mc2mod.py pack <mod-dir> --out <output-dir>

# Verify a package's integrity (re-hashes every member against its manifest)
py -3 tools/mc2mod/mc2mod.py verify-lite <package>.mc2mod

# Install into a deploy directory: extracts to <deploy>/mods/<id>/,
# writes <deploy>/mods/<id>/.install-receipt.json
py -3 tools/mc2mod/mc2mod.py install <package>.mc2mod --deploy <your-deploy-dir>

# Uninstall (uses the install receipt as ground truth; refuses if files were
# hand-edited since install unless you pass --force)
py -3 tools/mc2mod/mc2mod.py uninstall <id> --deploy <your-deploy-dir> [--force]
```

**`install` refuses to write into the project's canonical dev deploy roots** (the maintainers' own dev installs, hard-coded as `_CANONICAL_DEPLOY_ROOTS` in `tools/mc2mod/mc2mod.py`). This is a safety rail for this repository's own development lanes, not a general restriction — **point `--deploy` at your own copy of the game folder** (wherever you personally extracted/installed it) and it will work normally. If you get `ERROR: refusing to install into canonical deploy root`, you've pointed `--deploy` at one of those dev installs; use a different folder.

`version` in `mod.json` is optional and defaults to `"0.0.0"` if omitted — the package filename becomes `<id>-<version>.mc2mod`.

## 6. Diagnostics

| Env var | Values | Effect |
|---|---|---|
| `MC2_LOG_FILE_RESOLVE` | unset/empty = off; `1` = level-1 stdout tags; `2` = level-1 + JSONL trace file; any other non-numeric value is treated as `1` for backward compatibility | Prints `[mod] ...` lines: load order, per-layer file counts, and `[mod-dup]` lines whenever two mounted layers ship the same relative path (loser is named) |
| `MC2_RESOLVE_TRACE_FILE` | file path | Only consulted when `MC2_LOG_FILE_RESOLVE=2`. Appends one JSON line per file-resolution attempt: `{"key", "req", "layer", "path", "shadowed"}` where `layer` is one of `mod:<id>`, `base-loose`, `base-strip`, `fastfile`, `cd`, or `MISS` |
| `MC2_REBUILD_MOD_CACHE` | any non-empty value | Forces a fresh directory scan instead of trusting `mods/<id>/.modindex-cache` |

### The index cache

Each mod layer gets a cache file at `mods/<id>/.modindex-cache` (`mclib/vfs.cpp`, `TryLoadModCache`) so a repeat launch does one sequential file read instead of rescanning the whole tree. The cache stores a validity signature (the count of non-dot files and the newest modification time over every file and directory under `data/`, from one recursive walk), recomputed and compared on load. Adding, removing, renaming or editing a file at any depth therefore rebuilds the index on the next launch (`mclib/mod_cache_sig.h`).

If your mod still isn't picking up a change (for example a tool that restores old modification times), force a rebuild:

```powershell
$env:MC2_REBUILD_MOD_CACHE = "1"
$env:MC2_LOG_FILE_RESOLVE = "1"
.\mc2.exe
Remove-Item Env:MC2_REBUILD_MOD_CACHE
```

Watch stdout for `[mod-cache] hit modid='...'` (cache was trusted) vs no such line (fresh scan ran) and for `[mod] [1/N] active '<id>': <count> files` to confirm your file count looks right.

## 7. Hard boundary: only `data/` is moddable

The overlay mechanism only indexes `mods/<id>/data/` and only shadows paths under the base game's `data/` tree. **`shaders/` and the `mc2.exe` binary itself are not moddable through this system** — there is no shader- or code-overlay path. If your idea requires changing a shader or engine behavior, that's engine-source modding (see [`docs/modding-guide.md`](../../modding-guide.md)), which needs a full rebuild and cannot ship as a `.mc2mod` package.

## 8. What's next

See [`mechanism-map.md`](mechanism-map.md) in this same folder for a verified reference table of every specific data-modding mechanism (weapons, mechs, buildings/trees, etc.) with exact source-file anchors — use it to find the entry point for whatever you're trying to change, then check the worked examples alongside this chapter for step-by-step walkthroughs.

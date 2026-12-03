<!-- doc-status: current | reviewed:2026-12-03 -->
# Example Mod — Add a Weapon (Fill an Undefined `compbas.csv` Row)

> **AVAILABILITY**
> - **Works on:** this checkout. Every mechanism this doc relies on was re-checked against the code on 2026-12-03: the mod overlay in `mclib/vfs.cpp` (`InitModSearchPaths`) and `mclib/vfs_index.cpp` (`mc2::vfs::openRead`), `mclib/cmponent.cpp`'s `MasterComponent::loadMasterList`/`initEXCEL`, and `GameOS/gameos/MC2Strings.cpp`'s FIT-backed string catalog, including its mod-overlay text loading. This is a pure data-mod technique — no experimental engine feature is involved, no rebuild needed.
> - **Core env var:** `MC2_ACTIVE_MOD` — unset by default. Unset = base game, stock `compbas.csv` and stock strings apply.
> - **Diagnostics env vars:** `MC2_LOG_FILE_RESOLVE` (0/1/2, default 0 = off), `MC2_REBUILD_MOD_CACHE` (any value = force rebuild, default off). The old string-catalog trace switches `MC2_STRINGS_TRACE` and `MC2_LOG_STRINGS` are retired and no longer produce a log. See [§6 Troubleshooting](#6-troubleshooting).
> - **No build required.** Whole-file CSV shadow + one small additional string-override FIT file. You never touch `shaders/` or C++ source, and you never touch the `mc2.exe` binary.
> - **`MC2_EQUIPMENT_ADD` / `MC2_UNIT_PROFILE_DATA`** exist in the gate table but are experimental and default off; this doc does not use them. See the note in [§4](#4-the-experimental-equipment-add-registry).

Before you start, read [Chapter 0 — Getting Started](../getting-started.md) (mod folder anatomy, `MC2_ACTIVE_MOD`, the in-game mod picker, `mc2mod.py` packaging, diagnostics) and skim the [Mechanism Map](../mechanism-map.md) rows for `compbas.csv` and the mod-overlay core. This doc assumes you already know what `mods/<id>/data/...` means. It's also worth skimming the sibling [`weapon-edit` example](../weapon-edit/README.md) — it covers *editing* an existing weapon's stats and has the full `compbas.csv` column-by-column reference; this doc covers *adding* a new one and focuses on the two things that are different: filling a free row, and the display-name trap.

## What you'll do

1. Fill row 63 of `compbas.csv` — currently `Type=undefined`, i.e. a free/unused master-component slot — with a new light energy weapon, "Prototype Needle Laser".
2. Ship a small string-override FIT file that gives it a real in-game display name and abbreviation instead of the stock placeholder text "undefined" — a `String` block alone is enough on current builds; the `LegacyTextAlias` blocks in the shipped payload are optional. See [§2](#2-the-display-name-wall--and-the-data-only-way-through-it).
3. Verify both pieces load, using the engine's `[mod]` / `[mod-hit]` resolve lines and, ideally, equipping the weapon on a mech.

## 1. Why a "free row" instead of a new row

`compbas.csv` is the master component/weapon table, loaded by `MasterComponent::loadMasterList` (`mclib/cmponent.cpp`) into a **fixed-size 255-row array** — the row count is hard-coded `255` at the call sites (`code/logisticsdata_init.cpp`, `code/mission_init.cpp`, `code/saveload.cpp`), not read from the file. `initEXCEL` (same file) parses each line positionally with `strtok(..., ",")`, and elsewhere in the engine components are looked up by **direct array index** on `masterID` — e.g. `MasterComponent::masterList[inventory[curItem].masterID]` (many call sites in `code/gvehicl.cpp` and `code/gameobj.cpp`). That means:

- You cannot add a 256th row — there is no row 256.
- The row's position in the file **must equal** its own `masterID` value in column 0, or every other system that indexes `masterList[masterID]` reads the wrong component.
- "Adding" a weapon means finding a row whose `Type` column already reads `undefined` and filling it in — which is exactly what the stock game's own unused-slot rows are for.

The `Type` field is checked before anything else is parsed. The literal `undefined` is deliberately *not* one of the strings in `ComponentFormString[]`, so for a free row `initEXCEL` returns -1, and `loadMasterList` then calls `masterList[i].init()` to reset that row to the sentinel state (`masterID` -1, empty name). The rest of the row is never read. Filling the row with a real `Type` such as `EnergyWeapon` is what makes it a live component.

Row 63 in the stock table is expected to be such a free slot (the stock table is not part of this repository, so this was not re-checked on 2026-12-03):

```
63,undefined,undefined,0,na,na,0,na,0,0,0,0,0,0,0,0,0,0,0,na,0,0,0,0,0,32063,34063
```

This example fills it in as an `EnergyWeapon`:

```
63,EnergyWeapon,Prototype Needle Laser,1,3.50,2.00,1.00,1.50,55.09,1200,short,No,Yes,Yes,Yes,Yes,Yes,No,No,0,0,12,0,MCL_MC_Laser.tga,MCL_MC_Laser,32063,34063,1,1
```

That's `masterID=63` (unchanged position), `Type=EnergyWeapon`, 1 critical slot, 3.50s recycle, 2.00 heat, 1.00 ton, 1.50 damage/shot, `short` range, mountable everywhere except head, `Special FX ID=12` (reused from the stock `Laser` row — it binds to an *existing* `effects.csv` entry so this mod doesn't need to add new visual-effect data; see [Related mechanisms](#6-related-mechanisms-not-covered-here)), no ammo, and stock `Laser` icon art reused (`MCL_MC_Laser.tga`) since this tutorial doesn't ship new icon textures. Column layout, full field-by-field mapping, and the `Name`-column rules (column 2 is only a fallback; the string table wins) are all covered in the [`weapon-edit` example's column table](../weapon-edit/README.md#1-why-the-whole-file-and-where-the-truth-column-names-come-from) — not repeated here.

One more trap worth calling out here: the CSV header (row 1 of `compbas.csv`) names the last two columns of that line `String Index` (`32063`) and `Mechlipidia String` (`34063`). Neither one is read by `initEXCEL` — the parser's `strtok` walk in `initEXCEL` stops after `Ammo Master ID` (column 22) for this component form and never reaches columns 25/26 at all. The actual rename mechanism (§2 below) is computed purely from `masterID` (`COMPONENT_NAME_START+masterID` / `COMPONENT_ABBR_START+masterID` = `32063`/`33063`), not read from either of these columns. `String Index`'s value happens to equal `32063` by convention (it matches what the engine *would* compute anyway), but it's decorative — the engine never looks at it. `Mechlipidia String`'s `34063` is likewise unused by anything in this tutorial's chain and is left untouched. Don't confuse it with `33063` (the abbreviation legacyId) — they're unrelated numbers in unrelated systems.

**Stock reference used:** a 256-line stock `compbas.csv` (1 header + 255 data rows) that is not part of this repository — a real install packs it into a FastFile. If your install's table differs, diff against your own extracted copy.

## 2. The display-name wall — and the data-only way through it

The in-game name and abbreviation come from string resources `32000+masterID` / `33000+masterID` (`COMPONENT_NAME_START`/`COMPONENT_ABBR_START` in `mclib/cmponent.cpp`), read via `cLoadString` right when the row is parsed:

```cpp
masterID = atoi(field);
cLoadString(COMPONENT_NAME_START+masterID, name, MAXLEN_COMPONENT_NAME);
cLoadString(COMPONENT_ABBR_START+masterID, abbreviation, MAXLEN_COMPONENT_ABBREV);
```

`cLoadString` (`mclib/utilities.h`) → `gos_GetResourceString` (`GameOS/gameos/gameos_res.cpp`) → `MC2Strings::GetByLegacyId(32063)` (and `33063` for the abbreviation).

### The `Name` column is a fallback

After the string lookup, `initEXCEL` reads the CSV `Name` column. If the name slot has no usable text (blank, `undefined`, or a missing-string placeholder), the CSV name is used; and if the abbreviation slot is a placeholder too, the abbreviation falls back to the name. For a free row such as 63 the stock string slot is a placeholder, so **the CSV name `Prototype Needle Laser` would already show up even without any string file.** The string override below is still worth shipping when you want a distinct short abbreviation for the HUD weapon list, localized text, or a name that does not depend on the fallback. (For a row whose string slot already has real text, such as the stock PPC, the string wins and the CSV name is ignored; see the [`weapon-edit` example](../weapon-edit/README.md).)

### How a `String{}` override reaches the lookup

`GameOS/gameos/MC2Strings.cpp` builds an in-memory string catalog once per process (`MC2Strings::Load()`). It scans the base `data/defs/text/en_us/` directory, snapshots those entries as the stock aliases, and then loads every `.fit` file that an active mod ships under the same path (via `EnumerateModFitFiles`, sorted by file name); `LoadModFits()` re-runs that step once the mod index exists (called from `code/mechcmd2.cpp`).

`GetByLegacyId()` (`LookupLegacy`) checks a separate **alias** table first and only falls through to the plain `legacyId` table when no alias gives non-empty text. The base game ships alias files (`data/defs/text/en_us/mechlopedia_text_bridge.fit` and `mechlopedia_legacy_aliases.fit`) that point stock `undefined` component slots at placeholder text, so on older builds a bare `String{}` override lost silently to that alias.

On current builds `StoreStringRecord` handles this: when a mod's `String{}` has a `legacyId`, a non-`mc2res` `source` and non-placeholder text, it erases a stock alias that points at an `undefined` placeholder, and it also replaces a placeholder entry in the plain `legacyId` table. So **a plain `String{}` block is sufficient** for free rows. The `LegacyTextAlias` blocks in this folder's payload redirect the same legacyIds to the mod's own keys; they are optional and harmless (aliases are last-write-wins, `StoreLegacyAlias`, and the mod's file loads after the base scan), and they remain the right tool if you want to redirect a legacyId whose stock text is real rather than a placeholder.

This mod's override file, `mod/data/defs/text/en_us/weapon_add_strings.fit`:

```
String {
    key = "mod.weapon-add.component.63.name"
    text = "Prototype Needle Laser"
    legacyId = 32063
    source = "mod:weapon-add"
}

LegacyTextAlias {
    legacyId = 32063
    textKey = "mod.weapon-add.component.63.name"
}

String {
    key = "mod.weapon-add.component.63.abbrev"
    text = "P.Needle"
    legacyId = 33063
    source = "mod:weapon-add"
}

LegacyTextAlias {
    legacyId = 33063
    textKey = "mod.weapon-add.component.63.abbrev"
}
```

Syntax rules that matter and are easy to get wrong (see the block parser and `StoreStringRecord` in `MC2Strings.cpp`):

- `key` must be **globally unique** across the entire string catalog (the first `key` wins if duplicated) — hence the `mod.weapon-add.` prefix. Two mods both using a generic key like `"my_weapon_name"` would silently collide.
- `LegacyTextAlias` blocks only read `legacyId` and `textKey`; a `source` field on that block type is parsed by nothing and has no effect.
- The `String{}` block's `source` must not be `"mc2res"` (the placeholder-override rule skips `mc2res` sources), and its `text` must not itself be a placeholder such as `undefined`. Use a value like `"mod:<id>"`.

## 3. The payload in this folder

```
mod/
  mod.json
  data/
    objects/
      compbas.csv                          <- whole-file shadow, row 63 filled in
    defs/
      text/
        en_us/
          weapon_add_strings.fit           <- additive string override for legacyId 32063/33063
```

`mod/mod.json`:

```json
{
    "id": "weapon-add",
    "name": "Example Mod: Add a Weapon",
    "type": "campaign",
    "description": "Tutorial mod that fills an undefined compbas.csv row with a new weapon and renames it via a string-override FIT file.",
    "version": "1.0.0",
    "dependencies": []
}
```

## 4. The experimental Equipment ADD registry

The gate table also carries `MC2_EQUIPMENT_ADD` and `MC2_UNIT_PROFILE_DATA` (both default off, experimental) for a registry that is meant to lift the fixed-255-row cap. This example does not depend on them and does not use them: with both gates off the behaviour is stock-identical, and filling an `undefined` row (this doc) is the supported way to add a weapon.

## 5. Install it into your own game folder

**Do not point this at the engine developers' own deploy folders** — `mc2mod.py install` refuses those anyway ([Chapter 0 §5](../getting-started.md#5-packaging-and-installing-with-mc2modpy)). Use your own copy of the game.

### Option A — copy the folder directly (fastest for iterating)

```powershell
Copy-Item -Recurse "<this-repo>\docs\modding\examples\weapon-add\mod" "<your-game-folder>\mods\weapon-add"
```

### Option B — package + install with `mc2mod.py`

```powershell
cd <this-repo>
py -3 tools\mc2mod\mc2mod.py pack docs\modding\examples\weapon-add\mod --out .\dist
py -3 tools\mc2mod\mc2mod.py verify-lite .\dist\weapon-add-1.0.0.mc2mod
py -3 tools\mc2mod\mc2mod.py install .\dist\weapon-add-1.0.0.mc2mod --deploy "<your-game-folder>"
```

### Activate

```powershell
cd <your-game-folder>
$env:MC2_ACTIVE_MOD = "weapon-add"
.\mc2.exe
```

Or start `mc2.exe` normally: this mod's `type` is `campaign`, so it appears under **New Campaign** in the main menu, and the Game Rules dialog that follows starts it with the mod mounted (the choice is stored as `ActiveMod` in `options.cfg`).

### What you should see

This is a data-catalog change, not a mech loadout change — filling row 63 makes `masterID` 63 a valid, named `EnergyWeapon` in the master table, but nothing in the stock game *equips* it on any mech by default (that's a separate mechanism — appending an inventory-row block to a chassis CSV like `atlas.csv`, xref'd by `masterID`; see the [Mechanism Map's Mechs section](../mechanism-map.md#mechs) — out of scope here). The honest "did it work" check for this doc is the engine's resolve diagnostics plus equipping the weapon, not a screenshot of the catalog:

1. **Confirm the mod's files were resolved.** Set `MC2_LOG_FILE_RESOLVE=1` and launch. Watch stdout for:
   - `[mod] [1/N] active 'weapon-add': 3 files`
   - A `[mod-hit]` line for `data/objects/compbas.csv` naming the `weapon-add` owner
   - A `[mod-hit]` line for `data/defs/text/en_us/weapon_add_strings.fit` naming the `weapon-add` owner

2. **Confirm the name and abbreviation text.** The string catalog no longer writes a trace log (`MC2_STRINGS_TRACE` / `MC2_LOG_STRINGS` are retired, and `mc2-strings.log` is not produced). The structural facts are checkable in the source: mod FITs load strictly after the base-directory scan in `MC2Strings::Load()`, and `StoreStringRecord` lets a mod's real text beat the stock placeholder alias. If a syntax error stops the file parsing, the symptom is the weapon showing the CSV name (or `undefined` if the CSV name is also a placeholder) instead of the string-file text.

3. **See it in-game.** Row 63 isn't equipped on any mech by default (see above), so the most certain way to see the name rendered is to equip the weapon on a mech, as described in [§7](#7-related-mechanisms-not-covered-here), and open the mechbay or the in-mission weapon list (which prints the abbreviation).

Check 1 is independent of any specific mission or mech and does not require finding row 63 mounted on anything.

## 6. Troubleshooting

| Symptom | Likely cause | Fix |
|---|---|---|
| No `[mod]` lines at all in stdout | Mod not active | Confirm `mods/weapon-add/mod.json` exists and that the mod is selected in the in-game picker or `MC2_ACTIVE_MOD=weapon-add` is set (must match `mod.json`'s `id`, or the folder name if `mod.json` is missing) |
| `[mod]` lines appear but `compbas.csv` doesn't resolve to the `weapon-add` owner | Stale mod index cache | `$env:MC2_REBUILD_MOD_CACHE = "1"` then relaunch — see [Chapter 0's index cache section](../getting-started.md#the-index-cache) |
| Game crashes or components look wildly wrong on load | Row count mismatch, or a row corrupted while editing | Your `compbas.csv` must have exactly 1 header line + 255 data rows, comma-delimited. Diff your file against the one shipped in this folder — only row 63 (line 65) should differ |
| Row shows the CSV name but not your abbreviation (or still shows "undefined") | The string FIT did not parse or did not load: stray character before `{`, unbalanced quotes, wrong folder or locale (`data/defs/text/en_us/`), or a `source` of `"mc2res"` or placeholder `text` | Fix the FIT syntax and path, keep `source = "mod:<id>"`, and keep the `LegacyTextAlias` redirects as a belt-and-braces measure |
| Weapon still shows the old text in-game after the file looks right | You're looking at a UI surface that doesn't call `cLoadString(32063, ...)`, or a previous session's data | Restart `mc2.exe`; `MC2Strings::Load()` is cached for the life of the process |

## 7. Related mechanisms (not covered here)

- **Weapon → visual effect binding** (`Special FX ID` → `effects.csv`) — this mod reuses an existing effect (ID `12`, the stock `Laser`'s trail/flare/hit effect) rather than adding a new one. See [Part 1 of `gosfx-modder-dropin-path.md`](../../../gosfx-modder-dropin-path.md#part-1--binding-works-today-csv-only) for the full chain if you want a custom effect instead.
- **Editing an existing weapon's stats** (rather than filling a free row) — see the sibling [`weapon-edit` example](../weapon-edit/README.md), including the full `compbas.csv` column reference table.
- **Equipping the new weapon on a mech** — requires appending a 97-row variant inventory block to a chassis CSV (e.g. `data/objects/atlas.csv`), cross-referenced by `masterID` in `BattleMech::initFromChassis` (`code/mech_loadout.cpp`: row `26 + 97*variantNum + curItem`, column 5). See the [Mechanism Map's Mechs section](../mechanism-map.md#mechs). Not covered in this doc.
- **The experimental `MC2_EQUIPMENT_ADD` registry** that aims to remove the fixed-255-row limitation — see [§4](#4-the-experimental-equipment-add-registry). It is default off and not needed here.

## Validator output (run against this folder's payload)

```
$ py -3 tools/mc2mod/mc2mod.py pack docs/modding/examples/weapon-add/mod --out <tmp>
pack: <tmp>/weapon-add-1.0.0.mc2mod
  id=weapon-add  version=1.0.0  files=3  sha256=a89c1d5266fb511366b7a1a907ccb6383f92e650c3638d2178be75e07e60a518

$ py -3 tools/mc2mod/mc2mod.py verify-lite <tmp>/weapon-add-1.0.0.mc2mod
verify-lite PASS: id=weapon-add  version=1.0.0  files=3  pkg_sha256=a89c1d5266fb511366b7a1a907ccb6383f92e650c3638d2178be75e07e60a518
```

Note: on this checkout the outer package `sha256` is reproducible — `pack` pins zip member timestamps and permissions (`_write_zip_member` / `_REPRO_ZIP_DATE` in `tools/mc2mod/mc2mod.py`), so packing this exact payload always yields the value above. (Older `mc2mod.py` versions carried wall-clock/mtime timestamps in the zip container, which made the outer hash differ run-to-run; that has since been fixed.) `verify-lite PASS` remains the integrity verdict either way.

Also confirmed with `tools/mod_install/resolver.py` (the offline replica of the resolution ladder in `mclib/vfs.cpp` / `mclib/vfs_index.cpp`) against a synthetic deploy tree with this mod installed and `active_mod="weapon-add"`:

```
data/objects/compbas.csv                    -> layer 'mod:weapon-add'
data/defs/text/en_us/weapon_add_strings.fit -> layer 'mod:weapon-add'
data/objects/effects.csv (not shipped)      -> layer 'MISS' (expected — falls through to base game in a real deploy)
```

Both payload files resolve to the mod layer, exactly as the whole-file-shadow mechanism promises.

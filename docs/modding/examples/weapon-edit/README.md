<!-- doc-status: current | reviewed:2026-12-08 -->
# Edit a weapon's stats

This example doubles the damage of the stock PPC. The mod ships one file, a copy of the weapon table `data/objects/compbas.csv` with one number changed. Use it when you want to rebalance a weapon the game already has; nothing else in the game changes.

TODO(screenshot): a PPC hit in mission 1 with the mod on, from a low camera angle, with the target's armour readout showing the larger damage.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed. `<game>` below is its folder |
| A source checkout | This repository. The example folders under `docs/modding/examples/` are not in the modkit |
| Python | 3.14 or newer (`py -3 --version`) |
| Where to run | Repository commands: a Command Prompt at the repository root. Game commands: a Command Prompt in `<game>` |

## Concepts

- **Whole-file shadowing.** A file in a mod replaces the stock file with the same path, whole ([getting-started.md](../getting-started.md#3-whole-file-shadowing-and-priority)). To change one value in `compbas.csv` you ship all of `compbas.csv`.
- **The component table.** `compbas.csv` holds every weapon, ammo box and piece of equipment, one row each. It is read by position, so the row order and the column order must stay as they are.
- **Strings win over the `Name` column.** A weapon's display name comes from the string table, not from this file. Changing `Name` does not rename the PPC.

## Walkthrough

### 1. Find the row

The stock table is in the game's packed data, `paks/stock.mc2pak`. Extract it with the how-to helper:

```
py -3 docs/howto/examples/add-a-mission/extract_stock.py <game> work data/objects/compbas.csv
```

It writes `work/data/objects/compbas.csv`: 1 header line and 255 rows, numbered 0 to 254. Row `N` is on file line `N + 2`. The PPC is row 145, on line 147:

```
145,EnergyWeapon,PPC,3,6.67,10.00,6.00,7.00,441.04,5700,medium,No,Yes,Yes,Yes,Yes,Yes,No,No,0,0,4,0,MCL_MC_PPC.tga,MCL_MC_PPC,32145,34145,1,3
```

The eighth field (column 7, counted from 0) is `Damage`: `7.00`.

### 2. Change one value

The mod's copy, `mod/data/objects/compbas.csv`, is the stock file with that one field set to `14.00`:

```
145,EnergyWeapon,PPC,3,6.67,10.00,6.00,14.00,441.04,5700,medium,No,Yes,Yes,Yes,Yes,Yes,No,No,0,0,4,0,MCL_MC_PPC.tga,MCL_MC_PPC,32145,34145,1,3
```

To make your own edit, change the extracted file the same way and save it with the same line endings.

### 3. Lay out the mod

The finished mod is in `docs/modding/examples/weapon-edit/mod/`:

```
mod/
  mod.json
  data/
    objects/
      compbas.csv
```

`mod/mod.json`:

```json
{
  "id": "weapon-edit-example",
  "name": "Weapon Edit Example (Double PPC Damage)",
  "type": "campaign",
  "description": "Tutorial mod: doubles the PPC's Damage column in compbas.csv (7.00 -> 14.00). Whole-file shadow of data/objects/compbas.csv, otherwise byte-identical to stock.",
  "dependencies": []
}
```

### 4. Install it

Copy the folder into the game, named after the mod's `id`:

```
xcopy /e /i /y docs\modding\examples\weapon-edit\mod <game>\mods\weapon-edit-example
```

Or pack it and install the package (see [getting-started.md](../getting-started.md#5-packaging-and-installing-with-mc2modpy)):

```
py -3 tools/mc2mod/mc2mod.py pack docs/modding/examples/weapon-edit/mod --out work
py -3 tools/mc2mod/mc2mod.py install work/weapon-edit-example-0.0.0.mc2mod --deploy <game>
```

`pack` prints `id=weapon-edit-example  version=0.0.0  files=2  sha256=8a7c56aa151917b438cf6d56c6285b4972c759acc5169c6859a7ade4fc59c4c3`. Packing is reproducible, so the same folder always gives that hash.

### 5. Start the game with the mod

In a Command Prompt in `<game>`:

```
set MC2_ACTIVE_MOD=weapon-edit-example
mc2.exe
```

Then play any mission in which a mech carries a PPC.

## How it works

`MasterComponent::loadMasterList` (`mclib/cmponent.cpp`) opens `data/objects/compbas.csv` through the mod layers, skips the header and reads exactly 255 rows into a fixed table. The size comes from the callers (`code/logisticsdata_init.cpp`, `code/mission_init.cpp`, `code/saveload.cpp`), not from the file. `MasterComponent::initEXCEL` splits each row on commas and reads the fields in order:

| Column | Header text | Read as |
|---|---|---|
| 0 | `Component Table` | the row number; it must equal the row's position |
| 1 | `Type` | the form: `EnergyWeapon`, `BallisticWeapon`, `MissileWeapon`, `Ammo` and so on; `undefined` marks a free row |
| 2 | `Name` | the display name, used only when the string slot has no real text |
| 3 | `crit hits` | slots the item takes |
| 4 | `Recycle (if ammo = #shots)` | seconds between shots (shots per ton for ammo) |
| 5 | `Heat` | heat per shot |
| 6 | `Weight` | tons |
| 7 | `Damage (if ammo = explosive dam)` | damage per shot |
| 8 | `BR` | the component's `CV` value |
| 9 | `RP` | resource-point cost |
| 10 | `Range` | `short`, `medium`, `long` or `0` |
| 11-18 | `Location Head` ... `Location RL` | `No`, `Yes` or a slot count per body location |
| 19 | `Missile type (0=Energy,1=Ballistic,LRM,ST,SRM)` | ammo kind |
| 20 | `Fields (1=streak,2=inferno,4=LBX,8=Artillery)` | flags |
| 21 | `Special FX ID` | row in `data/objects/effects.csv` |
| 22 | `Ammo Master ID` | row of the ammo this weapon uses |
| 23-28 | `Logistics Icon 1` ... `Icon Y` | not read by `initEXCEL` |

The display name and abbreviation come from string ids `32000 + row` and `33000 + row` (`COMPONENT_NAME_START`, `COMPONENT_ABBR_START`).

## Check it worked

Start the game with the log on:

```
set MC2_ACTIVE_MOD=weapon-edit-example
set MC2_LOG=1
set MC2_DEV=1
set MC2_LOG_FILE_RESOLVE=1
mc2.exe >stderr.log 2>&1
```

Without `MC2_LOG` the game discards its log output. After you reach a mission, `stderr.log` has:

```
[mod] [1/<n>] active 'weapon-edit-example': 1 files
[mod-hit] [weapon-edit-example] data/objects/compbas.csv -> <the file under mods\weapon-edit-example>
```

In a fight, a PPC hit takes about twice the armour it takes without the mod. The ER PPC and Clan ER PPC are other rows and are unchanged.

## Best practices

**Do**
- Start from the stock file you extracted, so your copy has all 255 rows.
- Keep the folder name in `mods/` equal to the `id` in `mod.json`.

**Don't**
- Don't add, remove or reorder rows; every other system finds a component by its row number.
- Don't edit the `Name` column to rename a stock weapon; ship a string file instead ([add-a-weapon.md](../../../howto/add-a-weapon.md)).

**Debugging**
- No `[mod]` lines at all: `MC2_LOG` was not set, or the output was not redirected.
- No `[mod-hit]` line for `compbas.csv`: the folder name or path is wrong. After changing files in a mod that was loaded before, start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1`.
- Wrong stats on many weapons: a row was lost or split. Compare your file with the extracted stock file; only the lines you meant to change should differ.

## Limits

- The table has exactly 255 rows. A new weapon has to take over a free row ([weapon-add](../weapon-add/README.md)).
- Two mods that both ship `compbas.csv` do not combine; the higher-priority one wins whole.
- `mod.json` says `"type": "campaign"` but the mod has no campaign file, so the game's menus do not list it. Start it with `MC2_ACTIVE_MOD`.

## Verification

- `pack` and `verify-lite` were run on this folder on 2026-12-08 and gave the hash above; `install` and `uninstall` were run into a scratch folder.
- The payload was compared with `compbas.csv` from `paks/stock.mc2pak` of a current install: only row 145, column 7 differs.
- Not run: the game with this mod. The in-game result is read from the code.

## Related

- First time? Start with [add-a-weapon.md](../../../howto/add-a-weapon.md): the same table, a full worked mod, and it was loaded in the game. This page is the smallest possible edit.
- [weapon-add](../weapon-add/README.md): fill a free row with a new weapon.
- [Part 1 of gosfx-modder-dropin-path.md](../../../gosfx-modder-dropin-path.md#part-1--binding-works-today-csv-only): how `Special FX ID` picks a weapon's look.
- [mechanism-map.md](../mechanism-map.md#weapons--equipment-compbascsv): the `compbas.csv` entry points.

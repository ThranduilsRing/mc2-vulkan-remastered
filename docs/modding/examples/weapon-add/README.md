<!-- doc-status: current | reviewed:2026-12-08 -->
# Add a weapon in a free row

This example adds a new light energy weapon, the "Prototype Needle Laser", to the game's weapon table. It fills the free row 63 of `data/objects/compbas.csv` and ships a small string file that gives the weapon its name and short name. Use it to see the two pieces every new weapon needs: a row in the table and its strings.

TODO(screenshot): the mech lab with the Prototype Needle Laser in a mech's loadout, its name and short name visible.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed. `<game>` below is its folder |
| A source checkout | This repository. The example folders under `docs/modding/examples/` are not in the modkit |
| Python | 3.14 or newer (`py -3 --version`) |
| Where to run | Repository commands: a Command Prompt at the repository root. Game commands: a Command Prompt in `<game>` |

## Concepts

- **The table has a fixed size.** `compbas.csv` has exactly 255 rows and cannot grow. Free rows have `Type` set to `undefined`; a new weapon takes one over. The full column list is in [weapon-edit](../weapon-edit/README.md#how-it-works).
- **Whole-file shadowing.** The mod ships the whole table: the stock rows plus yours ([getting-started.md](../getting-started.md#3-whole-file-shadowing-and-priority)).
- **Strings by id.** The game shows the string with id `32000 + row` as the name and `33000 + row` as the short name. A mod adds them in a FIT string file under `data/defs/text/en_us/`.

## Walkthrough

### 1. Pick a free row

Extract the stock table from `paks/stock.mc2pak`:

```
py -3 docs/howto/examples/add-a-mission/extract_stock.py <game> work data/objects/compbas.csv
```

Row `N` sits on file line `N + 2`. Row 63, on line 65 of `work/data/objects/compbas.csv`, is free:

```
63,undefined,undefined,0,na,na,0,na,0,0,0,0,0,0,0,0,0,0,0,na,0,0,0,0,0,32063,34063
```

### 2. Fill the row

The mod's `mod/data/objects/compbas.csv` is the stock file with line 65 replaced:

```
63,EnergyWeapon,Prototype Needle Laser,1,3.50,2.00,1.00,1.50,55.09,1200,short,No,Yes,Yes,Yes,Yes,Yes,No,No,0,0,12,0,MCL_MC_Laser.tga,MCL_MC_Laser,32063,34063,1,1
```

That is an `EnergyWeapon` taking 1 slot, 3.50 s between shots, 2.00 heat, 1.00 ton, 1.50 damage, `short` range, mountable everywhere except the head. `Special FX ID` 12 reuses a stock laser effect and the icon columns reuse the stock laser icon, so the mod needs no new art. The first field must stay `63`: other systems find a component by its row number.

### 3. Name it

`mod/data/defs/text/en_us/weapon_add_strings.fit` holds the strings. The part the game uses:

```
String {
    key = "mod.weapon-add.component.63.name"
    text = "Prototype Needle Laser"
    legacyId = 32063
    source = "mod:weapon-add"
}
...
String {
    key = "mod.weapon-add.component.63.abbrev"
    text = "P.Needle"
    legacyId = 33063
    source = "mod:weapon-add"
}
```

The file also has a `LegacyTextAlias` block after each `String` block. They are not needed (see "How it works") and do no harm.

### 4. Lay out the mod

```
mod/
  mod.json
  data/
    objects/
      compbas.csv
    defs/
      text/
        en_us/
          weapon_add_strings.fit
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

### 5. Install it and start the game

```
xcopy /e /i /y docs\modding\examples\weapon-add\mod <game>\mods\weapon-add
```

Or pack and install it: `pack` prints `id=weapon-add  version=1.0.0  files=3  sha256=a89c1d5266fb511366b7a1a907ccb6383f92e650c3638d2178be75e07e60a518`.

```
py -3 tools/mc2mod/mc2mod.py pack docs/modding/examples/weapon-add/mod --out work
py -3 tools/mc2mod/mc2mod.py install work/weapon-add-1.0.0.mc2mod --deploy <game>
```

Then, in a Command Prompt in `<game>`:

```
set MC2_ACTIVE_MOD=weapon-add
mc2.exe
```

No stock mech carries row 63, so the weapon only shows once a loadout uses it. [add-a-mech.md](../../../howto/add-a-mech.md) shows how to give a variant a new weapon.

## How it works

- `MasterComponent::loadMasterList` (`mclib/cmponent.cpp`) reads the mod's `compbas.csv`. For each row `MasterComponent::initEXCEL` reads the `Type` first. `undefined` marks the slot empty; `EnergyWeapon` makes row 63 a live component.
- `initEXCEL` looks up the name and short name with `cLoadString(COMPONENT_NAME_START+masterID, ...)` and `cLoadString(COMPONENT_ABBR_START+masterID, ...)`, that is 32063 and 33063. The `String Index` and `Mechlipidia String` columns are not read. If the name slot has no real text, the `Name` column is used instead, so even without the string file the weapon would be called "Prototype Needle Laser".
- `MC2Strings::Load()` (`GameOS/gameos/MC2Strings.cpp`) reads the stock string files, then every `.fit` the mod ships under `data/defs/text/en_us/`, in file-name order. The stock files point 32063 and 33063 at a placeholder text. `StoreStringRecord` drops that placeholder when a mod string with the same `legacyId` has real text and a `source` other than `mc2res`. That is why a plain `String` block is enough.

## Check it worked

```
set MC2_ACTIVE_MOD=weapon-add
set MC2_LOG=1
set MC2_DEV=1
set MC2_LOG_FILE_RESOLVE=1
mc2.exe >stderr.log 2>&1
```

After the main menu, `stderr.log` has:

```
[mod] [1/<n>] active 'weapon-add': 2 files
[mod-hit] [weapon-add] data/objects/compbas.csv -> <the file under mods\weapon-add>
[mod-hit] [weapon-add] data/defs/text/en_us/weapon_add_strings.fit -> <the file under mods\weapon-add>
```

The 2 counts the files under `data/`; `mod.json` is not one of them.

The string catalog writes no log of its own. To see the name, equip the weapon on a variant and open the mech lab.

## Best practices

**Do**
- Check that the row you take reads `undefined` in your own stock table first.
- Give every string `key` a prefix of your mod's id; when two files use one key, the first one read keeps it.
- Use `source = "mod:<id>"` in each `String` block.

**Don't**
- Don't move rows or change the first field; components are found by row number.
- Don't set `source = "mc2res"` or a placeholder `text` such as `undefined`; the game then keeps the stock placeholder.

**Debugging**
- No `[mod-hit]` line for the string file: check the folder, `data/defs/text/en_us/`, and the `.fit` extension.
- The HUD shows the full name where `P.Needle` should be: the string file did not load, and the game fell back to the `Name` column for both. Look for unbalanced quotes or a stray character before `{`.
- Strings are read once per run; restart the game after editing them.

## Limits

- This mod and any other mod that ships `compbas.csv` (such as the how-to `howto-weapons`) replace each other whole. Use one at a time, or merge the rows into one table.
- `MC2_EQUIPMENT_ADD` and `MC2_UNIT_PROFILE_DATA` belong to a separate, default-off equipment system ([mechanism-map.md](../mechanism-map.md#equipment-add-and-unit-profile-data-gated)). This example does not use them.
- `mod.json` says `"type": "campaign"` but the mod has no campaign file, so the game's menus do not list it. Start it with `MC2_ACTIVE_MOD`.

## Verification

- `pack` and `verify-lite` were run on this folder on 2026-12-08 and gave the hash above.
- The payload was compared with `compbas.csv` from `paks/stock.mc2pak` of a current install: only row 63 differs, and row 63 is `undefined` in stock.
- The string rule was read in `GameOS/gameos/MC2Strings.cpp` (`StoreStringRecord`).
- Not run: the game with this mod. The name in the mech lab has not been seen.

## Related

- First time? Start with [add-a-weapon.md](../../../howto/add-a-weapon.md). It adds two weapons and an ammo row (rows 66 to 68) with `String` blocks only, and its mod was loaded in the game. This page uses row 63 and also shows the optional `LegacyTextAlias` blocks.
- [weapon-edit](../weapon-edit/README.md): change a stock weapon, with the full column list.
- [add-a-mech.md](../../../howto/add-a-mech.md): a variant that carries new weapons.
- [Part 1 of gosfx-modder-dropin-path.md](../../../gosfx-modder-dropin-path.md#part-1--binding-works-today-csv-only): give the weapon its own look.

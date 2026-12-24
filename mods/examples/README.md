# Try the example unit and equipment mods

These five small mods show the ways a mod can add or change units and weapons: a new weapon on a free component row, two dormant stock weapons made purchasable, a new spawnable mech variant, a variant written in the newer definition format, and a mod that is broken on purpose so the checker has something to catch. Each one is real data you can copy into a game and look at in the mech lab. They sit in `examples\mods\` in the game folder, outside `mods\`, so they never change a game until you copy one in.

TODO(screenshot): the mech lab component list with the Hot Medium Laser from `sample_equipment`, saved as `examples/mods/sample-equipment-mechlab.jpg`

## Requirements

| What | Version |
|---|---|
| MechCommander 2: Vulkan Remaster | a release that has `examples\mods\` in the game folder |
| Where you run the commands | a Command Prompt in the game folder, beside `mc2.exe` |
| `mc2_modlint` (optional) | built from source; not in the release (see [Check it worked](#check-it-worked)) |

## Concepts

- **The examples are switched on by name, not from the menu.** The **MODS** column of the Game Rules screen hides folders whose name starts with `sample_`, so use `MC2_ACTIVE_MOD`. See [Switching a mod on](../../docs/modding-guide.md#switching-a-mod-on).
- **Overlay or add.** A file in a mod replaces the game's file at the same path. A definition with a new id under a mod namespace (`sample:`) adds something; a definition under the reserved `core:` namespace changes stock content.
- **Some examples need switches.** Definitions under `data/defs/` are only read with the unit and equipment switches on. They are off by default, so stock data plays as shipped. See [Unit and equipment switches](../../docs/modding-guide.md#unit-and-equipment-switches).
- **Two variant examples, two paths.** `sample_new_variant` is the one that spawns. `sample_variant` only shows the format.

## The five mods

| Mod | What it shows | Set before `mc2.exe` |
|---|---|---|
| `sample_equipment` | A new weapon, `sample:hot_medium_laser`, filled into the free component row 40. It appears in the mech lab and can be bought. | `MC2_DEV=1`, `MC2_UNIT_PROFILE_DATA=1` and `MC2_EQUIPMENT_ADD=1` |
| `core_unlocks` | Two stock weapons that early missions never offer, the Clan Gauss Rifle (row 113) and the ER PPC (row 146), made purchasable in every mission. | `MC2_UNIT_PROFILE_DATA=1` |
| `sample_new_variant` | A fourth Atlas variant, `Atlas AS7-X Sampler`, with its own loadout, added by replacing `data/objects/atlas.csv` with a copy that has one more variant block. It appears in the mech bay and drops in missions. | nothing |
| `sample_variant` | A variant, `sample:atlas_laserboat`, written as a generated `unit.fit` definition. It needs `sample_equipment`. It does not spawn (see [Limits](#limits)). | `MC2_UNIT_PROFILE_DATA=1` and `MC2_UNIT_DEFINITION_SOURCE=generated` |
| `sample_bad_mod` | Definitions with faults on purpose, for the checker. Never switch it on in a game. | not loaded |

`sample_equipment` does not need `MC2_EQUIPMENT_DEFINITION_SOURCE`. That switch only changes the stats of existing stock weapons.

## Walkthrough

### 1. Copy the mod into mods

The game only mounts folders in `mods\`. From the game folder:

```bat
xcopy /E /I examples\mods\sample_equipment mods\sample_equipment
```

`sample_variant` lists `sample_equipment` as a dependency, so copy both to try it.

### 2. Look at what it changes

`sample_equipment` holds one definition, `data/defs/equipment/sample/hot_medium_laser/equipmentdef.fit`. Its `[Equipment]` block names the new weapon and claims row 40, a row the stock component table leaves empty:

```text
[Equipment]
st EquipmentId="sample:hot_medium_laser"
st DisplayName="Hot Medium Laser"
...
st Kind="Weapon"
st Tags="energy"
l LegacyMasterId=40
b Enabled=TRUE
f Heat=4.5
f Cost=2100.0
```

`core_unlocks` is smaller. `data/defs/equipment/core/er_ppc/equipmentdef.fit` only names a stock row and switches it on:

```text
[Equipment]
st EquipmentId="core:er_ppc"
st DisplayName="ER PPC"
st Kind="Weapon"
l LegacyMasterId=146
b Enabled=TRUE
```

### 3. Start the game with the mod and its switches

Set the switches from the table, make the mod active, and keep the output in a file (see [Run the game from a Command Prompt](../../docs/howto/README.md#before-you-start-read-this-once)):

```bat
set MC2_UNIT_PROFILE_DATA=1
set MC2_DEV=1
set MC2_EQUIPMENT_ADD=1
set MC2_ACTIVE_MOD=sample_equipment
set MC2_LOG=1
mc2.exe >stderr.log 2>&1
```

Start or load a campaign and open the mech lab. The Hot Medium Laser is in the component list.

### 4. Go back to stock

A `set` lasts only for that Command Prompt window. Close it, or clear the variables:

```bat
set MC2_ACTIVE_MOD=
set MC2_EQUIPMENT_ADD=
set MC2_DEV=
set MC2_UNIT_PROFILE_DATA=
```

## How it works

The game reads `id` and `dependencies` from `mod.json` and mounts the active mod above its dependencies and the base game. `sample_equipment/mod.json`:

```json
{
  "schema": "mc2-mod/1",
  "id": "sample_equipment",
  "name": "Sample Equipment - Hot Medium Laser",
  "version": "1.0.0",
  "author": "MC2 remaster examples",
  "type": "assets",
  "dependencies": [],
  "description": "Worked example: adds one new EquipmentDefinition, sample:hot_medium_laser - ..."
}
```

With the switches on, each example takes a different path through the weapon and unit tables:

- **Add on a free row** (`sample_equipment`). With `MC2_EQUIPMENT_ADD=1` the game scans the mods for `equipmentdef.fit` files whose `LegacyMasterId` names an empty row, and builds that row for both the battle and the mech lab. It prints `[EQUIP-ADD] filled ordinal=40 id=sample:hot_medium_laser name="Hot Medium Laser" ...` for each row and `[EQUIP-ADD] add-fill complete: rows_filled=1 ...` at the end. Row numbers are never assigned for you. If two definitions claim the same row, or a definition claims a stock row that is not its own, the first one wins, the second is not built, and an `[EQUIP-ADD]` finding names both.
- **Switch on a stock row** (`core_unlocks`). The game marks the row purchasable and prints `[EQUIP-ENABLE-WIRE-1] enabled core:er_ppc (masterID=146) for purchase ...`. Each mission's `purchase.fit` still decides everything else.
- **Replace a whole file** (`sample_new_variant`). The mod's `data/objects/atlas.csv` replaces the stock one. The game reads variant blocks until the file ends, so a fourth block is a fourth variant. The blocks start at row 23 and are 97 rows apart, so the new one starts at row 314.
- **Overlay a definition** (`sample_variant`). The generated-unit path changes units that a mission already spawns, matched by chassis and variant name. It does not create new ones.

When mods are mounted, the game also prints one line per conflict between them at start (the first 20, then a count), and a `[mod] conflict: conflict report: <n> finding(s) ...` summary:

| Line starts with | Meaning |
|---|---|
| `[mod] conflict: [MODCONFLICT_DUPLICATE_FILE]` | Two mods ship the same file. The higher-priority copy is used whole; the other is dropped, not merged. If two mods both replace `data/objects/atlas.csv`, only the winner's variants exist. |
| `[mod] conflict: [MODCONFLICT_DUPLICATE_DEF_ID]` | Two mods ship a definition with the same id. The higher-priority one is used. |
| `[mod] conflict: [MODCONFLICT_STOCK_OVERRIDE]` | A mod definition replaces a stock one. Shown so it is never a surprise. |
| `[mod] conflict: [MODCONFLICT_RESERVED_CORE_NAMESPACE]` | A mod ships a definition under `core:`. That is the way to change stock content on purpose, as `core_unlocks` does. |

## Check it worked

In the game: the mech lab lists the new or unlocked weapon, or the mech bay lists `Atlas AS7-X Sampler`. In `stderr.log`, look for the `[mod] load order` line with your mod at the right-hand end, and for the `[EQUIP-ADD]` or `[EQUIP-ENABLE-WIRE-1]` lines above.

If you build the engine from source, the unit-test build also builds `mc2_modlint`, which checks a mod without starting the game. Run from the repository root:

```bat
mc2_modlint --manifest examples\mods\sample_equipment\mod.json
mc2_modlint --equipment examples\mods\sample_equipment\modlint\hot_medium_laser.facts.json
mc2_modlint --unit examples\mods\sample_bad_mod\modlint\bad_unit.facts.json
mc2_modlint --mod mods\<active> --mod mods\<dependency> --stock-root <game folder>
```

`mc2_modlint` reads a `modlint\*.facts.json` file that restates each definition's facts, not the `.fit` itself; each good example ships both. The first two commands exit 0. The third exits 1 and names each fault, such as `UPV_HARDPOINT_WEAPON_CLASS_REJECTED`; [sample_bad_mod/README.md](sample_bad_mod/README.md) lists them all. `--mod` takes mod folders highest priority first and prints the same `MODCONFLICT_*` findings as the game; without `--stock-root` it skips the stock-override check. `--mod` also checks a replaced chassis `.csv` for the 23 + 97 row layout.

## Best practices

**Do**
- Give a new weapon its own empty row between 0 and 254, and check that no other mod you ship with claims it.
- Use your own namespace (`yourmod:`) for new ids. Use `core:` only to change stock content on purpose.
- Run `mc2_modlint --mod` on a replaced chassis `.csv`: the 97-row block layout breaks silently if one row is missing.

**Don't**
- Don't switch on `sample_bad_mod` in a game.
- Don't ship two mods that both replace the same chassis `.csv`; only one wins.
- Don't expect `sample_variant` to add a mech you can buy.

**Debugging**
- Nothing changed: check that the mod folder is in `mods\`, that its name matches `MC2_ACTIVE_MOD`, and that the switches from the table are set in the same window.
- A weapon is missing: look for `[EQUIP-ADD]` findings in `stderr.log`; a taken row is reported there.
- A mod's files are ignored: look for `[mod] conflict:` lines; another mod may win the same file.

## Limits

- A new variant written as a generated `unit.fit` does not spawn yet; use a replaced chassis `.csv` as `sample_new_variant` does.
- A new chassis cannot be added through definitions yet.
- The in-mission info window shows no short name for a weapon on a new row.
- `mc2_modlint` is not in the release.

## Verification

This page was rewritten for the 2026-12 release from the mod files and the engine code: the switches, log lines and conflict codes were read in the source, and `tools/unit_converter/test_example_mods_roundtrip.py` passed. The mods were not run in the game for this rewrite, and the screenshot above is still to be taken.

## Related

- [modding-guide.md](../../docs/modding-guide.md): how mods are switched on, and the unit and equipment switches
- [howto/add-a-weapon.md](../../docs/howto/add-a-weapon.md): add a weapon by replacing the whole component table, no switches needed
- [howto/add-a-mech.md](../../docs/howto/add-a-mech.md): add a mech
- [howto/package-a-mod.md](../../docs/howto/package-a-mod.md): lay out, pack and share a mod
- [modding-weapons.md](../../docs/modding-weapons.md): every weapon definition field

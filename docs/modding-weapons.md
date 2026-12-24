<!-- doc-status: current | reviewed:2026-12-08 -->
# Equipment definition reference (`equipmentdef.fit`)

This page is the field reference for an equipment definition: a `.fit` file a mod ships to add a new weapon or piece of equipment under its own namespaced id. It is for modders who want a weapon that does not take over a stock `compbas.csv` row by hand.

There are two ways to add a weapon. The simple one, which needs no switches, is a new row in the mod's copy of `data/objects/compbas.csv`; [howto/add-a-weapon.md](howto/add-a-weapon.md) walks through it. The definition file on this page is the other way: the engine reads it at load and fills a free row for you. It only runs when you switch it on (see [Switching it on](#switching-it-on)).

## Concepts

- **Component row.** Every weapon is a row of the component table `compbas.csv`, addressed by an 8-bit ordinal. The table has 255 rows; unused rows read `undefined`. A definition names the free row it fills with `LegacyMasterId`; nothing is assigned automatically.
- **Qualified id.** `EquipmentId` is `<namespace>:<slug>`. A new namespace (`sample:hot_medium_laser`) adds a component. Reusing `core:<slug>` targets the stock component instead.
- **ADD fill.** At mission and logistics load the engine walks every `data/defs/equipment/**/equipmentdef.fit` of the mounted mods, checks each definition, and writes the row into the live component table and the mech lab list (`applyEquipmentAddFillIfEnabled`, `code/equipment_registry_engine.cpp`).
- **Findings, not crashes.** A definition the engine cannot use is skipped with an `[EQUIP-ADD]` line that names the file, the field and what was expected.

## Switching it on

Both switches default to off, and the game reads `MC2_EQUIPMENT_ADD` only with `MC2_DEV=1`:

```
set MC2_UNIT_PROFILE_DATA=1
set MC2_DEV=1
set MC2_EQUIPMENT_ADD=1
```

`MC2_EQUIPMENT_DEFINITION_SOURCE=generated` is not needed; it belongs to a different path that re-stats an existing stock weapon.

For a mod you ship, switch the fill on in the mod itself, for its own definitions only and without any variable: list `"equipment_add"` in the `"capabilities"` array of its `mod.json` (`mclib/vfs.cpp`, `ModCapabilityMounted`). `MC2_EQUIPMENT_ADD=0` still turns it off.

## File location

```
mods/<your-mod>/data/defs/equipment/<namespace>/<slug>/equipmentdef.fit
```

Only files named `equipmentdef.fit` are read (`collectEquipDefPath`). The folders below `data/defs/equipment/` are for you to organise; the id comes from `EquipmentId`, not from the path.

## Blocks and fields

The shipped example `examples/mods/sample_equipment/data/defs/equipment/sample/hot_medium_laser/equipmentdef.fit` (in your game folder) opens like this:

```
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

The prefix is the value type: `st` string, `l` integer, `f` number, `b` `TRUE`/`FALSE`. The "Read by the game" column says whether the ADD fill reads the field; fields marked "no" are kept for the offline tools and the validator.

| Block | Field | Read by the game | Meaning |
|---|---|---|---|
| `Equipment` | `EquipmentId` | yes | Qualified id, `<namespace>:<slug>`. Required. |
| | `DisplayName` | yes | Name in the mech lab and help. Falls back to the id. |
| | `Description` | yes | Optional longer text for the component info window; falls back to `DisplayName`. |
| | `Kind` | yes | `Weapon`, `Ammo`, `Sensor`, `ECM`, `JumpJet`, ... |
| | `Tags` | no | Free comma list (`energy`, `ballistic`, `missile`, ...). |
| | `LegacyMasterId` | yes | Required. A FREE component row, 0 to 254. 255 is a sentinel; never use it. |
| | `Enabled` | yes | `TRUE` makes it purchasable without editing a `purchase.fit`. Absent means not enabled. |
| | `Heat` | no | Equipment-level heat. The game uses `WeaponCombatStats` `Heat`. |
| | `Cost` | yes | Price in C-bills. |
| `WeaponFacet` | `Category` | yes | `Energy`, `Ballistic`, `Missile`, `AntiPersonnel`, `AMS`. With `Kind` it picks the component form. |
| | `FireExecutor` | no | How it fires (vocabulary below). The validator requires it for weapons. |
| `WeaponCombatStats` | `Damage`, `Heat`, `Recycle`, `CombatValue` | yes | Damage per shot, heat per shot, cooldown in seconds, AI combat value. |
| | `RangeBucket` | yes | `short`, `medium` or `long` (any case). |
| `WeaponAmmo` | `AmmoMasterId` | yes | Component row of the ammo it uses; `0` for energy weapons. |
| | `MissileType` | yes | Optional `LRM`, `SRM` or `ST`; picks the missile flight model. |
| | `AmmoCategory` | no | Ammo family for the validator; empty for energy weapons. |
| `WeaponFit` | `CritSlots`, `Tonnage`, `AllowedLocations` | yes | Slots, weight, and a comma list such as `CenterTorso,LeftTorso,RightTorso,LeftArm,RightArm`. |
| `Presentation` | `Icon` | yes | Required: the mech lab drops a row with no icon. |
| | `Picture` | yes | Component picture stem, no extension. |
| | `UINameStringId` | yes | Optional string id for the UI name. |
| | `SpecialEffect` | yes | Row of `data/objects/effects.csv` that gives the shot its look (see [gosfx-modder-dropin-path.md](gosfx-modder-dropin-path.md)). |
| | `IconX`, `IconY` | yes | Cell of the mech lab icon atlas. |

The same file's presentation block reuses the stock laser's icon, picture and firing effect:

```
[Presentation]
st Icon="MCL_MC_Laser.tga"
st Picture="MCL_MC_Laser"
l UINameStringId=32156
// SpecialEffect 12 = the stock laser firing VFX cue (compbas row 156 column).
l SpecialEffect=12
l IconX=1
l IconY=1
```

### `FireExecutor` vocabulary

From `_fire_executor` in `tools/unit_converter/equipment_extract.py`:

| Token | Used for |
|---|---|
| `beam_direct` | energy weapons |
| `projectile_ballistic` | ballistic weapons (also the default) |
| `artillery_indirect` | ballistic artillery |
| `lbx_spread` | ballistic LB-X |
| `missile_streak` | Streak missiles |
| `missile_salvo` | LRM, SRM and other missiles |

### Icon atlas cells

`IconX` and `IconY` are raw cell numbers in the mech lab component icon atlas; a cell that does not exist hides the row. Reuse a stock icon with its known cell, as the example does (`MCL_MC_Laser.tga`, cell 1,1). Making a new atlas cell is not documented yet.

## Offline validation

The validator `mc2_modlint` checks a small facts file (not the `.fit`) with the same coherence rules the game uses. It is built from the source repository as part of the unit-test targets (`tests/unit/CMakeLists.txt`); the release does not ship it. Its input schema is the header comment of `tools/mc2_modlint/modlint_equipment_input.h`. The example's facts file, `examples/mods/sample_equipment/modlint/hot_medium_laser.facts.json`, begins:

```json
{
  "equip_id": "sample:hot_medium_laser",
  "kind": "Weapon",
  "has_weapon": true,
  "fire_executor": "beam_direct",
  "category": "Energy",
  "category_authored": true,
  "damage": 3.2,
  ...
  "legacy_master_id": 40,
  "add_fill": true,
  ...
}
```

To find free rows, `tools/list_free_ordinals.py --compbas <compbas.csv>` (source repository) prints them. On the stock table it lists 0, 39-41, 44-97, 119, 127-129, 137-138, 148-149, 157-159, 162-197, 219, 229 and 237-255; skip 255.

### Validator codes (`EQV_*`)

Stable tokens, printed by the validator and in `[EQUIP-ADD]` lines (`code/equipment_validator.h`). `examples/mods/sample_bad_mod/` shows several of them failing on purpose.

| Code | Meaning |
|---|---|
| `EQV_WEAPON_NO_FIRE_EXECUTOR` | weapon has an empty `FireExecutor` |
| `EQV_WEAPON_NO_CATEGORY` | weapon category not authored |
| `EQV_WEAPON_RANGE_INVALID` | range values do not make sense together |
| `EQV_FIRE_EXECUTOR_UNBOUND` | the executor token maps to no engine executor |
| `EQV_KIND_FACET_MISMATCH` | `Kind` and the blocks present disagree |
| `EQV_AMMO_CATEGORY_MISSING` | uses ammo but has no ammo category |
| `EQV_PRESENTATION_ASSET_MISSING` | a claimed presentation event has no asset |
| `EQV_WEAPON_HARDPOINT_REJECTED` | no hardpoint accepts the weapon's category |
| `EQV_ADD_ORDINAL_UNAVAILABLE` | `LegacyMasterId` names a used or already claimed row |
| `EQV_ADD_FIELDS_INCOMPLETE` | a required field (for example `Icon`) is missing |
| `EQV_ADD_AMMO_UNRESOLVED` | the ammo reference does not resolve |
| `EQV_ENABLE_UNRESOLVED` | `Enabled=TRUE` on a row that cannot be enabled |

### Conflicts

Two definitions that claim the same row: the first one wins and the second is skipped with an `[EQUIP-ADD]` finding. Conflicts between mods that ship the same files are reported as `MODCONFLICT_*` lines; see "Load-order conflict report" in `examples/mods/README.md`.

## Examples

`examples/mods/sample_equipment/` in the game folder (the base release ships it) adds `sample:hot_medium_laser` on row 40. To try it, copy the folder to `mods\sample_equipment\` and start the game from a Command Prompt in the game folder:

```
set MC2_ACTIVE_MOD=sample_equipment
set MC2_UNIT_PROFILE_DATA=1
set MC2_DEV=1
set MC2_EQUIPMENT_ADD=1
set MC2_LOG=1
mc2.exe >stderr.log 2>&1
```

`MC2_LOG=1` keeps the game's output; without it the `[EQUIP-ADD]` lines are discarded. A skipped definition prints, for example, `[EQUIP-ADD] ... ADD def targets a POPULATED stock ordinal (not an override of that row)`.

TODO(screenshot): the mech lab component list showing "Hot Medium Laser" with the stock laser icon, `sample_equipment` active.

## Verification

- Read in code at this release: every field in the table, both switches and the `capabilities` route, the file name rule, the `[EQUIP-ADD]` messages.
- Offline: `tools/unit_converter/test_example_mods_roundtrip.py` passes (5 passed, 4 skipped); the C++ unit test `tests/unit/test_equipment_add_fill.cpp` covers the fill rules.
- Not checked for this page: the example in a running game (the mech lab row and buying it).

## Related

- [howto/add-a-weapon.md](howto/add-a-weapon.md): add a weapon with a `compbas.csv` row, no switches.
- [howto/add-an-effect.md](howto/add-an-effect.md) and [modding-effects.md](modding-effects.md): give the weapon a new look.
- [gosfx-modder-dropin-path.md](gosfx-modder-dropin-path.md): how `SpecialEffect` and `Special FX ID` reach an effect.
- `examples/mods/README.md`: the other example mods and the load-order report.

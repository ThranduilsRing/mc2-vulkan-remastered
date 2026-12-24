<!-- doc-status: current | reviewed:2026-12-08 -->
# Add a variant to a stock mech

This example adds a fourth Atlas variant, "Widowmaker's Atlas", by appending one 97-line block to `data/objects/atlas.csv`. The new variant is a copy of the stock "Renard's Atlas" with an ER PPC in each arm instead of a Clan ER PPC, and it is not hidden, so the mech bay can offer it. It changes only data: the mesh, textures and animations stay the stock Atlas.

TODO(screenshot): the mech bay with the Atlas selected and "Widowmaker's Atlas" in the variant list, its arm slots showing ER PPC.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed. `<game>` below is its folder |
| A source checkout | This repository. The example folders under `docs/modding/examples/` are not in the modkit |
| Python | 3.14 or newer (`py -3 --version`) |
| Where to run | Repository commands: a Command Prompt at the repository root. Game commands: a Command Prompt in `<game>` |

## Concepts

- **Chassis table.** Every mech has `data/objects/<mech>.csv`. Lines 1 to 18 hold the chassis stats shared by all variants. Then come 97-line variant blocks, each from a blank line through `CurrentArmorPoints`. In the stock `atlas.csv` they are lines 19-115, 116-212 and 213-309.
- **Row arithmetic.** For variant `v`, `VariantName` is on line `23 + 97v`, the `Hidden` flag on line `21 + 97v` (4th field), and loadout item `i` (0 to 71) on line `26 + 97v + i`. The 5th field of an item line is the `compbas.csv` row of the item.
- **Hidden variants.** Two of the stock Atlas variants are `Hidden,1`: they exist for story placements, and the mech bay never offers them.
- **Whole-file shadowing.** The mod ships the whole `atlas.csv`; see [getting-started.md](../getting-started.md#3-whole-file-shadowing-and-priority).

## Walkthrough

### 1. Get the stock table

```
py -3 docs/howto/examples/add-a-mission/extract_stock.py <game> work data/objects/atlas.csv
```

### 2. Append a copy of a block

Copy lines 213-309 ("Renard's Atlas", variant 2) to the end of the file. The copy is variant 3: lines 310-406.

### 3. Change the copy

Change the ID, the name and the `Hidden` flag. Lines 310-314 of `mod/data/objects/atlas.csv` (310 is blank):

```

VariantInfo,,,,,,,,,,,,,
Identification,,Hidden,0,,,,,,,,,,
VariantID,0003,,,,,,,,,,,,
VariantName,Widowmaker's Atlas,,,,,,,,,,,,
```

Then change the 5th field of items 22 and 30 (lines 339 and 347) from `154` (Clan ER PPC) to `146` (ER PPC):

```
Item22MasterId,18,-1,-1,146,ER PPC,long,15.00,6.00,7.00,10.49,650,8000,LEFT ARM : Weapons or Armor ...
Item30MasterId,18,-1,-1,146,ER PPC,long,15.00,6.00,7.00,10.49,650,8000,RIGHT ARM : Weapons or Armor ...
```

The text after the 5th field is for people reading the file; the game does not read it. Both PPCs weigh 6 tons and make 15 heat, so the variant's weight and heat stay as they were.

### 4. Lay out the mod

```
mod/
  mod.json
  data/
    objects/
      atlas.csv
```

`mod/mod.json`:

```json
{
  "id": "variant-add-example",
  "name": "Atlas Variant Add Example",
  "type": "campaign",
  "version": "1.0.0",
  "description": "Tutorial mod: adds a 4th Atlas variant (Widowmaker's Atlas) as a pure-data CSV block.",
  "dependencies": []
}
```

### 5. Install it and start the game

```
xcopy /e /i /y docs\modding\examples\variant-add\mod <game>\mods\variant-add-example
```

Or pack and install it:

```
py -3 tools/mc2mod/mc2mod.py pack docs/modding/examples/variant-add/mod --out work
py -3 tools/mc2mod/mc2mod.py install work/variant-add-example-1.0.0.mc2mod --deploy <game>
```

Then, in a Command Prompt in `<game>`:

```
set MC2_ACTIVE_MOD=variant-add-example
mc2.exe
```

Open the mech bay and pick the Atlas.

## How it works

- The mech bay finds variants by reading `VariantName` at line 23, then 120, 217 and so on, and stops at the first line it cannot read (`code/logisticsdata_init.cpp`). There is no variant count to update; an appended block is found on the next start.
- `LogisticsVariant::init` (`code/logisticsvariant.cpp`) reads the flag with `readBoolean(21 + offset, 4, bHidden)`. A variant is offered only when it is available and not hidden (`isAvailable()` in `code/logisticsvariant.h`). Which mechs are available comes from the mission's purchase files (`code/logisticsdata_availability.cpp`).
- In a mission, `BattleMech::initFromChassis` (`code/mech_loadout.cpp`) reads the block for the variant number the mission or the player picked. Each item's 5th field indexes `compbas.csv`, so the weapon's stats and name come from that table.

## Check it worked

```
set MC2_ACTIVE_MOD=variant-add-example
set MC2_LOG=1
set MC2_DEV=1
set MC2_LOG_FILE_RESOLVE=1
mc2.exe >stderr.log 2>&1
```

Without `MC2_LOG` the game discards its log output. After you open the mech bay, `stderr.log` has:

```
[mod] [1/<n>] active 'variant-add-example': 1 files
[mod-hit] [variant-add-example] data/objects/atlas.csv -> <the file under mods\variant-add-example>
```

In the mech bay the Atlas lists `Atlas Prime` and `Widowmaker's Atlas`.

## Best practices

**Do**
- Append new blocks after the last one. Missions pick variants by number, so inserting a block renumbers the ones after it.
- Copy a whole block and change fields in it, so the line count stays 97.
- Count lines with a script, not by eye: `py -3 -c "print(sum(1 for _ in open('docs/modding/examples/variant-add/mod/data/objects/atlas.csv')))"` prints `406`.

**Don't**
- Don't change the slot rows (`ComponentPlacement`, `Slot1` to `Slot12`); they hold item numbers, not `compbas.csv` rows.
- Don't leave `Hidden,1` in the copy if players should buy it.

**Debugging**
- The variant is missing and there is no `[mod-hit]` line: check the folder name and `MC2_ACTIVE_MOD`. After changing a mod that was loaded before, start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1` ([the index cache](../getting-started.md#the-index-cache)).
- The `[mod-hit]` line is there but only `Atlas Prime` shows: the block is not 97 lines, so the scan stopped early, or the mission does not offer the Atlas. A block that is found but does not parse is logged as malformed and skipped.
- A crash or odd stats in a mission with the variant: compare your block with the one in this folder; only `VariantID`, `VariantName`, `Hidden` and the two 5th fields should differ from "Renard's Atlas".

## Limits

- The variant uses the stock Atlas mesh. A new look is a mesh import; see [mech-import](../mech-import/README.md).
- Any other mod that ships `atlas.csv` replaces this one whole.
- `mod.json` says `"type": "campaign"` but the mod has no campaign file, so the game's menus do not list it. Start it with `MC2_ACTIVE_MOD`.
- `MC2_EQUIPMENT_ADD` and `MC2_UNIT_PROFILE_DATA` belong to a separate, default-off system ([mechanism-map.md](../mechanism-map.md#equipment-add-and-unit-profile-data-gated)); this example does not use them.
- The `Totals` line of the new block still has the numbers of "Renard's Atlas". The game does not read it.

## Verification

- `pack` and `verify-lite` were run on this folder on 2026-12-08: `id=variant-add-example  version=1.0.0  files=2  sha256=80714fefde5cc0ef4aee6348dc9b486037c3ba6cf6665b35b41c66a7b47e9f1b`.
- The payload was compared with `atlas.csv` from `paks/stock.mc2pak` of a current install: lines 1-309 are the same, and lines 310-406 are the new block.
- The row arithmetic and the `Hidden` and availability reads were checked in `code/mech_loadout.cpp`, `code/logisticsvariant.cpp`, `code/logisticsvariant.h` and `code/logisticsdata_init.cpp`.
- Not run: the game with this mod. Which missions offer the Atlas was not checked.

## Related

- First time? Start with Part 1 of [add-a-mech.md](../../../howto/add-a-mech.md). It makes a Werewolf variant with a script (`make_variant.py`), arms it with the weapons from [add-a-weapon.md](../../../howto/add-a-weapon.md), and was seen in a mission. This page does the same job by hand with stock weapons.
- [weapon-add](../weapon-add/README.md) and [weapon-edit](../weapon-edit/README.md): the `compbas.csv` rows a loadout points at.
- [mechanism-map.md](../mechanism-map.md#mechs): what else about mechs a data mod can change.

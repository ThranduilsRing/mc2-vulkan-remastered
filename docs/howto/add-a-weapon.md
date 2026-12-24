<!-- doc-status: current | reviewed:2026-12-08 -->
# Add a weapon

This sample adds two new weapons to the game: a **Burst Laser** and an **LRM10 Rack** with its ammo. Every weapon in MechCommander 2 is one row of the component table, so a new weapon is a free row filled in, plus the strings that give it a name. Once the rows exist, a mech loadout ([add-a-mech.md](add-a-mech.md)) and a mission's purchase list ([add-a-mission.md](add-a-mission.md)) can use them.

TODO(screenshot): the Burst Laser firing in a mission (low oblique camera on the Werewolf Burst), or the mech lab listing "Burst Laser". No capture of either exists yet.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2 Vulkan Remaster 0.1.3 (the 0.1.2 base zips plus the 0.1.3 update), installed in a folder you can write to |
| Python | 3.14 or newer (`py -3 --version`). Older Python cannot open the game's `.mc2pak` packs, which are Zstandard-compressed ZIP files |
| Scripts | `docs/howto/examples/add-a-mission/extract_stock.py` and `docs/howto/examples/add-a-weapon/make_weapon_mod.py`, in the `modkit` folder |
| Where to run | A Command Prompt in the `modkit` folder. `..` is then the game folder |

## Concepts

- **The component table.** `data/objects/compbas.csv` lists every weapon, ammo box and piece of equipment, one row each, numbered from 0. It has 255 rows and cannot grow. Unused rows read `undefined`; a new weapon takes one of them over.
- **Whole-file mods.** A mod replaces a file as a whole ([package-a-mod.md](package-a-mod.md)). The mod's `compbas.csv` is therefore the complete table: the stock rows plus yours.
- **Reused looks.** The `Special FX ID` column is a row number in `data/objects/effects.csv`, which names the beam, flare and hit effects. Reusing a stock row is how a new weapon gets a look ([add-an-effect.md](add-an-effect.md)).
- **Strings by id.** The `String Index` column (32000 + row) names the string the game displays. The mod ships those strings in a FIT string file.

## Walkthrough

### 1. Extract the stock table

The stock `compbas.csv` lives inside `paks/stock.mc2pak`. The example does not ship it; you take it from your own install:

```
py -3 docs/howto/examples/add-a-mission/extract_stock.py .. work data/objects/compbas.csv
```

It prints `extracted data/objects/compbas.csv` and writes `work/data/objects/compbas.csv`. The header names the columns; row `N` sits on file line `N + 2`. Rows 66 to 68 are free in the stock game:

```
Component Table,Type,Name,crit hits,Recycle (if ammo = #shots),Heat,Weight,Damage (if ammo = explosive dam),BR,RP,Range,Location Head,...,"Missile type (0=Energy,1=Ballistic,LRM,ST,SRM)","Fields (1=streak,2=inferno,4=LBX,8=Artillery)",Special FX ID,Ammo Master ID,Logistics Icon 1,Logistics Icon 2,String Index,Mechlipidia String,Icon X ,Icon Y
...
66,undefined,undefined,0,na,na,0,na,0,0,0,0,0,0,0,0,0,0,0,na,0,0,0,0,0,32066,34066
67,undefined,undefined,0,na,na,0,na,0,0,0,0,0,0,0,0,0,0,0,na,0,0,0,0,0,32067,34067
68,undefined,undefined,0,na,na,0,na,0,0,0,0,0,0,0,0,0,0,0,na,0,0,0,0,0,32068,34068
```

### 2. Fill three free rows

`make_weapon_mod.py` holds the three new rows. Each follows the header above (29 columns):

```python
NEW_ROWS = {
    # ordinal: row text. Column order is the header of compbas.csv.
    66: "66,EnergyWeapon,Burst Laser,1,1.80,3.50,2.00,2.00,80.00,1700,short,No,Yes,Yes,Yes,Yes,Yes,No,No,0,0,17,0,MCL_MC_Laser.tga,MCL_MC_Laser,32066,34066,1,1",
    67: "67,MissileWeapon,LRM10 Rack,3,9.50,4.00,6.00,3.00,300.00,3000,long,No,Yes,Yes,Yes,Yes,Yes,No,No,LRM,0,9,68,MCL_MC_LRMRack.tga,MCL_MC_LRMRack,32067,34067,1,1",
    68: "68,Ammo,LRM10 Rack Ammo,1,12.00,NA,0.00,1.00,NA,NA,0,Yes,Yes,Yes,Yes,Yes,Yes,Yes,Yes,na,0,0,0,0,0,32068,34068,0,0",
}
```

- Row 66 is an `EnergyWeapon` with `Special FX ID` 17 (the large ER laser look) and the stock laser icons.
- Row 67 is a `MissileWeapon`. Its `Missile type` is `LRM`, which gives it LRM ammo and cluster rules, its `Special FX ID` is 9, and its `Ammo Master ID` is 68.
- Row 68 is the `Ammo` that rack uses.

Run the script with the extracted table and the mod folder to create:

```
py -3 docs/howto/examples/add-a-weapon/make_weapon_mod.py work/data/objects/compbas.csv ..\mods\howto-weapons
```

It prints `wrote ..\mods\howto-weapons`. It refuses to run (`ordinal 66 is not free ...`) if any of the three rows is not `undefined`, so it never overwrites a stock weapon.

### 3. Give the weapons names

The script also writes `data/defs/text/en_us/howto_weapons_strings.fit`. Each string carries the id the table points at:

```
String {
    key = "mod.howto-weapons.component.66.name"
    text = "Burst Laser"
    legacyId = 32066
    source = "mod:howto-weapons"
}
```

There is a `name` (`legacyId` 32000 + row) and an `abbrev` (33000 + row) string for each of the three rows.

### 4. The finished mod

```
mods/howto-weapons/
  mod.json                                     "id": "howto-weapons", "type": "assets"
  data/objects/compbas.csv                     the stock table with rows 66-68 filled in
  data/defs/text/en_us/howto_weapons_strings.fit
```

The weapons now exist, but nothing carries them yet. [add-a-mech.md](add-a-mech.md) puts them on a Werewolf variant and [add-a-mission.md](add-a-mission.md) adds them to a purchase list.

## How it works

The game reads `compbas.csv` once per load (`MasterComponent::initEXCEL` in `mclib/cmponent.cpp`). It takes the type from column 2, the range from `Range`, the ammo kind from `Missile type` (`LRM`, `SRM`, `ST` for Streak, `1` for limited ammo), and then `Special FX ID` and `Ammo Master ID`. A loadout names a component by its row number, so a mech or purchase list that names row 66 gets the Burst Laser. When the mod is active, the mod's `compbas.csv` is read instead of the stock one.

## Check it worked

The weapons are read when something uses them. Build the mech and mission from [add-a-mech.md](add-a-mech.md) and [add-a-mission.md](add-a-mission.md), then start the mission with the file log on, from the game folder:

```
set MC2_DEV=1
set MC2_LOG_FILE_RESOLVE=1
set MC2_ACTIVE_MOD=howto-campaign
mc2.exe -mission howto_01 >stderr.log 2>&1
```

`stderr.log` shows the table coming from the mod:

```
[mod-hit] [howto-weapons] data/objects/compbas.csv -> <the mod's copy of the file>
```

## Best practices

**Do**
- Fill rows that read `undefined`, and keep every other row as it is.
- Keep `\r\n` line ends and 29 columns in a weapon row.
- Give a missile or ballistic weapon its ammo row, and point `Ammo Master ID` at it.

**Don't**
- Change a stock row: that changes the weapon for every mech in the game.
- Switch this mod on together with another mod that ships `compbas.csv`, such as the bundled **Magic Ballistic Weapons**. Only one table can win; the **MODS** column refuses the pair.

**Debugging**
- No change after editing the mod's table: the game remembers mod files. Start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1`.
- An empty slot on a mech: the loadout names a row that is still `undefined` in the table the game read. Check with `MC2_DEV=1` and `MC2_LOG_FILE_RESOLVE=1` that `compbas.csv` comes from your mod.

## Limits

- 255 rows in all. The example takes rows 66 to 68.
- A weapon can only use an existing `effects.csv` row for its look. See [add-an-effect.md](add-an-effect.md).
- Weapon sounds are bound in the sound tables, not in `compbas.csv`. See [add-a-sound.md](add-a-sound.md).
- New icons need a texture in the weapon icon sheet; the example reuses stock icons.
- Nothing checks the balance of your numbers. A source checkout has the `mc2weapon` tool (in `tools/mc2weapon`), which lists and edits rows (it refuses a changed table unless you pass `--allow-nonstock`); the modkit does not include it.

## Verification

- Run on a 0.1.2-era test install (the 0.1.3 example files are the same): the mod loads, the table is read from the mod, and the Werewolf variant that carries rows 66 to 68 loads in the example mission with 0 content errors (test harness report).
- The scripts in steps 1 and 2 were re-run against the released `stock.mc2pak` on 2026-12-08 and produce the files listed in step 4.
- Not seen: the Burst Laser's beam or the rack's missiles in a fight, and the weapon names in the mech lab or purchase screen.
- The `mc2.exe -mission` line in "Check it worked" is read from the code (`code/mechcmd2_cmdline.cpp`); the recorded run used the test harness.

## Related

- [add-a-mech.md](add-a-mech.md): put the weapons on a mech.
- [add-a-mission.md](add-a-mission.md): make them purchasable and field the mech.
- [add-an-effect.md](add-an-effect.md): change what the shot looks like.
- [add-a-sound.md](add-a-sound.md): weapon sounds.
- [package-a-mod.md](package-a-mod.md): mod layout, load order, switching a mod on.

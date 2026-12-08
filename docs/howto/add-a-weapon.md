<!-- doc-status: current | howto-b 2026-12-07 -->
# How do I add a weapon?

Goal: add two new weapons (a Burst Laser and an LRM10 Rack with its ammo) to the component table, so a mech loadout and a purchase list can use them.

Related pages: [add-a-mech.md](add-a-mech.md) (put the weapon on a mech), [add-an-effect.md](add-an-effect.md) (change what the shot looks like), [add-a-sound.md](add-a-sound.md), [add-a-mission.md](add-a-mission.md) (make it purchasable).

## You need

- The released game, any folder you can write to. Work in your own copy, not the install you play.
- Python 3.14 or newer (`py -3`). Its standard `zipfile` can open the content pack `paks/stock.mc2pak`.
- `docs/howto/examples/add-a-weapon/make_weapon_mod.py` and `docs/howto/examples/add-a-mission/extract_stock.py` from this repository.
- The stock `data/objects/compbas.csv`. It is inside the pack, so you extract it yourself; the example does not ship it.

## How a weapon is defined

Every weapon, ammo box and piece of equipment is one row of `data/objects/compbas.csv`. The table has exactly 255 rows and cannot grow. Unused rows read `undefined`; a new weapon takes over one of them. Row N sits on file line N+2 (line 1 is the header).

- Column 2 is the type: `EnergyWeapon`, `BallisticWeapon`, `MissileWeapon`, `Ammo`, ...
- Column 3 is the English name. In a missile row, the name picks the missile model (a name containing `LRM` or `SRM` gets that rack's model). That is why the example row is named `LRM10 Rack`.
- The `FX` column holds an index into `data/objects/effects.csv`; that row names the beam, flare and hit effects. Reusing an existing index is the simple, safe way to give a weapon a look.
- The last text columns are `legacyId` numbers (32000 + id and 33000 + id style). The displayed names come from those string ids.

## Worked example

1. Make a scratch folder and extract the table from your install (`<game>` is your game folder):
   ```
   py -3 docs/howto/examples/add-a-mission/extract_stock.py <game> work data/objects/compbas.csv
   ```
2. Build the mod. This writes row 66, 67 and 68 and the display strings, then a `mod.json`:
   ```
   py -3 docs/howto/examples/add-a-weapon/make_weapon_mod.py work/data/objects/compbas.csv <game>/mods/howto-weapons
   ```
   The script refuses to run if any of the three rows is not `undefined`, so it cannot overwrite a stock weapon. The three rows it writes:
   - `66,EnergyWeapon,Burst Laser,...` reuses effect index 17 (the large ER laser look) and the stock laser icon.
   - `67,MissileWeapon,LRM10 Rack,...` reuses effect index 9 and ammo row 68.
   - `68,Ammo,LRM10 Rack Ammo,...` is the ammo that rack consumes.
3. The mod folder now holds `mod.json`, `data/objects/compbas.csv` and `data/defs/text/en_us/howto_weapons_strings.fit` (the three display names, keys such as `mod.howto-weapons.component.66.name`, with `legacyId = 32066`).
4. Activate it: start the game with `MC2_ACTIVE_MOD=howto-weapons`, or pick it in the in-game mod picker. A mod only replaces whole files, so the `compbas.csv` in the mod is the complete table (the script copied every other row from the stock file).
5. The weapon exists, but nothing uses it yet. [add-a-mech.md](add-a-mech.md) puts it on a Werewolf variant and [add-a-mission.md](add-a-mission.md) adds it to a purchase list.

Optional check of the stats: `tools/mc2weapon` (source checkout only) lists and edits compbas rows. It refuses a changed table unless you pass `--allow-nonstock`.

## Check it worked

Run a mission with the mod active and read the log. The three weapons are resolved when a loadout that uses them loads; the example mission [add-a-mission.md](add-a-mission.md) loads them with 0 content errors and the `[mod-hit]` lines show `data/objects/compbas.csv` coming from `mods/howto-weapons`. In game, the mech bay shows the weapon name from your string file.

![The Werewolf variant carrying the new weapons in the example mission](images/add-a-mission-howto-ridge.jpg)

(The same screenshot serves the mech, weapon, mission and campaign pages: the Werewolf in it is the "Werewolf Burst" variant that carries the Burst Laser and the LRM10 Rack.)

What was verified: the mod loads, the table is read, a mech loadout referencing rows 66-68 loads with no content error. What was not seen: the Burst Laser's beam and the rack's missile in the fight, and the weapon's name in the mech lab UI.

## Common mistakes

- Changing a row that is not `undefined`. That changes a stock weapon for every mech; the script protects against this.
- Writing the file with `\n` line ends or with a changed column count. Keep `\r\n` and 29 columns.
- Forgetting the ammo row for a missile or ballistic weapon, or pointing the weapon at a wrong ammo row.
- Naming a missile weapon without `LRM`/`SRM` (or the other known words) in the name, and wondering why it flies like a plain rocket.
- Editing the mod's `compbas.csv` after the first run and not seeing the change: the mod file index is cached. Set `MC2_REBUILD_MOD_CACHE=1` once.
- Two mods that both ship `compbas.csv`: the higher-priority mod wins as a whole file, rows from the other are lost. Merge them by hand.

## Limits

- 255 rows total. Free rows run out; the example uses 66-68.
- A new weapon cannot have a brand-new effect, only an existing effects row. See [add-an-effect.md](add-an-effect.md).
- Weapon sounds are bound inside the sound tables, not in compbas. See [add-a-sound.md](add-a-sound.md).
- New icons need a texture in the weapon icon sheet; the example reuses stock icons.
- Balance is yours: nothing checks the numbers.

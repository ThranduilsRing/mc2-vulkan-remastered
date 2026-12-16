<!-- doc-status: current | reviewed:2026-12-08 -->
# Add an effect

This sample adds a NEW visual effect, a green plasma burst called `Howto_Plasma_hit`, from a mod folder, and points the Burst Laser from [add-a-weapon.md](add-a-weapon.md) at it. You write one small JSON file and one csv row; the stock effect library `mc2.fx` and the stock `effects.csv` are not copied. The same file format also changes a stock effect by name.

![Burst Laser impact: stock orange flash on the left, the mod's green plasma burst on the right, same spot, same moment](images/add-an-effect.jpg)

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3, installed |
| Example mods built first | `howto-weapons` ([add-a-weapon.md](add-a-weapon.md)), `howto-werewolf` ([add-a-mech.md](add-a-mech.md)), `howto-campaign` ([add-a-mission.md](add-a-mission.md)), in that order. The new mod depends on them so the Burst Laser is on a mech in a mission you can watch |
| Python | 3.14 or newer (`py -3 --version`). It opens the game's `paks/stock.mc2pak` with no extra package |
| Where to run | A Command Prompt in the `modkit` folder (see "Before you start" in the [index](README.md)). `..` is then your game folder. From a source checkout, write your game folder in place of `..` |

## Concepts

- **Weapon to effect.** A weapon row in `data/objects/compbas.csv` has a `Special FX ID` column. That number selects a row of `data/objects/effects.csv`, which names the effects the shot uses.
- **The effect library.** Each name in `effects.csv` is looked up in `data/effects/mc2.fx`, which holds 904 named effect specifications.
- **Effect definition files.** A mod file `data/effects/defs/<name>.fxdef.json` either changes a stock effect in place (an overlay) or, with `cloneOf`, adds a new effect copied from an existing one.
- **Added weapon-effect rows.** A mod file `data/objects/effects_add.csv` appends rows after the stock rows of `effects.csv`, so no stock row number moves.

## Walkthrough

The example files are in `docs/howto/examples/add-an-effect/`: the mod folder `howto-plasma/` and the script `make_effect_mod.py`.

### 1. Read how the stock weapon picks its effects

The stock `data/objects/effects.csv` has 84 rows, numbered 0 to 83. Row 17 is the Large ER Laser, which the Burst Laser from [add-a-weapon.md](add-a-weapon.md) also uses. Its columns are the effect that rides the bolt or the end of the beam, the muzzle flash, the effect on hitting a unit, an object number, and the effect on a miss (the shot lands on the ground):

```
3,PP2K Effect Name,PP2K Muzzle Flash Name,PP2K Hit Effect Name,Object Number,PP2K Miss Effect Name,Weapon Name
...
17,Lrg_ER_hit,Lrg_ER_flare,Generic_hit,466,Ground_Hit_Small,Large ER Laser
```

The first cell of the stock header is `3`, not a column name. The game skips the header line, so it does not matter.

### 2. Define the new effect

`howto-plasma/data/effects/defs/Howto_Plasma_hit.fxdef.json` makes a copy of the stock `Fireball` effect under a new name, with additive blending and a green colour:

```json
{
  "effect": "Howto_Plasma_hit",
  "cloneOf": "Fireball",
  "blend": "additive",
  "curves": { "red": 0.2, "green": 1.0, "blue": 0.3, "alpha": 1.0 }
}
```

`effect` is the new name. `cloneOf` names the effect to copy. `Fireball` is a particle-cloud effect, a class whose colour can be set; see "Best practices" for classes that ignore colour.

### 3. Add a weapon-effect row that uses it

`howto-plasma/data/objects/effects_add.csv` has the same columns as `effects.csv` and its own header line. Its one row becomes row 84, right after the stock rows. It is row 17 with the first name swapped for the new effect:

```
Id,PP2K Effect Name,PP2K Muzzle Flash Name,PP2K Hit Effect Name,Object Number,PP2K Miss Effect Name,Weapon Name
84,Howto_Plasma_hit,Lrg_ER_flare,Generic_hit,466,Ground_Hit_Small,Howto plasma burst
```

### 4. Build the mod

`make_effect_mod.py` copies `howto-plasma/` into your mods folder and writes the one generated file, `data/objects/compbas.csv`: the `howto-weapons` table with the Burst Laser's `Special FX ID` changed from 17 to 84. It reads the stock `effects.csv` only to count its rows. From `make_effect_mod.py`:

```python
    stock_rows = len(stock_effects.read_bytes().split(b"\r\n")) - 1  # header line
    ...
    new_id = stock_rows  # ids are 0-based: the new row comes right after the last stock row
    ...
    fx_col = header.index("Special FX ID")
    row = src[67].decode("latin-1").split(",")  # ordinal 66 is file line 68
    if row[2] != "Burst Laser" or row[fx_col] != "17":
```

Run, from the `modkit` folder:

```
py -3 docs/howto/examples/add-a-mission/extract_stock.py .. work data/objects/effects.csv
py -3 docs/howto/examples/add-an-effect/make_effect_mod.py work/data/objects/effects.csv ../mods
```

Expected output:

```
extracted data/objects/effects.csv
wrote ..\mods\howto-plasma: Burst Laser now uses weapon-effect row 84
```

`howto-plasma/mod.json` lists `"dependencies": ["howto-campaign"]`, so switching it on also mounts the mission and, through it, the weapons and the mech.

### 5. Check the file before you start the game

```
py -3 tools/fxlint/fxlint.py ../mods/howto-plasma/
```

Expected:

```
fxlint: 1 file(s), 0 error(s), 0 warning(s)  (note: no --catalog given, FXD_EFFECT_NAME_UNRESOLVED skipped)
```

The note means fxlint did not check names against the stock library. That check needs `--catalog <file>`, a JSON dump of `mc2.fx` made by the `mc2fx` tool, which is only in the source repository. The game itself reports unknown names (see "Best practices").

### 6. Run it

Effect definitions are read only from the mod named by `MC2_ACTIVE_MOD` (see "Limits"), so start the game this way, from a Command Prompt in the game folder:

```
set MC2_ACTIVE_MOD=howto-plasma
set MC2_REBUILD_MOD_CACHE=1
set MC2_LOG=1
mc2.exe >stderr.log 2>&1
```

Play the Howto Ridge mission (see [add-a-campaign.md](add-a-campaign.md) for starting it from New Campaign) and fire the Werewolf Burst's Burst Laser. From a source checkout the test harness starts the mission directly, with every weapon firing on a loop:

```
set MC2_FX_FORCE_SPAWN=loop
py -3 scripts/run_smoke.py --exe <game>/mc2.exe --mission howto_01 --allow-any-mission --duration 20
```

## How it works

- At start-up, and again when each mission loads its effect library, the game reads every `*.fxdef.json` in `mods/<MC2_ACTIVE_MOD>/data/effects/defs/` (`mclib/fx_def_registry.cpp`, `EffectDefRegistry::instance`).
- A file with `cloneOf` copies the source effect under the new name. The copy gets the next free number after the stock library (904, 905, ...), so no stock effect moves. A new effect may also clone another new effect of the same mod. Then the file's fields (`texture`, `blend`, `curves`) are applied to the copy as an overlay.
- A file without `cloneOf` applies the same fields to the stock effect of that name. Every weapon that uses that effect changes.
- `curves` takes constant numbers for `red`, `green`, `blue`, `alpha`, `scale` and `lifeSpan`. `blend` is `additive` or `alpha`. `texture` names a texture.
- `effects_add.csv` is found through the normal mod lookup (`mclib/weaponfx.cpp`, `WeaponEffects::init`): its rows are appended after the stock rows, and an empty effect name turns a row into an inert `NONE` row so later numbers do not shift.

## Check it worked

With the mod on, the end of the Burst Laser beam shows a green burst where the stock game shows an orange flash (the picture at the top). `stderr.log` has these lines, again at the start of each later mission:

```text
[FXDEF] mod 'howto-plasma': 1 def(s) merged (total 1)
[FXDEF] added new effect 'Howto_Plasma_hit' id 904 (clone of 'Fireball', from mods/howto-plasma/data/effects/defs\Howto_Plasma_hit.fxdef.json)
[FXDEF] applied overlay to 'Howto_Plasma_hit' (from mods/howto-plasma/data/effects/defs\Howto_Plasma_hit.fxdef.json)
[MOD] data/objects/effects_add.csv line 2: added weapon effect row 84 'Howto_Plasma_hit'
```

The effect is in the first column, so it plays at the end of the beam on hits and misses alike. The third column (`Generic_hit`) plays only when the shot hits a unit.

### Colour variants

A colour mod changes only the `curves` colour of the `cloneOf` effect. Keep `cloneOf`, `blend`, `alpha`, timing and the weapon row the same, so the variants differ in colour alone.

| Variant | `red` | `green` | `blue` | Look |
|---|---|---|---|---|
| A (recommended) | 0.2 | 1.0 | 0.3 | green plasma, the example above |
| B | 1.0 | 0.1 | 0.9 | magenta plasma |

Use a colour-capable class (`Fireball` here); `Lrg_ER_hit` ignores colour. Definitions load only from the active mod (`MC2_ACTIVE_MOD`), so the `*.fxdef.json` files of a variant mounted as a dependency or from the MODS column are mounted but not consumed, while its `effects_add.csv` and every other file follow the normal mod lookup (file level only, checked offline: `MODDING-12.5/colour mod keys stay mounted through the stock props guard` in `tests/unit/test_mission_environment.cpp`). Pair a green plasma with orange or brown tree variants rather than lime or teal foliage, which looks artificial in the low-angle camera.

## Best practices

**Do**

- Add a new effect with `cloneOf` and a new name when you want one weapon to look different. Changing a stock effect by name changes every weapon that shares it.
- Clone an effect whose class takes colour: single-effect classes (singleton, card, shape) and particle-cloud classes.
- Run `fxlint` before every start; it catches misspelt keys and bad types in seconds.

**Don't**

- Don't give `cloneOf` a name that already exists as the new `effect`: the file is skipped.
- Don't edit a copy of `effects.csv` to add a row. Add rows in `effects_add.csv`; replace `effects.csv` only to change a stock row.

**Debugging**

| What you see in `stderr.log` | Cause |
|---|---|
| `[FXDEF] cloneOf source effect not found; new effect not added: ...` | `cloneOf` names an effect that does not exist |
| `[FXDEF] cloneOf names an effect that already exists (drop cloneOf to overlay it); def skipped: ...` | the new `effect` name is already taken |
| `[FXDEF] effect name not found in loaded SpecLibrary (typo, or not in mc2.fx catalog): ...` | an overlay (no `cloneOf`) names an effect that does not exist. Names are not case-sensitive |
| `[FXDEF] unknown curve key 'alpah' (did you mean alpha/red/green/blue/scale/lifeSpan?): ...` | a misspelt key under `curves`; `fxlint` reports it as `FXD_UNKNOWN_CURVE` first |
| `[FXDEF] curve field 'red' unsupported for this effect's class: ...` | the effect's class ignores that field. `Lrg_ER_hit` does this for all four colours: try the overlay `docs/howto/examples/add-an-effect/Lrg_ER_hit.fxdef.json`, which `fxlint` passes but which changes no colour in the game |
| no `[FXDEF] mod '...'` line at all | the mod was switched on in the MODS column instead of with `MC2_ACTIVE_MOD`, or `MC2_LOG` was not set |

Any of these leaves the game running on the stock effects. After adding a file to a mod that was already loaded once, start with `MC2_REBUILD_MOD_CACHE=1`.

## Limits

- Effect definition files are read only from the mod named by `MC2_ACTIVE_MOD`: not from its dependencies, and not from add-ons switched on in the MODS column of the Game Rules screen. `effects_add.csv` and `compbas.csv` do load through every mounted mod.
- A new effect is a copy of an existing one with flat colour, alpha, scale (single-effect classes only), life span, blend and texture changed. It cannot add particles or emitters, or vary a value over time. For that you rebuild a whole `mc2.fx` with the `mc2fx` tool from the source repository and replace the file.
- The beam body is a separate weapon-bolt object and keeps its colour; only the effects named in the row change.
- `effects_add.csv` only appends. To change an existing row of `effects.csv`, replace that file whole.
- The keys `flipbook`, `erosion`, `distortion` and `light` are reserved and ignored.
- Weapon sounds are bound separately; see [add-a-sound.md](add-a-sound.md).

## Verification

- Run in the game on a development build that is part of 0.1.3: mission `howto_01` with `howto-weapons`, `howto-werewolf`, `howto-campaign` and `howto-plasma`, `MC2_FX_FORCE_SPAWN=loop`, a pulled-back camera (`docs/howto/examples/add-an-effect/bookmark_wide.json`, altitude 600, pitch 35, four directions). With `howto-plasma` the end of the beam was green; a control run with only `howto-campaign` showed the stock orange flash. The log had the four lines in "Check it worked".
- Run for this page: steps 4 and 5 from a copy of the 0.1.3 `modkit` folder inside a game folder (the output shown is from that run).
- Checked offline: `tests/fxlint/test_fxlint.py` (22 tests) and the unit test `fx_clone/added effect takes the next id and no stock id moves` (`tests/unit/test_vfx_native_playback.cpp`, on the 904-effect stock library).
- Not run: the New Campaign route to Howto Ridge with this mod; the "Debugging" lines other than `unknown curve key` (read from the code).

## Related

- [add-a-weapon.md](add-a-weapon.md): the Burst Laser and its `Special FX ID`.
- [add-a-sound.md](add-a-sound.md): weapon and mission sounds.
- [package-a-mod.md](package-a-mod.md): `mod.json`, dependencies and switching a mod on.
- [Effects modding reference](https://github.com/ThranduilsRing/mc2-vulkan-remastered/blob/main/docs/modding-effects.md) in the source repository.

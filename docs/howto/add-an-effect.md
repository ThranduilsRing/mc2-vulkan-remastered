<!-- doc-status: proved | mod-fx-2 2026-12-08 | status: green plasma seen in game, mod vs control PNG pair, build c48d6d93e, proofs G:/mc2-proofs/mod-fx-2/ -->
# How do I add or change an effect?

Goal: add a NEW effect (a green plasma impact, `Howto_Plasma_hit`) from a mod folder, point the Burst Laser at it, and know how to change a stock effect by name. No copy of the stock `mc2.fx` or `effects.csv` is needed.

Related pages: [add-a-weapon.md](add-a-weapon.md), [add-a-sound.md](add-a-sound.md), [add-a-mech.md](add-a-mech.md), [replace-a-texture.md](replace-a-texture.md). Background: `docs/modding-effects.md` in the source repository.

## You need

- The released game with the [add-a-weapon.md](add-a-weapon.md), [add-a-mech.md](add-a-mech.md) and [add-a-mission.md](add-a-mission.md) example mods built (`howto-weapons`, `howto-werewolf`, `howto-campaign`); the new mod depends on them so the Burst Laser is on a mech you can watch. Build them in that order: weapons, then mech, then mission and campaign (the mission page writes `howto-campaign`). Copy `mods/howto-plasma` to your game folder the same way (the script in step 3 does it).
- Python 3 and `tools/fxlint/fxlint.py` from the source repository (see "Before you start" in the [index](README.md)) to check your file (the game's log also reports mistakes).

## How an effect is chosen

A weapon row in `data/objects/compbas.csv` has a `Special FX ID` column holding an index. That index selects a row in `data/objects/effects.csv` (84 stock rows, ids 0-83), which names the beam or trail effect, the muzzle flash, the hit effect, an object number and the miss effect. Row 17: `Lrg_ER_hit, Lrg_ER_flare, Generic_hit, 466, Ground_Hit_Small` (Large ER Laser). The first name is the effect that rides the bolt or beam end, the third plays when the shot hits a unit, the fifth when it misses (lands on the ground). Each name is looked up in the effect library `data/effects/mc2.fx` (904 named effect specs).

## Three things a mod can do with effects

1. Bind a weapon to other existing names: a mod `compbas.csv` changes the `Special FX ID`; no effect change.
2. Override a stock effect by name: `data/effects/defs/<EffectName>.fxdef.json` with `"effect": "<stock name>"` and sparse fields (`texture`, `blend`, `curves`). Other weapons that share the effect change too.
3. Add a new effect: the same sidecar with `"cloneOf": "<existing effect>"` and a NEW `"effect"` name. The new effect is a copy of the source with your fields applied. It gets the next free id after the stock library (904, 905, ...), so no stock id moves. A new effect can be cloned from another new effect of the same mod.

To make a weapon use a new effect, add a weapon-effect row. `data/objects/effects_add.csv` (same columns as `effects.csv`, its own header line) is appended after the stock rows (first new id 84), and your mod's `compbas.csv` sets the weapon's `Special FX ID` to that id.

## Worked example: a green plasma Burst Laser

Files are in `docs/howto/examples/add-an-effect/` (`howto-plasma/` and `make_effect_mod.py`).

1. `howto-plasma/data/effects/defs/Howto_Plasma_hit.fxdef.json`:
   ```json
   { "effect": "Howto_Plasma_hit", "cloneOf": "Fireball", "blend": "additive",
     "curves": { "red": 0.2, "green": 1.0, "blue": 0.3, "alpha": 1.0 } }
   ```
2. `howto-plasma/data/objects/effects_add.csv` (one row, id 84):
   ```
   Id,PP2K Effect Name,PP2K Muzzle Flash Name,PP2K Hit Effect Name,Object Number,PP2K Miss Effect Name,Weapon Name
   84,Howto_Plasma_hit,Lrg_ER_flare,Generic_hit,466,Ground_Hit_Small,Howto plasma burst
   ```
3. `mod.json` depends on `howto-campaign`. `make_effect_mod.py` copies the folder into your mods folder and writes its one generated file, `compbas.csv` (the `howto-weapons` table with the Burst Laser's `Special FX ID` 17 changed to 84):
   ```
   py -3 docs/howto/examples/add-a-mission/extract_stock.py <game> work data/objects/effects.csv
   py -3 docs/howto/examples/add-an-effect/make_effect_mod.py work/data/objects/effects.csv <game>/mods
   ```
4. Lint the mod alone (no game, no catalog needed):
   ```
   py -3 tools/fxlint/fxlint.py <game>/mods/howto-plasma/
   ```
   Result: `fxlint: 1 file(s), 0 error(s), 0 warning(s)`. With `--catalog <mc2fx dump json>` it also checks the new name is not a stock name and that `cloneOf` exists.

## Check it worked

Verified by doing (offline, mod-fx-1):
- fxlint on the example mod: 0 errors. `tests/fxlint/test_fxlint.py`: 22 tests pass (clone add, chain, name exists, source missing, self clone, bad type, duplicate name).
- Unit test `fx_clone/added effect takes the next id and no stock id moves` (tests/unit/test_vfx_native_playback.cpp, on the 904-effect stock fixture): the copy gets id 904, every stock id and name is unchanged, the source is untouched, bad entries change nothing. See the hand-back for the box result.

RUN IN GAME, mod-fx-2 (build c48d6d93e, proofs `G:/mc2-proofs/mod-fx-2/`; `pair_impact_control_left_plasma_right.png` is the key picture, `control_4poses.png` / `plasma_4poses.png` are the full views): mission `howto_01` with the howto mods, `MC2_FX_FORCE_SPAWN=loop`, camera pulled back (alt 600, pitch 35, four azimuths, file `examples/add-an-effect/bookmark_wide.json`). Without `howto-plasma` the end of the Burst Laser beam shows the stock orange flash; with it the same spot shows a GREEN plasma burst. The beam itself stays orange (see Limits). The log shows `[FXDEF] added new effect 'Howto_Plasma_hit' id 904`, `applied overlay`, and `effects_add.csv ... added weapon effect row 84`.

Why earlier runs showed no effect (mod-proofs-3, mod-pages-1): the fixture fires each weapon at a ground point in the middle of its range class (tens of metres from the mech), and the old close camera did not include that point; the effect was always firing, off screen. Nothing was wrong in the engine. Also note: a shot at a ground point plays the weapon's MISS effect; the HIT effect (column 3) only plays on a real target, which the fixture does not use.

Earlier runs (history; colour classes): with `"cloneOf": "Lrg_ER_hit"` the log had four `[FXDEF] curve field 'red' (and green, blue, alpha) unsupported for this effect's class` lines, because `Lrg_ER_hit` is not a card, singleton or particle-cloud effect, so no colour could be set. The example clones the stock `Fireball`, a particle-cloud effect, which the colour code accepts (`mclib/fx_def_registry.cpp`, `fxdefSetCurveByName`). The steps that were run:
1. Install the mods above into the game's `mods/` (howto-weapons, howto-werewolf, howto-campaign, howto-plasma).
2. Environment: `MC2_ACTIVE_MOD=howto-plasma`, `MC2_FX_FORCE_SPAWN=loop`, `MC2_LOG=1` (add `MC2_REBUILD_MOD_CACHE=1` the first time). Mission `howto_01` (needs `--allow-any-mission`): `py -3 scripts/run_smoke.py --exe <game>/mc2.exe --mission howto_01 --allow-any-mission --duration 20`.
3. Expected log lines (stderr): `[FXDEF] added new effect 'Howto_Plasma_hit' id 904 (clone of 'Fireball', from ...)`, then `[FXDEF] applied overlay to 'Howto_Plasma_hit'`, and `[MOD] .../effects_add.csv line 2: added weapon effect row 84 'Howto_Plasma_hit'`. They print again at the start of each later mission (the library is rebuilt then).
4. Screenshot: use `examples/add-an-effect/bookmark_wide.json` (`--capture-bookmark`, `--capture-out`), a pulled-back oblique view that includes the point where the shot lands (a close camera on the mech misses it). The Burst Laser's end-of-beam effect is green; the other lasers are unchanged. Do the same run once with only `howto-campaign` active as the control.
5. Failure checks: rename `cloneOf` to a missing name: `[FXDEF] cloneOf source effect not found ...`; set `effect` to `Lrg_ER_hit` with `cloneOf`: `[FXDEF] cloneOf names an effect that already exists ...`; the game keeps running on stock effects either way.

## Common mistakes

- Misspelling a curve key (`alpah`): the game logs `[FXDEF] curve field ... unsupported`; fxlint catches it first.
- A plain overlay (no `cloneOf`) with a name not in the library: `effect name not found`. Names are case-insensitive.
- `cloneOf` with a name that already exists: skipped, with a log line.
- `scale` works only on single-effect classes; `red`, `green`, `blue`, `alpha` work on single-effect (singleton, card, shape) and particle-cloud classes only. The log says `curve field ... unsupported for this effect's class` when a clone ignores them, as `Lrg_ER_hit` does.
- Changing a stock effect also changes every weapon that shares it. Add a new effect instead.
- Not setting `MC2_REBUILD_MOD_CACHE=1` after adding a file to an already indexed mod.

## Limits

- The sidecar changes the named effect only. The beam body is a separate weapon-bolt object and keeps its colour (orange here); only the effect in the column you point at changes. In the example the green replaces the end-of-beam burst.

- A new effect is a copy of an existing one with flat colour, alpha, scale (some classes), life span, blend and texture changed. It cannot add particles, emitters or a time-varying curve. For that, build a whole `mc2.fx` with `tools/mc2fx` (source repository only) and replace the file.
- `effects_add.csv` rows only append; to change an existing row of `effects.csv`, replace that file.
- Flipbook, erosion, distortion and light keys in the sidecar are reserved and ignored.
- Sounds for a weapon are bound separately; see [add-a-sound.md](add-a-sound.md).

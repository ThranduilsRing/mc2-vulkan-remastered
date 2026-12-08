<!-- doc-status: partial | mod-pages-1 2026-12-08 | status: clone, effects_add row and weapon wiring verified in game by log (build ff9fab9be); the green colour was NOT seen in any capture, treat the colour as unproven -->
# How do I add or change an effect?

Goal: add a NEW effect (a green plasma impact, `Howto_Plasma_hit`) from a mod folder, point the Burst Laser at it, and know how to change a stock effect by name. No copy of the stock `mc2.fx` or `effects.csv` is needed.

Related pages: [add-a-weapon.md](add-a-weapon.md), [add-a-sound.md](add-a-sound.md), [add-a-mech.md](add-a-mech.md), [replace-a-texture.md](replace-a-texture.md). Background: `docs/modding-effects.md` in the source repository.

## You need

- The released game with the [add-a-weapon.md](add-a-weapon.md), [add-a-mech.md](add-a-mech.md) and [add-a-mission.md](add-a-mission.md) example mods built (`howto-weapons`, `howto-werewolf`, `howto-campaign`); the new mod depends on them so the Burst Laser is on a mech you can watch.
- Python 3 and `tools/fxlint/fxlint.py` from the source repository to check your file (the game's log also reports mistakes).

## How an effect is chosen

A weapon row in `data/objects/compbas.csv` has a `Special FX ID` column holding an index. That index selects a row in `data/objects/effects.csv` (84 stock rows, ids 0-83), which names the beam or trail effect, the muzzle flash, the hit effect, an object number and the miss effect. Row 17: `Lrg_ER_hit, Lrg_ER_flare, Generic_hit, 466, Ground_Hit_Small` (Large ER Laser). Each name is looked up in the effect library `data/effects/mc2.fx` (904 named effect specs).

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

RUN IN GAME, mod-proofs-3 (build 74c08e0d9, proof `G:/mc2-proofs/mod-proofs-3/fx_with*`): fixture fixed (mission `howto_01` with howto-weapons, howto-werewolf, howto-campaign and howto-plasma, `MC2_ACTIVE_MOD=howto-plasma`, `MC2_FX_FORCE_SPAWN=loop`). The log shows the clone and the weapon row working: `[FXDEF] added new effect 'Howto_Plasma_hit' id 904 (clone of 'Fireball', ...)`, `[FXDEF] applied overlay`, `[MOD] ... effects_add.csv line 2: added weapon effect row 84`, and the forced volleys fire. In three captures (frames 320, 345, 431) the muzzle flashes, beams and ground hits are visible but NONE is green, so the green colour change is STILL NOT SEEN; no with-versus-without comparison was possible. Treat the colour claim as unproven.

RE-RUN mod-pages-1 (build ff9fab9be, mission `howto_01`, 4 camera poses at scenario frame 345, with `howto-plasma` against a `howto-campaign`-only control; proof `G:/mc2-proofs/mod-pages-1/fx/`): the log again shows the clone (`added new effect 'Howto_Plasma_hit' id 904`), the overlay and the `effects_add.csv` row (`added weapon effect row 84`). In the captures the forced volleys produce one beam streak and no impact effect at all, with the plasma mod or without it, so there is no frame in which a green impact could be compared. A second run with the clone also placed in the muzzle-flash column was pixel-identical to the first. WHAT THIS MEANS FOR YOU: the mod loads and the weapon is wired without errors, but this page has not shown that the colour override turns the impact green in game. Do not rely on `red`/`green`/`blue` on a clone until you see it yourself; `blend`, `texture`, `alpha`, `scale` and `lifeSpan` are equally unproven in pixels.

Earlier run (proof `G:/mc2-proofs/mod-proofs-1/fx/`), result: partly working. With `"cloneOf": "Lrg_ER_hit"` the log had four `[FXDEF] curve field 'red' (and green, blue, alpha) unsupported for this effect's class` lines, because `Lrg_ER_hit` is not a card, singleton or particle-cloud effect, so no colour could be set. The example now clones the stock `Fireball`, a particle-cloud effect, which the colour code accepts (`mclib/fx_def_registry.cpp`, `fxdefSetCurveByName`). NOT yet seen in game: a re-run with the `Fireball` clone logged no `unsupported` lines, but the green plasma was not captured, because the capture fixture did not add the clone (`effect name not found in loaded SpecLibrary`) and does not fire the Burst Laser. Treat this page as unproven until a run shows the green effect. The steps that were run:
1. Install the mods above into the game's `mods/` (howto-weapons, howto-werewolf, howto-campaign, howto-plasma).
2. Environment: `MC2_ACTIVE_MOD=howto-plasma`, `MC2_FX_FORCE_SPAWN=loop`, `MC2_LOG=1` (add `MC2_REBUILD_MOD_CACHE=1` the first time). Mission `howto_01` (needs `--allow-any-mission`): `py -3 scripts/run_smoke.py --exe <game>/mc2.exe --mission howto_01 --allow-any-mission --duration 20`.
3. Expected log lines (stderr): `[FXDEF] added new effect 'Howto_Plasma_hit' id 904 (clone of 'Fireball', from ...)`, then `[FXDEF] applied overlay to 'Howto_Plasma_hit'`, and `[MOD] .../effects_add.csv line 2: added weapon effect row 84 'Howto_Plasma_hit'`. They print again at the start of each later mission (the library is rebuilt then).
4. Screenshot: low oblique camera (elevation 10-15 degrees) on the Werewolf variant while the loop fixture fires; the Burst Laser's hit effect should be green, the other lasers (blue-white) unchanged.
5. Failure checks: rename `cloneOf` to a missing name: `[FXDEF] cloneOf source effect not found ...`; set `effect` to `Lrg_ER_hit` with `cloneOf`: `[FXDEF] cloneOf names an effect that already exists ...`; the game keeps running on stock effects either way.

## Common mistakes

- Misspelling a curve key (`alpah`): the game logs `[FXDEF] curve field ... unsupported`; fxlint catches it first.
- A plain overlay (no `cloneOf`) with a name not in the library: `effect name not found`. Names are case-insensitive.
- `cloneOf` with a name that already exists: skipped, with a log line.
- `scale` works only on single-effect classes; `red`, `green`, `blue`, `alpha` work on single-effect (singleton, card, shape) and particle-cloud classes only. The log says `curve field ... unsupported for this effect's class` when a clone ignores them, as `Lrg_ER_hit` does.
- Changing a stock effect also changes every weapon that shares it. Add a new effect instead.
- Not setting `MC2_REBUILD_MOD_CACHE=1` after adding a file to an already indexed mod.

## Limits

- A new effect is a copy of an existing one with flat colour, alpha, scale (some classes), life span, blend and texture changed. It cannot add particles, emitters or a time-varying curve. For that, build a whole `mc2.fx` with `tools/mc2fx` (source repository only) and replace the file.
- `effects_add.csv` rows only append; to change an existing row of `effects.csv`, replace that file.
- Flipbook, erosion, distortion and light keys in the sidecar are reserved and ignored.
- Sounds for a weapon are bound separately; see [add-a-sound.md](add-a-sound.md).

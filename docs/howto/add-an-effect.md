<!-- doc-status: current | howto-b 2026-12-07 | status: retune path performed; brand-new effect not possible from the released game -->
# How do I add or change an effect?

Goal: change how a weapon impact looks (the large ER laser hit becomes green) with a one-file mod, and learn what binding a weapon to an effect means.

Related pages: [add-a-weapon.md](add-a-weapon.md), [add-a-sound.md](add-a-sound.md), [add-a-mech.md](add-a-mech.md), [replace-a-texture.md](replace-a-texture.md). Background: `docs/modding-effects.md` and `docs/gosfx-modder-dropin-path.md` in the source repository.

## You need

- The released game.
- Python 3 and `tools/fxlint/fxlint.py` from the source repository to check your file. Without it, the game's log still tells you about mistakes.
- No other tools. The editor for effect specs, `tools/mc2fx`, is only in the source repository and is only needed for a new effect name (see Limits).

## How an effect is chosen

A weapon row in `data/objects/compbas.csv` has an `FX` column holding an index. That index selects a row in `data/objects/effects.csv`, which names the trail or beam effect, the muzzle flash, the hit effect, an object number and the miss effect. Example row 17: `Lrg_ER_hit, Lrg_ER_flare, Generic_hit, 466, Ground_Hit_Small` (the Large ER Laser). Each name is looked up in the effect library `data/effects/mc2.fx`, a binary file of 904 named effect specs.

Two ways to change a weapon's look:

1. Bind the weapon to different existing effect names: edit the `FX` column (in `compbas.csv`) and/or the row in `effects.csv`. That is a data-only edit. The Burst Laser in [add-a-weapon.md](add-a-weapon.md) is bound this way, to index 17.
2. Retune the effect itself with a sidecar file `data/effects/defs/<EffectName>.fxdef.json`. It overlays the named effect: texture, blend mode and flat values for colour, alpha, scale and life span.

## Worked example: a green Lrg_ER_hit

1. Create `mods/howto-effect/data/effects/defs/Lrg_ER_hit.fxdef.json`:
   ```json
   {
     "effect": "Lrg_ER_hit",
     "blend": "additive",
     "curves": { "red": 0.2, "green": 1.0, "blue": 0.3, "alpha": 1.0 }
   }
   ```
2. Create `mods/howto-effect/mod.json`:
   ```json
   {
     "id": "howto-effect",
     "name": "How-to example: green laser impact",
     "type": "assets",
     "version": "1.0.0",
     "description": "Retints the Lrg_ER_hit impact effect green.",
     "dependencies": []
   }
   ```
   Both files are in `docs/howto/examples/add-an-effect/`.
3. Lint it. The exit code is 0 for a clean file:
   ```
   py -3 tools/fxlint/fxlint.py mods/howto-effect/
   ```
   My run printed `fxlint: 1 file(s), 0 error(s), 0 warning(s)`.
4. Start the game with `MC2_ACTIVE_MOD=howto-effect` and fire a Large ER laser (or the Burst Laser from [add-a-weapon.md](add-a-weapon.md), which shares the effect index) at something. The log prints a line starting `[FXDEF] applied overlay to 'Lrg_ER_hit'`.

## Check it worked

fxlint passed (0 errors). The game run that should print the `[FXDEF] applied overlay` line did not complete: the test machine was held by another lane for 600 s. So the in-game result is NOT verified, and I have no screenshot for this page. Check the log line yourself.

## Common mistakes

- Misspelling a curve key (`alpah`). The game logs `[FXDEF] curve field ... unsupported` and keeps the stock value; fxlint catches it first.
- An effect name that is not in the library: the log says `effect name not found`. Names are case-insensitive but must exist.
- Expecting `scale` on every effect: it works only on some effect classes. `red`, `green`, `blue` and `alpha` work everywhere.
- A change that also hits other weapons: the effect is shared. Index 17 is the Large ER Laser's, so changing `Lrg_ER_hit` retints that laser as well as the Burst Laser. Bind a weapon to a spare `effects.csv` row to separate them.
- Not setting `MC2_REBUILD_MOD_CACHE=1` after adding a file to a mod that was already indexed.

## Limits

- A sidecar changes an existing effect. It cannot create a new effect name, add particles, or change a curve over time (curves are one flat value).
- A new effect name needs the whole `mc2.fx` library replaced by a rebuilt one (`tools/mc2fx build` applies sparse edits to a copy of the stock file). No tool authors a spec from scratch, and the build tool is only in the source repository. I did not try the whole-library route.
- Flipbook, erosion, distortion and light keys in the sidecar are reserved and ignored.
- Sounds for a weapon are bound separately; see [add-a-sound.md](add-a-sound.md).

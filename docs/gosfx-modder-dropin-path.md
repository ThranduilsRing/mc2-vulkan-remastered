<!-- doc-status: current | reviewed:2026-12-08 -->
# Weapon effect binding reference

This page is the reference for how a weapon finds its visual effects, and for the whole-library route: shipping your own `data/effects/mc2.fx`. Most mods need neither the whole library nor a rebuild. To retune an effect or add a new one as a retuned copy, use a sidecar ([modding-effects.md](modding-effects.md)); for a step-by-step example that adds an effect and puts it on a weapon, follow [howto/add-an-effect.md](howto/add-an-effect.md).

## Concepts

- **Binding.** A weapon row names a row of `effects.csv`; that row names the effects by text. Changing which effect a weapon plays is a csv edit.
- **Effect library.** `data/effects/mc2.fx` is one binary file with 904 named effect specifications. The game loads it whole at start-up, then applies the sidecars on top (`code/mechcmd2.cpp`).
- **Whole-library route.** A mod can ship its own `mc2.fx`. It replaces the game's file whole, so it must hold every effect the game uses. `tools/mc2fx` edits and writes this file; it is in the source repository and is not in the `modkit`.

## Part 1 — Binding (works today, CSV only)

A weapon goes from its row to an effect in four steps:

| Step | File | What links it |
|---|---|---|
| 1 | `data/objects/compbas.csv`, the weapon's row | `Special FX ID`: a row number of `effects.csv` |
| 2 | `data/objects/effects.csv`, or a mod's `data/objects/effects_add.csv` | That row's names: the effect on the bolt or beam end, the muzzle flash, the hit on a unit, and the miss; plus the bolt's object number |
| 3 | `data/effects/mc2.fx` plus sidecars | Each name is looked up by name, case-insensitively (`EffectLibrary::Find`) |
| 4 | the bolt object's `.fit` | `HitEffect` and `MissEffect`: object numbers of the explosions the bolt makes when it lands (`code/weaponbolt.cpp`) |

The columns the game reads from each `effects.csv` row, from `WeaponEffects::init` in `mclib/weaponfx.cpp`:

```cpp
	auto readRow = [](CSVFile &file, long line, EffectData &row)
	{
		file.readString(line,2,row.effectName,49);
		file.readString(line,3,row.muzzleFlashName,49);
		file.readString(line,4,row.hitEffectName,49);
		file.readString(line,6,row.missEffectName,49);
		file.readLong(line,5,row.effectObjNum);
	};
```

The first line of the file is a header and is skipped. Row numbers count from 0 on the second line; the stock file has rows 0 to 83. A stock row, as quoted in [howto/add-an-effect.md](howto/add-an-effect.md):

```
17,Lrg_ER_hit,Lrg_ER_flare,Generic_hit,466,Ground_Hit_Small,Large ER Laser
```

### Edit points

To point a weapon at different effects, put the changed files in your mod:

| To change | Edit | Notes |
|---|---|---|
| Which effect row a weapon uses | `mods/<id>/data/objects/compbas.csv`, `Special FX ID` on the weapon's row | A mod's `compbas.csv` replaces the game's whole; see [howto/add-a-weapon.md](howto/add-a-weapon.md) |
| Add a new effect row | `mods/<id>/data/objects/effects_add.csv`, same columns, own header line | Its rows are numbered after the stock rows, so no stock number moves |
| Change a stock effect row | a whole `mods/<id>/data/objects/effects.csv` | Keep every row in place: the row number is the id |
| Change the effect itself | a sidecar in `mods/<id>/data/effects/defs/` | See [modding-effects.md](modding-effects.md) |

Reusing effects that already exist needs only the csv edits. Nothing is rebuilt.

With `MC2_LOG=1`, the game prints one stderr line per added row:

```
[MOD] <path>effects_add.csv line 2: added weapon effect row 84 'Howto_Plasma_hit'
```

An added row with an empty effect name is kept as an inert `NONE` row, so later row numbers do not move.

## Part 2 — Replacing the whole effect library

Use this route only for what a sidecar cannot do: a new particle layout, new emitters, a class change, or curves that vary over the effect's life.

### How the game finds the file

The game opens `data/effects/mc2.fx` through the normal mod lookup, so `mods/<id>/data/effects/mc2.fx` in the active mod or a dependency replaces the game's file. Effects not in your file no longer exist, and every name in `effects.csv` must still resolve. Sidecars still apply on top of your file.

### `tools/mc2fx`

`mc2fx` reads and writes `mc2.fx` without the game. Build it from the source repository with the CMake option `-DENABLE_MC2FX=ON` and the target `mc2fx`. Its usage text, from `tools/mc2fx/main.cpp`:

```
mc2fx — gosFX effect blob inspector
  mc2fx dump    [--full] <mc2.fx> [out.json]   dump catalog (--full = per-curve values)
  mc2fx rebuild <in.fx>  <out.fx>              Load->Save round-trip + byte-compare
  mc2fx compare <in.fx>                       offline native/legacy semantic comparison
  mc2fx build   <base.fx> <patch.json> <out.fx> apply JSON edits + re-emit
  mc2fx clone   <base.fx> <srcName> <newName> <out.fx>  duplicate+rename an effect
  mc2fx new     <base.fx> <type> <newName> <out.fx>     blank effect from a type
    concrete types: PointCloud ShardCloud CardCloud EffectCloud
                    Card Tube DebrisCloud PointLight
```

A `patch.json` for `build`:

```json
{ "edits": [ { "effect": "PPC_Trail",
               "set": { "m_lifeSpan": { "type": "constant", "value": 7.5 } } } ] }
```

`tools/mc2fx_preview` (CMake option `-DENABLE_MC2FX_PREVIEW=ON`) lists the effects in a file and plots their curves over the effect's age. It draws curves, not particles.

## Examples

Add a renamed copy of `PPC_Trail` with a longer life, then bind it. Run from the game folder, with the `mc2fx.exe` you built on your `PATH`:

```
mc2fx clone data\effects\mc2.fx PPC_Trail Plasma_Trail my.fx
mc2fx build my.fx patch.json my2.fx
copy my2.fx mods\my-fx\data\effects\mc2.fx
```

Here `patch.json` names `Plasma_Trail`. Then add an `effects_add.csv` row that names `Plasma_Trail`, and set the weapon's `Special FX ID` to that row's number, as in Part 1. A renamed copy with flat retuned values is simpler as a sidecar with `cloneOf`; see [modding-effects.md](modding-effects.md).

## Limits

- A mod's `mc2.fx` replaces the library whole. Two mods that each ship one cannot be combined; the first one found wins.
- `mc2fx build` sets constant curves only. Keyframed curves, textures, blend states and emitter physics are not editable with it.
- `mc2fx new` makes only the concrete types listed above. It cannot insert, delete or rename stock effects in place.
- A `rebuild` round trip is not byte-exact: colours can move by about one step.
- `effects.csv` row numbers are ids. Inserting a row renumbers every row after it; append with `effects_add.csv` instead.

## Verification

- Read in code at release 0.1.3: the binding chain, the `effects.csv` columns and the `[MOD]` line (`mclib/weaponfx.cpp`), the library load and sidecar order (`code/mechcmd2.cpp`), and the `mc2fx` usage text.
- The `effects_add.csv` row 84 line and the bound effect were seen in game for [howto/add-an-effect.md](howto/add-an-effect.md).
- Not run for this page: `mc2fx` and `mc2fx_preview`, and a whole-library mod in game.

## Related

- [modding-effects.md](modding-effects.md): sidecar fields, `cloneOf`, `fxlint`.
- [howto/add-an-effect.md](howto/add-an-effect.md): a new effect on a weapon, step by step.
- [howto/add-a-weapon.md](howto/add-a-weapon.md) and [modding-weapons.md](modding-weapons.md): weapon rows and `Special FX ID`.
- [modding-animations.md](modding-animations.md): mech animation clips, which are separate from effects.

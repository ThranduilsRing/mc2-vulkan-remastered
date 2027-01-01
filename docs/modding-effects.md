<!-- doc-status: current | reviewed:2026-12-08 -->
# Effect sidecar reference (`.fxdef.json`)

This page is the reference for effect sidecars: small JSON files that retune a weapon or explosion effect, switch one off, or add a new effect as a retuned copy, without rebuilding the engine and without shipping the 904-effect `data/effects/mc2.fx` library. For a step-by-step example that adds a new effect and puts it on a weapon, follow [howto/add-an-effect.md](howto/add-an-effect.md).

![Left: the stock orange flash where a Burst Laser shot lands. Right: the same shot with the example mod, which points the weapon at a new green effect cloned from Fireball](images/modding-effects-cloneof-plasma.jpg)

## Concepts

- **Effect.** Every visual effect (muzzle flash, explosion, smoke trail, spark burst) is a named gosFX spec in `data/effects/mc2.fx`. A spec has a texture, a blend mode, and curves sampled over the effect's life: colour, alpha, scale and life span.
- **Binding.** A weapon reaches its effects by name through two tables: its `Special FX ID` in `data/objects/compbas.csv` selects a row of `data/objects/effects.csv`, which names the effects. The whole chain is in [gosfx-modder-dropin-path.md](gosfx-modder-dropin-path.md). This page is about changing the effect itself.
- **Sidecar.** One `.fxdef.json` file per effect you change, named after the effect. At load the game applies each sidecar to the spec with that name (`mclib/fx_def_registry.cpp`). Sidecars are always read; there is no switch.
- **Overlay or clone.** A sidecar without `cloneOf` changes an existing effect, and every weapon that uses it. A sidecar with `cloneOf` adds a new effect, copied from an existing one, and leaves the source alone.

## File location

```
mods/<your-mod>/data/effects/defs/<EffectName>.fxdef.json
```

The base game reads `data/effects/defs/` too; mod files win on the same effect name. Only the active mod's folder is read: the mod named by `ActiveMod` in `options.cfg` (or `MC2_ACTIVE_MOD`). Sidecars in a dependency mod, or in a mod switched on only as an add-on, are not loaded (read in code, `mclib/fx_def_registry.cpp`; not run). `<EffectName>` and the `"effect"` value match the spec name case-insensitively, the same way `effects.csv` names do.

## Fields

| Field | Type | Meaning |
|---|---|---|
| `effect` | string, required | The effect to change. Without `cloneOf` it must already exist; with `cloneOf` it must not. |
| `cloneOf` | string | Add `effect` as a copy of this existing effect (stock, or another new effect of the same mod), then apply the other fields to the copy. |
| `disabled` | bool | `true` sets the life span to 0, so the effect plays as nothing. |
| `texture` | string | A texture name, looked up the same way the stock loader looks up effect textures (the `data/tgl/` search). Relative only: no drive, no `..`. |
| `blend` | `"additive"` or `"alpha"` | Additive brightens (fire, sparks, energy); alpha blends normally (smoke, dust). |
| `curves` | object | Flat values that replace a whole curve. Keys `alpha`, `red`, `green`, `blue`, `scale`, `lifeSpan` (any case). A value is a number or `{"value": <number>}`. |

The `flipbook`, `erosion`, `distortion` and `light` keys are reserved: they are accepted and ignored. Other unknown top-level keys are ignored too.

### Which curves each effect class accepts

`fxdefSetCurveByName` in `mclib/fx_def_registry.cpp` decides by the effect's class:

| Class | `lifeSpan` | `red` `green` `blue` `alpha` | `scale` |
|---|---|---|---|
| Singleton, Card, Shape | yes | yes | yes |
| ParticleCloud, PointCloud, SpinningCloud, ShardCloud, PertCloud, CardCloud, ShapeCloud, EffectCloud | yes | yes | no |
| Tube, DebrisCloud, PointLight | yes | no | no |

A curve the class does not accept is skipped with `[FXDEF] curve field '<key>' unsupported for this effect's class: <effect>`. The stock `Fireball` is a cloud effect, so it takes colour but not `scale`. `Lrg_ER_hit` takes no colour.

## Adding a new effect with `cloneOf`

The example mod `docs/howto/examples/add-an-effect/howto-plasma/` (in the modkit) adds `Howto_Plasma_hit` in `data/effects/defs/Howto_Plasma_hit.fxdef.json`:

```json
{
  "effect": "Howto_Plasma_hit",
  "cloneOf": "Fireball",
  "blend": "additive",
  "curves": { "red": 0.2, "green": 1.0, "blue": 0.3, "alpha": 1.0 }
}
```

- The copy takes the next free effect id after the stock library (904, 905, ... in name order). No stock id moves.
- A clone whose name already exists, or whose source is missing, is skipped with a log line, and the game keeps running on stock data.
- A new effect can be cloned from another new effect of the same mod.

To put a weapon on the new effect, the mod adds a weapon-effect row with `data/objects/effects_add.csv`: the same columns as `effects.csv`, with its own header line. Its rows are appended after the 84 stock rows (ids 0 to 83), so the first added row is 84. The example's file:

```
Id,PP2K Effect Name,PP2K Muzzle Flash Name,PP2K Hit Effect Name,Object Number,PP2K Miss Effect Name,Weapon Name
84,Howto_Plasma_hit,Lrg_ER_flare,Generic_hit,466,Ground_Hit_Small,Howto plasma burst
```

The mod's `compbas.csv` then sets the weapon's `Special FX ID` to 84. The stock `effects.csv` is not copied.

## Log lines

The game prints these to stderr when it is started with `MC2_LOG=1` (without it, output is discarded):

| Line | Meaning |
|---|---|
| `[FXDEF] mod '<id>': N def(s) merged (total N)` | the mod's sidecars were found |
| `[FXDEF] applied overlay to '<effect>' (from <file>)` | a sidecar matched and changed the effect |
| `[FXDEF] added new effect '<effect>' id N (clone of '<source>', from <file>)` | a `cloneOf` effect exists |
| `[MOD] <file> line 2: added weapon effect row 84 '<effect>'` | an `effects_add.csv` row was added |
| `[FXDEF] effect name not found in loaded SpecLibrary (typo, or not in mc2.fx catalog): <effect>` | an overlay names no existing effect |
| `[FXDEF] unknown curve key 'alpah' (did you mean alpha/red/green/blue/scale/lifeSpan?): <effect>` | a misspelled curve key; that key is ignored |
| `[FXDEF] cloneOf names an effect that already exists ...` / `[FXDEF] cloneOf source effect not found ...` | the clone was skipped |

A field the game cannot use is skipped and the rest of the sidecar still applies. Nothing in a sidecar stops the mission from loading.

## Checking sidecars with `fxlint`

`tools/fxlint/fxlint.py` (in the modkit) checks the same files the game reads, before you start the game. It needs Python 3 only. Run it from the modkit folder; the game's mods folder is one level up:

```
py -3 tools/fxlint/fxlint.py ..\mods\howto-plasma\
```

A target can be one file, a `defs` folder, or a mod folder (it finds `data/effects/defs/` inside). Exit code 0 means no errors; warnings do not fail. On the example mod it prints `fxlint: 1 file(s), 0 error(s), 0 warning(s)  (note: no --catalog given, FXD_EFFECT_NAME_UNRESOLVED skipped)`.

`--catalog <file.json>` also checks effect names against the real library. The catalog is the output of `mc2fx dump`, a tool you build from the source repository (see [gosfx-modder-dropin-path.md](gosfx-modder-dropin-path.md)); the release does not ship it.

| Code | Meaning |
|---|---|
| `FXD_UNREADABLE` | the file cannot be read |
| `FXD_PARSE_ERROR` | broken JSON (trailing comma, unterminated string) |
| `FXD_ROOT_NOT_OBJECT` | the top level is not a JSON object |
| `FXD_MISSING_EFFECT_NAME` | `effect` missing or empty |
| `FXD_BAD_TYPE` | a field has the wrong JSON type, such as `"disabled": "yes"` |
| `FXD_BAD_BLEND` | `blend` is not `additive` or `alpha` |
| `FXD_TEXTURE_UNSAFE_PATH` | `texture` is absolute or contains `..` |
| `FXD_UNKNOWN_CURVE` | a key under `curves` is not a known curve; suggests the closest name |
| `FXD_CURVE_BAD_VALUE` | a curve value is not a number |
| `FXD_CLONE_SELF` | `cloneOf` equals `effect` |
| `FXD_CLONE_DUPLICATE_NAME` | two sidecars add the same new name |
| `FXD_CLONE_NAME_EXISTS` | with `--catalog`: a `cloneOf` name is already a stock effect |
| `FXD_CLONE_SOURCE_UNRESOLVED` | with `--catalog`: the `cloneOf` source is neither stock nor added by the same mod |
| `FXD_EFFECT_NAME_UNRESOLVED` | with `--catalog`: the name is not in the library |
| `FXD_UNKNOWN_TOP_KEY` | warning: an unknown top-level key |
| `FXD_FLIPBOOK_NONSQUARE` | warning: a `flipbook` with columns not equal to rows |

`fxlint` checks the shape of the file, not which curves an effect's class accepts; the game reports that at load (see the class table above).

The source repository has a broken example mod, `tests/fxlint/fixtures/sample_bad_mod/`, with seven broken files. `fxlint` reports six errors on it, and the seventh (`FXD_EFFECT_NAME_UNRESOLVED`) with `--catalog tests/fxlint/fixtures/sample_catalog.json`.

## Examples

**Retune a stock effect.** The source repository's `mods/my-explosions/` changes the stock `Fireball` everywhere it is used. Its whole content is `mod.json` and `data/effects/defs/Fireball.fxdef.json`:

```json
{
  "effect": "Fireball",
  "blend": "additive",
  "curves": {
    "red": 1.0,
    "green": 0.55,
    "blue": 0.15,
    "alpha": 0.9
  }
}
```

To make it yourself, create `mods\my-explosions\data\effects\defs\Fireball.fxdef.json` with that text and a `mods\my-explosions\mod.json` such as `{ "id": "my-explosions", "name": "My Explosions", "version": "1.0.0" }`.

**Add a new effect and bind it.** [howto/add-an-effect.md](howto/add-an-effect.md) builds `howto-plasma` (above) on top of the how-to weapon, mech and mission mods.

**Look at the result.** Start the game from a Command Prompt in the game folder:

```
set MC2_ACTIVE_MOD=my-explosions
set MC2_LOG=1
set MC2_DEV=1
set MC2_FX_FORCE_SPAWN=loop
mc2.exe -mission mc2_01 >stderr.log 2>&1
```

`MC2_FX_FORCE_SPAWN=loop` is a test fixture: one mech fires its whole weapon bank again and again at a ground point in the middle of each weapon's range, so pull the camera back to see where the shots land. A shot at the ground plays the weapon's miss effect; the hit effect only plays on a real target. Then look in `stderr.log` for the `[FXDEF]` lines. Edits need a restart of the game; there is no live reload. After adding files to a mod that was already loaded once, start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1`.

TODO(screenshot): the stock `Fireball` next to the `my-explosions` retune, same view.

## Limits

- A new effect is a copy. It cannot add particles or emitters or change the class. A wholly new layout needs a whole `mc2.fx` made with `tools/mc2fx` (source repository); see [gosfx-modder-dropin-path.md](gosfx-modder-dropin-path.md).
- Curves are flat values only: no fade in or out over the effect's life. `tools/mc2fx build` can edit curves offline.
- The beam or bolt body of a weapon is a separate object and keeps its colour; a sidecar changes the named effect only.
- `effects_add.csv` only appends rows. To change a stock row, ship a whole `effects.csv`.
- Flipbook, erosion, distortion and light keys are reserved and do nothing yet.

## Verification

- Run in a game build for the how-to example (release 0.1.3 code): `[FXDEF] added new effect 'Howto_Plasma_hit' id 904 (clone of 'Fireball', ...)`, `applied overlay`, the `effects_add.csv` row 84 line, and the green burst in the picture above.
- Offline at this release: the fxlint tests (source repository only) pass (22 tests); `fxlint` results on `howto-plasma`, `my-explosions` and the broken fixtures are as quoted above.
- Read in code only: the class table, the field rules, the other log lines.
- Not run for this page: the `my-explosions` retune in game.

## Related

- [howto/add-an-effect.md](howto/add-an-effect.md): the step-by-step example.
- [gosfx-modder-dropin-path.md](gosfx-modder-dropin-path.md): weapon-to-effect binding and the whole-library route.
- [modding-animations.md](modding-animations.md): the firing and hit gestures of a mech are separate from its effects; changing one never needs the other.
- [modding-weapons.md](modding-weapons.md) and [howto/add-a-weapon.md](howto/add-a-weapon.md): weapons and their `Special FX ID`.
- [modding-guide.md](modding-guide.md): textures and meshes.

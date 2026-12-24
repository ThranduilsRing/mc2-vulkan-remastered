<!-- doc-status: current | reviewed:2026-12-08 -->
# Modding and development guide

This page is the map of everything you can change in MechCommander 2: Vulkan Remaster. It names the right page for each job, explains the mod system that every job shares, and keeps the reference that applies to all mods in one place: how a mod is switched on, the switches that make unit and weapon data live, the example mods, and the debug keys. The second half is for contributors who build the engine from source.

If you want to play downloaded Magic, Omnitech or Wolfman campaigns, read [Import community campaigns](modding/IMPORT-CAMPAIGNS.md) and the [campaign status table](modding/campaign-import-status.md) instead.

## Concepts

- **A mod is a folder.** It sits in `mods/` in the game folder, next to `mc2.exe`, and holds a `mod.json` and a `data/` tree. A file in the mod's `data/` replaces the game's file at the same path, whole. Only `data/model_overrides/models.json` is combined across mods. See [howto/package-a-mod.md](howto/package-a-mod.md).
- **Load order is first match wins:** the active mod, then its `dependencies` in the order listed, then the extra layers in `MC2_MOD_DEPS`, then the base game (loose files, then the `.mc2pak` archives). The order the game used is printed as a `[mod] load order (lowest to highest priority): ...` line.
- **Some data needs a switch.** New weapons written as equipment definitions, and edits to existing ones, only take effect with the unit and equipment switches below. A plain replacement `.csv` or `.fit` needs no switch.
- **The how-to pages are the tutorials.** Each one is one job with a runnable example. This page does not repeat them.

## Where to start

| You want to | Read |
|---|---|
| Lay out, switch on, share and check a mod | [howto/package-a-mod.md](howto/package-a-mod.md) |
| Replace a texture | [howto/replace-a-texture.md](howto/replace-a-texture.md) |
| Add a tree, a prop or a terrain detail texture | [howto/add-a-tree.md](howto/add-a-tree.md), [howto/add-a-prop.md](howto/add-a-prop.md), [howto/add-a-detail-texture.md](howto/add-a-detail-texture.md) |
| Add a mech, a weapon or a pilot | [howto/add-a-mech.md](howto/add-a-mech.md), [howto/add-a-weapon.md](howto/add-a-weapon.md), [howto/add-a-pilot.md](howto/add-a-pilot.md) |
| Add a mission or a campaign | [howto/add-a-mission.md](howto/add-a-mission.md), [howto/add-a-campaign.md](howto/add-a-campaign.md) |
| Change an effect, a sound or the game rules | [howto/add-an-effect.md](howto/add-an-effect.md), [howto/add-a-sound.md](howto/add-a-sound.md), [howto/change-game-rules.md](howto/change-game-rules.md) |
| Use the editors and debug tools | [howto/editors/README.md](howto/editors/README.md) |
| Read every effect field, or replace animation clips | [modding-effects.md](modding-effects.md), [modding-animations.md](modding-animations.md), [gosfx-modder-dropin-path.md](gosfx-modder-dropin-path.md) |
| Read every weapon definition field | [modding-weapons.md](modding-weapons.md) |
| Try the example unit and equipment mods | [examples/mods/README.md](../mods/examples/README.md) |
| Know the `.mc2mod` package and `package.json` format | [mod-package-format.md](mod-package-format.md) |

## Switching a mod on

There are three ways. They can be combined.

| Way | What it does |
|---|---|
| In the game: **New Campaign**, pick a campaign, then the **MODS** column of the **Game Rules** screen, then **LAUNCH** | Lists the add-ons in `mods/` and saves your picks as `ModDeps` in `options.cfg`. Folders whose name starts with `sample_`, mods with `"hidden": true`, texture packs (`"type": "textures"`) and campaign mods are not listed here. A new campaign starts with `magic-ballistic-weapons` and `magic-gamesys-tweaks` switched on. |
| `set MC2_ACTIVE_MOD=<folder>` before `mc2.exe` | Makes that folder the active mod, the top layer. |
| `set MC2_MOD_DEPS=<folder>,<folder>` before `mc2.exe` | Adds extra layers by folder name (not a path), separated by commas or semicolons, highest priority first. They go below the active mod's own `dependencies`. |

A mod's `mod.json` may also carry an `"env"` object. When the mod is mounted, the game sets each `MC2_*` key in it, so a mod can switch on what it needs.

## Unit and equipment switches

All of these are off by default. With them off, stock data plays as shipped.

| Goal | Set before `mc2.exe` | Worked example |
|---|---|---|
| Add a weapon by replacing the whole component table | none | [howto/add-a-weapon.md](howto/add-a-weapon.md) |
| Add a new spawnable mech variant by replacing a chassis `.csv` | none | `sample_new_variant` in [examples/mods](../mods/examples/README.md) |
| Add a new weapon as an equipment definition on a free row | `MC2_UNIT_PROFILE_DATA=1` and `MC2_EQUIPMENT_ADD=1` | `sample_equipment` |
| Make a dormant stock weapon purchasable | `MC2_UNIT_PROFILE_DATA=1` | `core_unlocks` |
| Change the stats of an existing stock weapon from a definition | `MC2_UNIT_PROFILE_DATA=1` and `MC2_EQUIPMENT_DEFINITION_SOURCE=generated` | none |

The **Generated unit/equipment definitions** checkbox under **Player settings** in Graphics Options (Ctrl+Shift+G) saves `GeneratedDefinitions=1` in `options.cfg`. At the next start it sets `MC2_UNIT_PROFILE_DATA=1`, `MC2_UNIT_DEFINITION_SOURCE=generated` and `MC2_EQUIPMENT_DEFINITION_SOURCE=generated`. It does not set `MC2_EQUIPMENT_ADD`.

The offline checker for these definitions, `mc2_modlint` (`tools/mc2_modlint/`), is not in the release. It is built from source as part of the developer unit-test build. See [examples/mods/README.md](../mods/examples/README.md#check-it-worked).

## Example mods

The release has five small example mods in `examples/mods/` in the game folder: `sample_equipment`, `sample_variant`, `sample_new_variant`, `core_unlocks` and `sample_bad_mod`. They sit outside `mods/`, so they never change a game until you copy one into `mods/`. [examples/mods/README.md](../mods/examples/README.md) says what each one shows and how to run it.

The release also ships three mods in `mods/`:

- `magic-ballistic-weapons`: rebalanced ballistic weapons and new equipment (double heat sinks, Clan SRMs) through `data/objects/compbas.csv` and `data/objects/effects.csv`. By magic (MechCommander Omnitech).
- `magic-gamesys-tweaks`: `data/missions/gamesys.fit` tuning (longer line of sight and weapon ranges, a live basic sensor, rebalanced difficulty). By magic.
- `magic-brain-1.45`: the AI script library that the **Magic Enhanced** AI choice on the Game Rules screen uses. The game never mounts it as an add-on or as the active mod.

The source repository has two more:

- `mods/my-explosions/`: the effect worked example. One file, `data/effects/defs/Fireball.fxdef.json`, retunes the stock `Fireball` explosion. See [modding-effects.md](modding-effects.md).
- `mods/modern-tree-pack-v1/`: source only, not usable. It is the recipe for modern tree models cooked through the asset pipeline; its cooked meshes and third-party source models are not in the repository.

## Script functions for one unit's fight

A mission script (`.abl`) can call these. Each one names its unit by part id. A unit that does nothing with them fights as in the stock game. In a multiplayer match they act only on the host, and a client gets the "nothing changed" answer. `setunitsensorvisible` does nothing in multiplayer. A building or turret has no pilot, so only the two damage functions answer for it.

| Function | What it does |
|---|---|
| `getunitdamage(unit) : integer` | Damage in percent for a mech, vehicle, building or turret. For a mech or vehicle it is the armour and structure lost. `getobjectdamage` keeps its stock answer, which is 0 for a mech. |
| `getunitdmgpts(unit) : integer` | The same damage in points. |
| `setunitattackrate(unit, percent) : integer` | The unit takes this share of its shots, 0 to 100, spread evenly. 100 is stock. Returns the old value, or -1. |
| `setunitgunnery(unit, skill) : integer` | Gunnery for this mission only, 0 to 100. The career skill stays the same. Returns the old value, or -1. |
| `setunitautotarget(unit, on) : boolean` | FALSE: the unit fires only under an attack order, never at a target it picked itself. Returns the old setting. |
| `setunitattackradius(unit, radius) : real` | The range at which the unit breaks off from a target it was not ordered to attack (`setattackradius` for a named unit). Returns the old radius, or -1.0. |
| `setunitpreferredtarget(unit, target, class) : integer` | With no attack order, the unit switches to `target` (part id, 0 = none) when it is an enemy in reach. Otherwise it switches to its first attacker of object class `class` (the `objectclass` value, -1 = none). Returns 0, or -1. |
| `setunitsensorvisible(unit, on) : boolean` | FALSE: no sensor shows the unit, only sight does. Single player only. Returns the old setting. |
| `orderunitturnto(unit, heading) : integer` | The unit turns on the spot to face `heading` degrees, measured the way the engine measures a unit's facing. It holds fire until its next order. A mech stops turning once the heading is inside its fire arc. |
| `orderunitshootat(unit, point) : integer` | The unit fires at the ground point `point` (real[3]) from where it stands. |

## Debug keys

The player panels (Graphics Options, Renderer Features, Object Inspector, Frame Inspector, Tune Mode) open with Ctrl+Shift chords; see [howto/editors/debug-tools.md](howto/editors/debug-tools.md).

These developer toggles work with either Alt key while a mission runs. Each prints its new state to the log.

| Key | Toggles |
|---|---|
| Alt+F2 | Shadow debug view (CSM view or off) |
| Alt+F3 | Shadows on or off |
| Alt+F5 | Terrain drawing on or off |
| Alt+1 | Cement diagnostic view on terrain |
| Alt+4 | Screen shadows: on, then debug colours, then off |
| Alt+5 | HUD scale: 1.0, 0.90, 0.85, 0.80, back to 1.0 |
| Alt+7 | Shorelines on or off |
| Alt+8 | Terrain debug views (depth, colour map, blurred colour map, material weights, normal lighting, shadow factor, cloud factor, off) |
| Alt+9 | Static-prop debug views (address gradient, address hash, white, colour only, texture only, highlight only, texture plus highlight, normal) |
| Alt+D | Debug draw calls |
| Alt+P | The projection debug overlay |
| Right Alt+Escape | Quit. Left Alt+Escape is a Windows shortcut and does not quit. |

## Examples

`mods/my-explosions/mod.json`, the smallest complete mod in the repository:

```json
{
  "schema": "mc2-mod/1",
  "id": "my-explosions",
  "name": "My Explosions (FX-DEFS worked example)",
  "version": "1.0.0",
  "type": "assets",
  "dependencies": [],
  ...
}
```

Its only data file, `mods/my-explosions/data/effects/defs/Fireball.fxdef.json`:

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

## Developer section: building the engine

Everything below needs the source repository and a build toolchain. Players and modders working from the release do not need it.

### Build

The prerequisites are in [BUILD-WIN.md](BUILD-WIN.md): Visual Studio 2022 Build Tools (MSVC v143), the LunarG Vulkan SDK, Git with Git LFS, Python 3.14 or newer and CMake 3.25 or newer. The versions are in the **Dependencies** table of the repository README. Build `RelWithDebInfo`; a Debug build is too slow to play a mission.

```bat
py -3 scripts/configure_ninja.py --no-compile-cache --build
```

The result is `build64-ninja/mc2.exe`. [BUILD-WIN.md](BUILD-WIN.md) covers the Visual Studio generator and [linux-build.md](linux-build.md) covers Linux.

### Deploy

The game runs from a separate game folder, not the source tree. The exe and the compiled shaders must match, so copy them only with `scripts/deploy_payload.py`. It copies the exe, the shaders and the rest of the payload and checks the result against a manifest. Commit first: the exe records the commit it was built from.

```bat
py -3 scripts/deploy_payload.py <game folder> --target game --ninja --allow-new-target
```

Leave out `--ninja` for a Visual Studio build. `--allow-new-target` accepts a folder the script has not seen before. `--shaders-only` redeploys only the shaders.

### Run

From a Command Prompt in the game folder:

```bat
mc2.exe
mc2.exe -mission mc2_01
mc2.exe --validate --frames 60
```

`-mission mc2_01` skips the menus and loads that mission.

### Validation mode and profiling

`--validate` runs a set number of frames, writes a small JSON report and exits. The options, from `GameOS/gameos/gos_validate.cpp`:

| Option | Default | Meaning |
|---|---|---|
| `--frames <n>` | 60 | Frames to render before exiting |
| `--log <file>` | `validate.json` | Where the report goes |
| `--screenshot <file>` | none | Saves the last frame |
| `--enable <name>`, `--disable <name>` | none | Forces `bloom`, `shadows`, `fxaa` or `grass` on or off |

The report has `frames`, `avg_frame_ms`, `max_frame_ms`, `shader_errors`, `screenshot` (only when asked for) and `exit_code`. `exit_code` is 1 when a shader failed to compile, else 0. The log also gets a `VALIDATE: Results written to ...` line.

```cpp
mc2::fmt::print(f, "  \"frames\": {:d},\n", mc2::fmt::as_i32(s_telemetry.framesRendered));
mc2::fmt::print(f, "  \"avg_frame_ms\": {:.1f},\n", avgMs);
mc2::fmt::print(f, "  \"max_frame_ms\": {:.1f},\n", s_telemetry.maxFrameMs);
mc2::fmt::print(f, "  \"shader_errors\": [");
...
mc2::fmt::print(f, "  \"exit_code\": {:d}\n", mc2::fmt::as_i32(s_telemetry.exitCode));
```

A short loop for a code change: build, deploy, run `mc2.exe --validate --frames 60 --log validate.json`, read `exit_code` and `shader_errors`, fix and repeat. The report does not catch rendering mistakes that compile; look at the picture for those.

**Tracy.** The Tracy profiler client is built in (`TRACY_ENABLE`, on-demand, except in ASan builds). Start the game, then connect the [Tracy](https://github.com/wolfpld/tracy/releases) profiler to localhost. CPU zones use `ZoneScopedN("Name")` from `GameOS/gameos/gos_profiler.h`, for example `Render.TerrainSolid` and `Render.PostProcess`. GPU zones go through `mc2vk::gpuprof::Scope` in `GameOS/gameos/vk_gpu_profile.h` and are named `VKIsl.<Island>[.<Part>]`.

### Renderer and shaders

The renderer is Vulkan only. Shaders are in `shaders/vulkan/` (GLSL and Slang) and are compiled to SPIR-V at build time. Start with [modding/rendering-overview.md](modding/rendering-overview.md), then [render-pipeline-map.md](render-pipeline-map.md), [render-contract.md](render-contract.md) and [shaders-slang.md](shaders-slang.md). Switches are in [modding/renderer-feature-flags.md](modding/renderer-feature-flags.md). Driver rules are in [amd-driver-rules.md](amd-driver-rules.md) and open problems in [known_issues.md](known_issues.md).

### Texture loading

Loose files in the game folder's `data/` (for example `data/art/`, `data/tgl/`) are found before the `.mc2pak` archives, but for your own changes use a mod: see [howto/replace-a-texture.md](howto/replace-a-texture.md). The texture loader in `mclib/texture_assets.cpp` accepts source files up to 512 MiB (`kMaxSourceBytes`). The AI upscaling script an older version of this page described (`upscale_gpu.py`) is not in the repository.

### Coordinate spaces

MC2 uses two coordinate spaces that must not be mixed.

- **Raw MC2** (shadows, terrain, light direction): x = east, y = north, z = elevation (Z up).
- **Stuff/MLR** (camera, vertex transforms): x = left, y = elevation, z = forward (Y up).
- **Conversion:** `MC2.x = -Stuff.x`, `MC2.y = Stuff.z`, `MC2.z = Stuff.y`.

A wrong conversion usually draws nothing at all, because the geometry lands outside the view. If objects vanish or a shadow map is empty, check the conversion first.

## Related

- [howto/README.md](howto/README.md): the how-to index and "Before you start".
- [howto/STYLE.md](howto/STYLE.md): how these pages are written.
- [modding/IMPORT-CAMPAIGNS.md](modding/IMPORT-CAMPAIGNS.md): import community campaigns.
- [tier1_env_vars.md](tier1_env_vars.md): every `MC2_*` switch, for contributors.

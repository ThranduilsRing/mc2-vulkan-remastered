<!-- doc-status: current | reviewed:2026-12-08 -->
# Edit a stock mission

This example ships a changed copy of `data/missions/mc2_01.fit`, the definition file of the first campaign mission. It makes four changes, each showing one part of a mission file: a 15-minute time limit, more resource points, a renamed first objective, and red paint on the enemy units. It changes 32 lines and leaves the map, the script and everything else stock.

TODO(screenshot): mc2_01 with the mod on, from a low camera angle: the 15:00 countdown on the HUD and a red enemy mech in view.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed. `<game>` below is its folder |
| A source checkout | This repository. The example folders under `docs/modding/examples/` are not in the modkit |
| Python | 3.14 or newer (`py -3 --version`) |
| Where to run | Repository commands: a Command Prompt at the repository root. Game commands: a Command Prompt in `<game>` |

## Concepts

- **A mission is several files.** `data/missions/<stem>.fit` holds settings, objectives and the unit roster. `<stem>.pak` holds the terrain and object placement; its name comes from the stem, not from a key in the `.fit`. The `[Script]` block names the mission's `.abl` script, and `[WarriorN]` blocks name pilot files under `data/missions/profiles/`. A mod can replace any of them.
- **Whole-file shadowing.** The mod ships the whole `.fit` with its changes ([getting-started.md](../getting-started.md#3-whole-file-shadowing-and-priority)). There is no per-key patch format.
- **Resource strings.** Many texts in a mission file come in two forms: a literal string and the id of a string in the game's string tables. A `...UseResourceString` flag picks which one is shown.

## Walkthrough

### 1. Get the stock file

```
py -3 docs/howto/examples/add-a-mission/extract_stock.py <game> work data/missions/mc2_01.fit
```

The example keeps an unchanged copy as `mod/source/mc2_01_stock.fit`. Compare the two with `git diff --no-index docs/modding/examples/mission-edit/mod/source/mc2_01_stock.fit docs/modding/examples/mission-edit/mod/data/missions/mc2_01.fit`.

### 2. Add a time limit and resource points

In `[MissionSettings]` of `mod/data/missions/mc2_01.fit`:

```
f TimeLimit = 900.000000
l ResourcePoints = 42000
```

Stock has `TimeLimit = -1.000000` (no limit) and `ResourcePoints = 22000`. The time limit is in seconds.

### 3. Rename the first objective

In `[Team0Objective0]`, change the text and turn off the resource strings, or the game keeps showing the stock text:

```
st Title = "1. Investigate Abandoned Airfield (MODDED)"
b TitleUseResourceString = FALSE
st Description = "1. Investigate Abandoned Airfield (MODDED)"
b DescriptionUseResourceString = FALSE
```

### 4. Paint the enemies red

In each `[PartN]` block with `TeamID = 1` (26 blocks, `[Part4]` to `[Part29]`), set:

```
ul BaseColor = -65536
```

`-65536` is `0xFFFF0000`, opaque red. Stock enemies use `-1944008` or `-5232600`.

### 5. Lay out the mod

```
mod/
  mod.json
  data/
    missions/
      mc2_01.fit
  source/
    mc2_01_stock.fit
```

The game reads only `data/`; `source/` is there for comparing. `mod/mod.json` sets `"id": "mission-edit-example"`, `"type": "campaign"` and `"version": "1.0.0"`.

### 6. Install it and start the mission

```
xcopy /e /i /y docs\modding\examples\mission-edit\mod <game>\mods\mission-edit-example
```

Then, in a Command Prompt in `<game>`, start the mission directly, without the campaign screens:

```
set MC2_ACTIVE_MOD=mission-edit-example
mc2.exe -mission mc2_01
```

`-mission` has one dash. `--mission` belongs to the test harness and exits at once with an `argv_error` line. Starting the stock campaign with the mod active also works, since mc2_01 is its first mission.

## How it works

- `Mission::init` (`code/mission_init.cpp`) opens `data/missions/<stem>.fit` through the game's file layer, which looks in the active mod before the stock data. The `.pak`, the `.abl` script and the pilot files go through the same layer, so the mod's `.fit` is used and the rest comes from the stock data.
- `TimeLimit` is read in `code/mission_init_load.cpp`. A positive value draws a countdown (`code/controlgui_render.cpp`) with voice warnings at 2:00 and 0:30, and running out is a loss (`code/mission_update.cpp`). A guard-a-building objective instead counts surviving to the limit as success; mc2_01 has none.
- `ResourcePoints` is read in `Mission::initMissionSettings` (`code/mission_init.cpp`). A `-rps <N>` command-line value replaces it.
- `CObjective::LocalizedTitle()` (`code/objective.cpp`) checks `TitleUseResourceString` first and, when it is `TRUE`, shows the string-table text instead of `Title`. `LocalizedDescription()` works the same way, as do `MissionName` and `MissionNameUseResourceString`.
- Part colours are read in `code/mission_init_parts.cpp` and applied in `code/mission_movers.cpp`, for mechs and ground vehicles only. Units of the player's own commander always use the player's colour settings, so this edit works on enemies and allies, never on your own units.

## Check it worked

```
set MC2_ACTIVE_MOD=mission-edit-example
set MC2_LOG=1
set MC2_DEV=1
set MC2_LOG_FILE_RESOLVE=1
mc2.exe -mission mc2_01 >stderr.log 2>&1
```

Without `MC2_LOG` the game discards its log output. After the mission loads, `stderr.log` has:

```
[mod] [1/<n>] active 'mission-edit-example': 1 files
[mod-hit] [mission-edit-example] data/missions/mc2_01.fit -> <the file under mods\mission-edit-example>
```

There is no `[mod-hit]` line for `mc2_01.pak` or `mc2_01.abl`; they come from the stock data. In the mission you should see a 15:00 countdown, 42,000 resource points, the first objective ending in "(MODDED)", and red enemy mechs and vehicles.

## Best practices

**Do**
- Keep the stock file beside yours and compare often.
- Change values inside existing blocks first; that cannot change which units exist.
- When you rename anything, flip its `...UseResourceString` flag in the same block.

**Don't**
- Don't add or remove `[PartN]` or `[WarriorN]` blocks by hand unless you also fix `NumParts`/`NumWarriors` and the `Pilot` indexes. The loaders stop the mission load on a missing block or key. Use the mission editor for roster changes.
- Don't try to recolour your own units here; it is a player setting.

**Debugging**
- No `[mod-hit]` line: check the folder name and `MC2_ACTIVE_MOD`. A mod saved as `ActiveMod` in `options.cfg` is used when `MC2_ACTIVE_MOD` is not set, so a different mod can be mounted without you noticing; the `[mod] [1/<n>] active` line names it.
- The objective shows the stock text: the `...UseResourceString` flag is still `TRUE`.
- The resource points ignore your value: something passes `-rps`, or the game is multiplayer.
- After adding files to a mod that was loaded before, start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1` ([the index cache](../getting-started.md#the-index-cache)).

## Limits

- Multiplayer uses its session settings for the time limit, resource points and colours; these edits are single-player.
- Enemy infantry carry the colour edit, but the colour is applied only to mechs and vehicles, so expect infantry in stock colours.
- `mod.json` says `"type": "campaign"` but the mod has no campaign file, so the New Campaign list does not show it. Start it with `MC2_ACTIVE_MOD`.

## Verification

- `pack` and `verify-lite` were run on this folder on 2026-12-08: `id=mission-edit-example  version=1.0.0  files=3  sha256=75fb9bbbe5840b48a376f48ee654c3fd4b9acd79a6a4dc9a1cc6d12b0a9b9e73`.
- `mod/data/missions/mc2_01.fit` and `mod/source/mc2_01_stock.fit` differ in exactly 32 lines: `TimeLimit`, `ResourcePoints`, 4 objective lines and 26 `BaseColor` lines.
- The reads named in "How it works" were checked in the code on 2026-12-08, and `-mission` in `code/mechcmd2_cmdline.cpp`.
- Not run: the game with this mod. The four in-game results are expected from the code, not seen.

## Related

- First time making missions? Start with [add-a-mission.md](../../../howto/add-a-mission.md). It builds a new mission and was run in the game. Use this page when you only want to change a stock mission.
- [add-a-campaign.md](../../../howto/add-a-campaign.md): put missions in a campaign of your own, listed under New Campaign.
- [variant-add](../variant-add/README.md): the variant blocks that `VariantNumber` in a `[PartN]` block picks.
- [mechanism-map.md](../mechanism-map.md#missions): every mission file and where the game reads it.

<!-- doc-status: current | reviewed:2026-12-08 -->
# Change the game rules

This sample ships game-rule defaults in a mod. The example mod `howto-rules` makes salvage scarce and raises mission pay to 150 %, with one two-line text file. The page also shows where the same rules live for a player (the Game Rules dialog and `options.cfg`), which value wins when several set the same rule, and how to read the rules a mission actually ran under.

TODO(screenshot): the Game Rules dialog of a New Campaign started with `MC2_ACTIVE_MOD=howto-rules`, showing Salvage on Scarce and the C-Bill multiplier at 150 %.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3, installed |
| Tools | A text editor. No Python is needed |
| Where to run | A Command Prompt in the `modkit` folder to copy the example (see "Before you start" in the [index](README.md)); a Command Prompt in the game folder to start the game |
| Care | `options.cfg` in the game folder also holds your graphics and input settings. Copy it before you edit it by hand |

## Concepts

- **A fixed set of rules.** The rules are fixed in the code. A mod cannot add a rule; it can set each rule's default, and change the data the rules act on (for example weapon heat in [add-a-weapon.md](add-a-weapon.md)).
- **Three places a rule is set.** The stock default, the mods' `data/config/game_rules.cfg`, and the player's own `GameRules...` lines in `options.cfg`.
- **Saves keep their rules.** A running campaign stores its rules in the save file, in a `[GameRules]` block, and keeps them whatever the mods say later.

## The rules

New Campaign first opens a short screen: VANILLA ONLY, one box per kind of mech pack, and a few gameplay choices. With VANILLA ONLY on, a campaign mod plays with the rules from its own `game_rules.cfg`. ADVANCED on that screen opens the Game Rules dialog with every rule below. In a file each rule is written as its key and a NUMBER (or `TRUE`/`FALSE` for the on/off rules); the names in the dialog are not accepted there.

| Rule (dialog) | Key | Values in a file | Default |
|---|---|---|---|
| Drop limit mode | `DropLimitMode` | 0 tonnage, 1 battle value, 2 none | 0 |
| Drop weight purchase | `DropWeightPurchase` | `FALSE` / `TRUE` | `FALSE` |
| (with the row above) | `DropWeightStep` | 1 to 50 (tons per purchase) | 5 |
| Heat | `Heat` | 0 off, 1 MC2 default (on), 2 harsh | 1 |
| Ammo explosions | `AmmoExplosions` | 0 off, 1 MC2 default (on), 2 lethal | 1 |
| Called shots | `CalledShots` | 0 off, 1 MC2 default (floors), 2 classic | 1 |
| Pilot skill weight | `PilotSkillWeight` | 0 to 200 (% of the gunnery skill used for to-hit) | 100 |
| Salvage | `Salvage` | 0 generous (60 % of the mech price), 1 MC2 default (80 %), 2 scarce (100 %) | 1 |
| C Bill multiplier | `CBillMultiplier` | 50 to 200 (% of the mission-objective pay; not the stipend) | 100 |
| Purchase all > Vehicles (MODS column) | `PurchaseVehicles` | `FALSE` / `TRUE` | `FALSE` |
| AI behaviour | `AI` | 0 Original, 1 Magic Enhanced, 2 to 5 TechBrain at Stock Enhanced, Veteran, Elite, Legend | 0 (a new community campaign: 1) |
| Weapon supply | `WeaponSupply` | 0 unlimited, 1 limited (2 copies per mission), 2 limited (1), 3 limited (3) | 0 |
| Combat movement | `CombatMovement` | 0 stock-like, 1 MC2 default (maneuvering) | 1 |
| Pilot only | `PilotOnly` | TRUE or FALSE: drive one mech from start to end, no commander view (`docs/pilot-mode.md`). Chosen per campaign: the game does not write it to `options.cfg` | FALSE |

A value outside its range is reset to the default when the file is read. Unlimited ammunition is a player preference, not a rule; the dialog shows it as its AMMUNITION row. Opened from New Campaign, the dialog's RESET ALL button goes back to VANILLA ONLY; opened from Solo Missions, its DEFAULTS button returns to the defaults (the Magic gameplay add-ons off; the original AI for the stock campaign, Magic Enhanced for a community campaign). The BattleTech button loads a preset. Old saves and network games play the plain defaults.

## Walkthrough

The ready-made mod is in `docs/howto/examples/change-game-rules/`: a `mod.json` and `data/config/game_rules.cfg`.

### 1. Write the rules file

`data/config/game_rules.cfg` holds one rule per line, `Key = value`, with the keys and numbers from the table. `//`, `;` and `#` start a comment line. The example file:

```
// Scarce salvage, better pay
Salvage = 2
CBillMultiplier = 150
```

A line copied from `options.cfg`, with its type letter and `GameRules` prefix (`l GameRulesSalvage = 2`), is accepted unchanged.

### 2. Give the mod a `mod.json`

```json
{
  "id": "howto-rules",
  "name": "How-to example: scarce salvage, better pay",
  "type": "assets",
  "version": "1.0.0",
  "description": "Sets two game-rule defaults: Scarce salvage and a 150 % C-Bill multiplier.",
  "dependencies": []
}
```

### 3. Install it

From the `modkit` folder, copy the example into the game's `mods` folder as `howto-rules`:

```
xcopy /E /I docs\howto\examples\change-game-rules ..\mods\howto-rules
```

### 4. Switch it on and start the game

A mod's rules apply only while the mod is mounted. From a Command Prompt in the game folder:

```
set MC2_ACTIVE_MOD=howto-rules
set MC2_LOG=1
mc2.exe >stderr.log 2>&1
```

Start a New Campaign: the Game Rules dialog opens with Scarce salvage and 150 %.

## How it works

- When the game reads its options, and again whenever the mounted mods change, it reads `data/config/game_rules.cfg` from every mounted mod, lowest priority first (`code/prefs_io.cpp`, `applyModRuleDefaults`). A later mod overrides an earlier one, key by key.
- The order, from weakest to strongest: the stock default (the new-campaign defaults for a new campaign), the mods' `game_rules.cfg`, then the player's own `GameRules...` lines in `options.cfg` (`l GameRulesCBillMultiplier = 150`, `l GameRulesSalvage = 2`, `b GameRulesDropWeightPurchase = TRUE`).
- The Game Rules dialog writes a line to `options.cfg` whenever the chosen value differs from what the mods set, so a player who picks the stock value against a mod's value keeps it. A rule the player never chose follows the mods.
- A direct mission start (the test harness `--mission`) plays the same order: stock defaults, then the mods' rules, then the `options.cfg` rule lines.

## Check it worked

`stderr.log` has one line per mod that sets rules:

```
[MOD] rules: mod 'howto-rules' sets Salvage=2 CBillMultiplier=150
```

Each mission prints the rules it runs under when it starts or loads:

```
[GAME_RULES] snapshot networked=false calledShots=1 pilotSkillWeight=100 salvage=2 cbillMultiplier=150
```

Read `salvage` and `cbillMultiplier` there. To see the player win, add `l GameRulesSalvage = 1` to `options.cfg`: the next mission prints `salvage=1 cbillMultiplier=150`. Without the mod and without that line the snapshot is `salvage=1 cbillMultiplier=100` and there is no `[MOD] rules:` line.

From a source checkout, the test harness runs the same check. It stops on rules that are not the defaults unless told otherwise, because its baselines are recorded under the default rules:

```
set MC2_ACTIVE_MOD=howto-rules
py -3 scripts/run_smoke.py --mission mc2_01 --allow-nondefault-rules --exe <game>/mc2.exe
```

## Best practices

**Do**

- Put the file at `data/config/game_rules.cfg` inside the mod folder, not in the game's own `data/`.
- Write numbers, from the table: `Heat = 2`, not `Heat = Harsh`.

**Don't**

- Don't expect a mod to override a value the player already set in `options.cfg`. The player wins; remove the line to see the mod's value.
- Don't expect a running campaign to change when a mod changes. A save keeps its rules.
- Don't hand-edit a save's `[GameRules]` block: a value that is not a number reads as 0.

**Debugging**

| What you see in `stderr.log` | Cause |
|---|---|
| `[MOD] rules: mod 'howto-rules' data/config/game_rules.cfg: bad entry 'Heat = Harsh': value is not a number, skipped` | a name instead of a number |
| `... bad entry '<line>': value is out of range, skipped` | a number outside the rule's range |
| `... bad entry '<line>': unknown rule '<key>', skipped` | a misspelt key |
| `... bad entry '<line>': no '=', skipped` | a line without `=` |
| no `[MOD] rules:` line | the mod is not mounted (switch it on with `MC2_ACTIVE_MOD`), the file is in the wrong folder, or `MC2_LOG` is not set |

A bad line is skipped; the other lines still apply and the game keeps running. The add-on selection (`GameRulesMods`) cannot be set from this file.

## Limits

- The set of rules is fixed. A new rule needs a code change.
- A mod switched on while the game runs changes the rule defaults when the mod layer changes, not for a campaign already started.
- The objectives screen still shows the base reward when the C-Bill multiplier is not 100 %. The stipend and salvage refunds are never scaled.
- AI levels change decisions (reaction time, targeting, teamwork), never unit stats.

## Verification

- Run on a development build that is part of 0.1.3, through the test harness with `MC2_ACTIVE_MOD=howto-rules` on mission `mc2_01`: the log had `[MOD] rules: mod 'howto-rules' sets Salvage=2 CBillMultiplier=150` and the snapshot `salvage=2 cbillMultiplier=150`. With `l GameRulesSalvage = 1` in `options.cfg` the snapshot was `salvage=1 cbillMultiplier=150`; with neither, `salvage=1 cbillMultiplier=100` and no `[MOD] rules:` line.
- Checked offline: the unit test `game rules: mod rules file layers stock < mod < explicit player keys` (`tests/unit/test_game_rules.cpp`).
- Not run: the Game Rules dialog with the mod (the screenshot above is still to be taken), a whole mission played for its pay and salvage, and the "Debugging" lines (read from the code).

## Related

- [add-a-campaign.md](add-a-campaign.md) and [add-a-mission.md](add-a-mission.md): the campaign the rules apply to.
- [add-a-weapon.md](add-a-weapon.md): changing the data the rules act on.
- [package-a-mod.md](package-a-mod.md): `mod.json` and switching a mod on.

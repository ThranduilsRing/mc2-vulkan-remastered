<!-- doc-status: current | mod-pages-1 2026-12-08 | status: verified by doing (build ff9fab9be): mod rules applied in game, the smoke harness read `salvage=2 cbillMultiplier=150` from the [GAME_RULES] snapshot (proof G:/mc2-proofs/mod-pages-1/rules/smoke_console.log); the Game Rules dialog screenshot was not taken -->
# How do I change the game rules?

Goal: change how the game plays (heat, called shots, salvage, pay, AI, drop limit) with the Game Rules dialog, set the same choices in a file, ship them as the defaults of a mod, and check which rules a mission actually ran under.

Related pages: [add-a-campaign.md](add-a-campaign.md), [add-a-mission.md](add-a-mission.md), [add-a-weapon.md](add-a-weapon.md).

## You need

- The released game. For the file route, a text editor. For the log check, a console or the test harness `scripts/run_smoke.py` from a source checkout.
- Work in a scratch copy of the game when you edit `options.cfg`: it also holds your graphics and input settings.

## The rules

The Game Rules dialog opens when you start a New Campaign. Each rule has a stored key and these values:

| Rule (dialog) | Key | Values (default first in bold) |
|---|---|---|
| Drop limit | `DropLimitMode` | **tonnage**, battle value, none |
| Buy extra drop weight | `DropWeightPurchase`, `DropWeightStep` (1-50 tons) | off, on |
| Heat | `Heat` | Off, **MC2 default (on)**, Harsh |
| Ammo explosions | `AmmoExplosions` | Off, **MC2 default (on)**, Lethal |
| Called shots | `CalledShots` | Off, **MC2 default (Floors)**, Classic |
| Pilot skill weight | `PilotSkillWeight` | 0-200 %, **100** (scales gunnery in to-hit) |
| Salvage | `Salvage` | Generous (costs 60 % of the mech price), **MC2 (80 %)**, Scarce (100 %) |
| C-Bill multiplier | `CBillMultiplier` | 50-200 %, **100** (mission-objective pay only, not the stipend) |
| Vehicle purchase | `PurchaseVehicles` | **off**, on |
| AI | `AI` | **Original**, Magic Enhanced, TechBrain at four levels |
| Weapon supply | `WeaponSupply` | **unlimited**, limited 2, 1 or 3 copies per mission |
| Combat movement | `CombatMovement` | stock-like, **MC2 default (maneuvering)** |

Unlimited ammunition is a player preference, shown in the same dialog as the Ammunition row. Presets: a "BattleTech" button and a DEFAULTS button. A new campaign starts from the "new campaign defaults" (the Magic gameplay add-ons and Magic Enhanced AI switched on); old saves and network games play the plain defaults.

## Where the data lives

- A running campaign keeps its rules in the save file, in a `[GameRules]` block.
- Your defaults for new games live in `options.cfg` as typed lines named `GameRules` plus the key: `l GameRulesCBillMultiplier = 150`, `l GameRulesSalvage = 2`, `b GameRulesDropWeightPurchase = TRUE`. A value outside its range is reset to the default when the file is read.
- A mod sets rule defaults in one file, `data/config/game_rules.cfg` inside the mod folder (see "Ship rules in a mod" below).
- The set of rules is fixed in the code. A mod cannot add a new rule; it can change each rule's default and the data the rules act on (for example weapon heat in [add-a-weapon.md](add-a-weapon.md)).

## Which value wins

From weakest to strongest:

1. The stock default (the table above, "new campaign defaults" for a new campaign).
2. The mods' `game_rules.cfg`, mods in load order: a later mod overrides an earlier one, key by key.
3. The player's own choice: a `GameRules...` line in `options.cfg`. The Game Rules dialog writes a line whenever the value differs from what the mods set, so a player who picks the stock value against a mod's value keeps it.

A rule the player never chose follows the mods. A saved campaign keeps the rules it was started with, whatever the mods say later.

## Ship rules in a mod

Put a text file at `<mod>/data/config/game_rules.cfg`. One rule per line, `Key = value`, keys and values as in the table above. The type letter and the `GameRules` prefix of an `options.cfg` line are allowed, so a line pastes in unchanged. `//`, `;` and `#` start a comment line.

```
// Scarce salvage, better pay
Salvage = 2
CBillMultiplier = 150
```

The game reads the file at start-up and prints one line per mod that sets rules:

```
[MOD] rules: mod 'howto-rules' sets Salvage=2 CBillMultiplier=150
```

A bad line (unknown rule, text instead of a number, a value out of range, no `=`) prints `[MOD] rules: mod '<id>' data/config/game_rules.cfg: bad entry '<line>': <why>, skipped`. The other lines still apply and the game keeps running. `GameRulesMods` (the add-on selection) cannot be set this way.

## Worked example

The ready-made mod is in `docs/howto/examples/change-game-rules/`: a `mod.json` and the two-line `data/config/game_rules.cfg` above (Scarce salvage, C-Bill multiplier 150 %).

1. Copy that folder into your scratch game's `mods/` folder as `mods/howto-rules/`.
2. Start the game. The console shows `[MOD] rules: mod 'howto-rules' sets Salvage=2 CBillMultiplier=150`.
3. Start a New Campaign: the Game Rules dialog opens with Scarce salvage and 150 %. A mission started from it prints one line:
   ```
   [GAME_RULES] snapshot networked=false calledShots=1 pilotSkillWeight=100 salvage=2 cbillMultiplier=150
   ```
   Read `salvage` and `cbillMultiplier` there to confirm which rules the mission ran under. (Salvage 0, 1, 2 are Generous, MC2, Scarce.)
4. To override the mod as a player, add `l GameRulesSalvage = 1` to `options.cfg`: the next start prints `salvage=1` and `cbillMultiplier=150`.

The same file works for a direct start with the test harness (`--mission`): it plays the stock defaults, then the mods' rules, then your `options.cfg` rule lines. With no mod and no rule lines in `options.cfg` it plays exactly the stock defaults, as before.

## Check it worked

Status: verified by doing (build cd819d319). The loader and the precedence are checked by a unit test (`mc2_tests`, case "game rules: mod rules file layers stock < mod < explicit player keys"), and the steps below were run on the 2070 through the harness (proof: `G:/mc2-proofs/mod-proofs-1/rules/`). Steps:

1. Deploy the build to a scratch install and copy `docs/howto/examples/change-game-rules/` to `<install>/mods/howto-rules/`.
2. Run a direct start with the harness: `py -3 scripts/run_smoke.py --mission mc2_01 --allow-nondefault-rules --exe <install>/mc2.exe` (the flag is needed because the rules are not the defaults).
3. Expect in the log (the first `[GAME_RULES] snapshot` line is the stock default, printed before the mods are applied; the second is what the mission runs under): `[MOD] rules: mod 'howto-rules' sets Salvage=2 CBillMultiplier=150`, then `[GAME_RULES] snapshot networked=false calledShots=1 pilotSkillWeight=100 salvage=2 cbillMultiplier=150`.
4. Same run with `l GameRulesSalvage = 1` added to the install's `options.cfg`: the snapshot shows `salvage=1 cbillMultiplier=150`. Without the mod folder and without that line: the unchanged `salvage=1 cbillMultiplier=100` snapshot and no `[MOD] rules:` line.
5. Screenshot of the Game Rules dialog (New Campaign, or the mech bay Rules button in a bay run, `--via-menu --via-bay mc2_03`): not taken; the dialog was not driven. What was seen is the log lines only. The rules were not played through a mission, so the effect on salvage and pay is the snapshot values, not a measured payout.

## Common mistakes

- Putting the file in the wrong place: it must be `data/config/game_rules.cfg` inside the mod folder, not in the game's own `data/`.
- Expecting a mod to override a value the player already set in `options.cfg`. The player wins; remove the line to see the mod's value.
- Expecting a running campaign to change when a mod changes. A save keeps its rules.
- Comparing a performance or screenshot test baseline recorded under default rules with a run under other rules. The harness stops you for this reason (pass `--allow-nondefault-rules` on purpose).
- Hand-editing a save's `[GameRules]` block with a non-number value: it reads as 0.

## Limits

- The set of rules is fixed. Adding a rule needs a code change.
- A mod switched on while the game runs changes the rule defaults at the next start, not at once.
- The objectives screen still shows the base reward when the C-Bill multiplier is not 100 %. The stipend and salvage refunds are never scaled.
- AI levels change decisions (reaction time, targeting, coordination), never unit stats.

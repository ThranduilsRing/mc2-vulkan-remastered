<!-- doc-status: current | howto-b 2026-12-07 | status: partly verified -->
# How do I change the game rules?

Goal: change how the game plays (heat, called shots, salvage, pay, AI, drop limit) with the Game Rules dialog, set the same choices in a file, and check which rules a mission actually ran under.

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
- The rules are fixed in the code. A mod cannot add a new rule or change a default; it can only change the data the rules act on (for example weapon heat in [add-a-weapon.md](add-a-weapon.md)).

## Worked example

1. In a scratch copy of the game, add two lines to the end of `options.cfg` (keep the Windows line ends):
   ```
   l GameRulesCBillMultiplier = 150
   l GameRulesSalvage = 2
   ```
   Replace the file instead of editing it in place if the install shares files by hard link with another install.
2. Start a New Campaign from the menu: the dialog shows C-Bill multiplier 150 % and Scarce salvage. Change the values you want in the dialog itself, which is the normal route and writes the same keys.
3. Play. At each mission start and each load the game prints one line:
   ```
   [GAME_RULES] snapshot networked=false calledShots=1 pilotSkillWeight=100 salvage=1 cbillMultiplier=100
   ```
   Read `salvage` and `cbillMultiplier` there to confirm which rules the mission ran under. (Salvage 0, 1, 2 are Generous, MC2, Scarce.)

## Check it worked

What I verified: the snapshot line exists and shows the default rules when a mission is started directly with the test harness (`--mission`), even with the two lines above in `options.cfg`. The harness documentation says the same: the direct start always runs the default rules, and the menu path starts the campaign under the `options.cfg` rules. It also refuses to run when the snapshot is not the default (`[RULES] HARD FAIL`) unless you pass `--allow-nondefault-rules`.

What I did not verify: the dialog itself and a mission from the New Campaign path with the changed values. I have no screenshot for this page; the snapshot line above is the evidence.

## Common mistakes

- Putting rules in a mod and expecting them to apply: they are not mod data.
- Editing `options.cfg` and testing with the harness's direct `--mission` start. It ignores the rules and prints the defaults. Use the menu path.
- Comparing a performance or screenshot test baseline recorded under default rules with a run under other rules. The harness stops you for this reason.
- Hand-editing a save's `[GameRules]` block with a non-number value: it reads as 0.

## Limits

- The set of rules is fixed. Adding a rule needs a code change.
- The objectives screen still shows the base reward when the C-Bill multiplier is not 100 %. The stipend and salvage refunds are never scaled.
- AI levels change decisions (reaction time, targeting, coordination), never unit stats.

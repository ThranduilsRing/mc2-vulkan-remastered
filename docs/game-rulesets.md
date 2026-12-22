# Game rulesets and the Advanced rules

A ruleset is a small readable text file of rule numbers. It is the same text a mod ships as
`data/config/game_rules.cfg`, so a community ruleset (for example "canon Battle Value") can travel as a
player file or as a mod without a second format.

## Why

The Game Rules dialog fixes the choices a campaign starts with (drop limit, heat mode, AI, ...). Players
also want to tune the numbers underneath: how far weapons reach, how hard they hit, how fast heat builds
and cools, and what Battle Value counts. Those numbers live in engine code and data files; the Advanced
panel exposes only the ones the simulation already reads, so no knob is cosmetic.

## The file

```
// MechCommander 2 ruleset. One "Key = value" per line; the note after // is the stock value and the allowed range.
DamageScale = 100   // stock 100, 10..500
RangeLaserShort = 70    // meters, 0 = stock
```

- One `Key = value` per line. Keys are case-insensitive. An optional type letter and a `GameRules`
  prefix are accepted so an `options.cfg` line pastes in unchanged.
- `//`, `;` and `#` at the start of a line make a comment. A trailing `// note` after the value is ignored.
- A missing key keeps the stock value; a line that is unknown, not a number or out of range is reported
  and skipped, and the rest of the file still applies.
- Saved files list every rule with its stock value and range in the note, so the file documents itself.
- The mod selection is never part of a ruleset.

Where it lives: the player's data directory, `rulesets/<name>.cfg` (never inside the install). The
Advanced panel's Save ruleset writes there, and Load ruleset lists the files in that folder.

As a mod rule: put the same text at `data/config/game_rules.cfg` in the mod folder. Order of precedence:
stock, then mods in load order, then the player's own saved options.

## Knobs

Weapon range is not a percent; see "Weapon ranges" below. All other values are percents of stock (100 = stock) except `BvExcess` (stock 50). Each is a hook the
simulation or the Battle Value calculator already has.

| Key | Range | Effect |
|---|---|---|
| `DamageScale` | 10..500 | Scales every hit's damage, after the difficulty setting. |
| `HeatGeneration` | 0..500 | Scales the heat each shot adds to a mech's alpha-strike heat. |
| `HeatDissipation` | 25..500 | Scales how fast stored heat bleeds off (200 = twice as fast). |
| `BvWeapon` | 10..400 | Battle Value: weight of weapon value. |
| `BvArmor` | 10..400 | Battle Value: weight of armor. |
| `BvStructure` | 10..400 | Battle Value: weight of internal structure. |
| `BvExcess` | 0..100 | Battle Value: percent of a weapon's value kept once its heat exceeds the mech's sinks. |
| `DamageTaken` | 25..200 | Assist: damage of every hit a unit hostile to the player lands (on the player's or allied units), after the difficulty setting and `DamageScale`. The player's own fire is unchanged. |
| `EnemyAggression` | 25..200 | Assist: weight hostile pilots give the aggressive tactics (Pursue, Hit and Run, Joust) when they pick one. Takes effect with Combat movement set to Maneuvering and with TechBrain. |

The two assists (ACCESS-12) are Advanced knobs like the rest: single player and campaigns only (a networked game always plays stock),
saved with the campaign only when changed, and at 100 the simulation runs exactly the unmodified code.

The page rules (`DropLimitMode`, `Heat`, `AI`, ...) are listed in the same file with their stock value.

## Weapon ranges

Stock MC2 has three range bands (Short, Medium, Long) in the game data (`gamesys.fit` `[WeaponRanges]`) and
every weapon sits in one band. The Advanced panel's Weapon ranges page sets, per weapon class, the maximum
reach in meters of each band: `Range<Class><Band>`, for example `RangeLaserShort = 70`.

- Classes: `Laser`, `PPC`, `LRM`, `SRM`, `Streak`, `Autocannon`, `Gauss`, `MachineGun`, `Cannon`, `Flamer`.
  Bands: `Short`, `Medium`, `Long`.
- `0` (or no line) = stock, the number in the game data. Otherwise `10..600`, in steps of 5; Short must be
  shorter than Medium and Medium shorter than Long (a file that breaks this is pushed up by one step).
- A band's minimum range scales with its maximum (min x newMax / stockMax), so a stretched band keeps its shape.
- The AI's optimal range moves with the weapons that vote for it; Battle Value v2's weapon value uses the
  class reach in place of the band reach. Weapons a mod adds keep their band's stock window.
- Not changed: the range-specialist pilot bonuses and the Short/Medium/Long attack orders.

## Stock is untouched

Every default equals stock. Each hook is skipped when its knob is at 100 (`BvExcess` at 50), so a game
with no custom ruleset runs the original code path and produces the original numbers. Saves omit the
Advanced keys when they are stock, so a stock save is byte-identical to one from a build without them.

## Saves and multiplayer

- Single player and campaign: the knobs are stored in the campaign save's `[GameRules]` block, but only
  those that are not stock. Loading the save restores the same ruleset; an old save has none and plays stock.
  The percent knobs are not written to `options.cfg`; the ruleset file is how a player keeps a favourite set.
  The weapon ranges are: a changed one is written as `GameRulesRange<Class><Band>` (an unchanged one is not), and
  a new campaign starts from them.
- Multiplayer: the wire carries no rules, so every peer must simulate the same ones. A networked
  game always publishes stock (`rulesToPublish`), the Advanced knobs included. When a campaign holds a
  custom ruleset and a networked game starts, the log says the custom ruleset is ignored and every peer plays stock.
  This is the existing policy for all game rules, not a new one.
- The mission difficulty table baked into the build (`difficulty_estimate.h`) is calibrated at stock
  Battle Value, so the lance-versus-mission estimate is only a guide under custom Battle Value weights.

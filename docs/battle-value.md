# Offline MC2 DPS Battle Value

WHAT: `tools/battle_value.py` generates stock unit, weapon, mission-group and
option-comparison tables. It never edits game data or starts the game.
WHY: stock BR does not expose damage/recycle/range tradeoffs or purchase efficiency.
This is **DPS-BV v1**, an authored balance-screening model, not official BV2.

The classic structure is defense plus offense, movement-adjusted defense,
and heat-limited weapons with partial credit for excess firepower. Reference:
[MegaMek's BV implementation](https://github.com/MegaMek/megamek/tree/main/megamek/src/megamek/common/battleValue).
No MegaMek code or weapon ratings are copied. MC2 has different damage units,
real-time fire, movement and heat; the following coefficients are explicit choices.

| Term | Adaptation and reason |
| --- | --- |
| Weapon | `100 * Damage / Recycle * sqrt(maxRange / 60)`. DPS replaces tabletop damage per turn; 100 sets the scale near armor BV. Square-root reach rewards ranged weapons without linear range dominating. |
| Ranges | Stock Gamesys WeaponRanges maxima: 60/120/180 meters for short/medium/long. Modded maxima are read from the overlay. Minimum range, terrain, indirect fire, accuracy and flight time are omitted. |
| Heat | Demand `10 * trunc(Heat) / Recycle`; budget is chassis Heat Index plus each truncated sink Damage. Allocate to highest BV/demand first, full BV within budget and half outside. Ten seconds is an analysis normalization, **not** a claim about MC2 cooling. Current normal fire and the newer alpha heat model differ; ratings express potential heat pressure. |
| Armor | `2.5 * (Total Armor + installed Bulk Damage)`. Structure is `1.5 * sum(BaseInternalStructure)`. No location/rear weighting, gyro bonus or explosive-ammo penalty: MC2 targeting and ammo rules differ. |
| Defense | Multiply armor/structure by `1 + MaxRunSpeed/100 + 0.1*hasJumpJets`, then `1 + 0.1*ECM.Damage` (largest ECM only). MC2 speed classes replace hex movement. Jump credit is mobility, not extra damage. |
| Offense | Multiply heat-adjusted weapons by `1 + speed/200` and `1 + min(sensor.Damage,800)/16000`. Sensors receive a small scouting premium; standard sensor Damage=1 is retained. No stacking sensor or ECM copies. |
| Engine | Nonstandard Engine component advances one stock speed class, matching the existing calibration adapter. Stock removed engine rows are not purchasable upgrades. |
| Ammo | Unlimited ammunition baseline, consistent with stock mission settings. No ammo BV bonus. Limited-ammo campaigns require a different profile; ammo bins still contribute purchase cost. |
| Vehicles | Sum armor locations and internal structure from original object2.pak; speed from VehicleDynamics. No mech heat cap. Cost is unavailable; no invented BV/C-bill for these units. |
| Turrets | Each nonnegative WeaponType/WeaponType1..3 contributes a weapon. DmgLevel is armor-equivalent durability, structure/speed zero. Spotlights excluded. Capture, generator dependencies and starting damage are not simulated. Enemy turrets are classified as avoidable or not; see below. |
| Cost | Chassis C-Bills plus installed component RP (the lab purchase cost column). Zero cost/mass yields an empty efficiency cell, never infinity. |

Run from the source root:

```powershell
py -3 tools/battle_value.py --stock G:/mc2-installs/_lean-seed --object-pak A:/Games/mc2-opengl/mc2srcdata-fresh/objects/object2.pak --out G:/mc2-proofs/battle-value-1
py -3 -m pytest scripts/tests/test_battle_value.py -q
```

Packed stock archives only: loose data/mod directories are deliberately ignored.
The seed's object2.pak is repacked, so the original source-data copy is explicit.
The archive audit matched 1,308 original CSV/FIT/ABL files byte-for-byte; only the
unused badpilots.csv differed (equal-size compressed archive member).
`provenance.csv` hashes every consumed input member/recipe; `units.csv` exposes each
placement; `missions.csv` contains total and side/group rows, **not additive totals
across every row**. Sum group BV once; total rows repeat the contextual totals.

Campaign membership and purchase files come from campaign.fit, drop tons and units
from mission FIT Parts, warrior brain references from warrior lists, turrets from
mission PAK packet 1. Groups preserve squad/brain/active/exists or turret parent.
Parts beyond NumParts are alternative selections and excluded. All primary authored
groups, including dormant/conditional ones, count in cumulative BV. Scripts are read
and hashed, not interpreted: this cannot reconstruct simultaneous waves or prove
victory difficulty. Initially team 0 is allied, team 2 neutral, other positive teams
hostile, matching the SP matrix. ABL ownership and diplomacy changes remain unmodeled.
Peak encounter below replaces the cumulative ratio for balance screening.

Typical player BV greedily repeats the median BV/ton Prime that fits the remaining
weight, up to 12 units. The best authored comparison uses exact tonnage knapsack,
also limited to 12 units. Both use that mission's purchase roster, unlimited copies,
no budget, and omit carried salvage/rewards; neither is a reconstructed player save.
All four Gamesys difficulty **weapon damage** multipliers are evaluated separately
for player and enemy offense. Pilot skill and hit probability are excluded.

Rare Weapons means the repo's core_unlocks example (ER PPC/Clan Gauss).
Stock/Rare/Purchase estimates greedily substitute weapons without increasing
weight or critical count, preserving ammo family. Each candidate recomputes whole-unit
heat efficiency and must improve total BV. Grid shape and placement are unchecked;
the restricted search is neither full legal optimization nor a mathematical bound.
Purchase All includes all loaded stock chassis.
Jump Jets for All assumes free installation: upper bound, ignores fitting/price.
Faster Weapons changes projectile travel (2x), not recycle: BV is unchanged.
Magic overlays affect **both armies**, including vehicle/turret weapons. BT2018 uses
the reviewed compiler recipes and numeric authored-roster curves, not canonical HBS
stats. MW5 recipes inherit the builder's first stock donor gameplay loadout, including
donor tonnage. These roster scenarios assume imports are purchasable immediately.
External MC2X gameplay is absent from this repo; its rows say NOT EVALUATED.

Hand-checked stock examples (all with standard sensors, factor 1.0000625):

| Variant | Defense calculation | Heat-adjusted offense | Total |
| --- | --- | --- | --- |
| Fire Ant Prime | `(2.5*80+1.5*51)*1.27 = 351.155` | Three MGs=120 raw BV; flamers=181.034483, demand=36.206897, budget=22. `(120+181.034483/2+22*5/2)*1.135*1.0000625 = 301.380904` | 652.535904 |
| Hunchback Prime | `(2.5*144+1.5*83)*1.29 = 625.005` | AC20 first; two lasers share remaining heat. Full raw=323.129252, excess demand=2.190476 at laser BV/heat=8.333333; `(323.129252-2.190476*8.333333/2)*1.095*1.0000625 = 343.853973` | 968.858973 |
| Atlas Prime | `(2.5*304+1.5*152)*1.15 = 1136.2` | 3 MG, 4 LRM, AC20, 4 SRM, 4 ER lasers. MG/LRM/AC20 fully credited; remaining budget=22.674185 goes to SRMs, ER lasers half-value. Offense=1016.808011 after speed/sensors. | 2153.008011 |

Focused tests preserve these snapshots and exercise heat allocation, parsing,
multiweapon turrets, initial diplomacy, the 12-pilot cap, invalid statistics,
the turret classifier and peak clustering.

## Enemy split, turrets and peak encounter

Every stock Part is present and active at mission start and no stock ABL calls
ObjectCreate or SetObjectActive, so waves cannot be read from flags. Each enemy
unit gets a role: `static` (turret), `wave` (a Part with exists/active off, or a
brain name containing rein, wv#, wav, ambush, swarm) or `mobile`. The brain rule
is a naming estimate; `units.csv` records the role of every unit.

A turret is avoidable unless it can fire on a required target. Its reach is its
longest weapon band (60/120/180 m) plus 25 m for building footprint and lance
frontage. Gamesys ranges are meters while FIT positions are world units, at
5.01 per meter (mclib/terrain.cpp), so one terrain cell is 8.5 m. Targets come
from the stock FIT objectives:

| Class | Rule | Counts as |
| --- | --- | --- |
| guards-objective | within reach of the edge of a primary (priority 1, visible) target or area | unavoidable |
| on-path | within reach of the straight route: drop zone, then primary targets in authored order | unavoidable |
| guards-secondary | covers only an optional (priority 2, visible) target | avoidable |
| avoidable | none of the above | avoidable |
| unclassified | the mission has no positioned visible objective | unavoidable |

The route is a straight line between targets and real paths bend, so every class
is an estimate. `units.csv` holds each turret's stock position, class and reason.

Peak encounter is the largest cluster of enemy units present at start. Two units
within one long range (180 m, 902 world units) of each other share a cluster
because each can fire on the other's position. Distant garrisons and
script-ordered waves are thus
not added together. `missions.csv` and `balance.csv` carry cumulative,
unavoidable and peak enemy BV with their ratios.

## Existing C++ mc2bv and one readout

`mc2bv::compute` (code/battle_value.cpp) reads profile v1 from
data/defs/rules/battle_value.fit. Defense is `(2.0*armor + 1.5*structure +
1.0*defensive BR) * (1 + 0.01*speed + 0.05*jump)`. Offense sums each weapon's BR
times `0.25 + 0.75*sustainable fraction`, allocated by BR/heat, plus an ammo
bonus `BR * min(0.10, shots*0.002)`, all times `1 + 0.005*speed`. BR is the
authored compbas column 8. It shows nowhere in game: the game binary does not
link it. It runs only in tests/unit/test_battle_value.cpp and in the offline
evaluator `mc2_bv_calibration` behind tools/bv_calibration_report.py. The rules
dialog offers a Battle Value drop mode, but no code computes a BV cap from it.
The in-game combat value is the legacy calcCV (base CV plus BR of every
component), used for targeting and ABL queries, not shown as a battle value.

| Term | mc2bv v1 (BR) | DPS-BV v1 | Mapping |
| --- | --- | --- | --- |
| Armor | 2.0 x armor | 2.5 x (armor + bulk) | coefficient |
| Structure | 1.5 x structure | 1.5 x structure | same |
| Defensive equipment | 1.0 x BR of ECM/AMS | x (1 + 0.1 x ECM damage) | different input |
| Defense speed, jump | 0.01 x speed, 0.05 x jump | speed/100, 0.1 x jump | same shape, jump differs |
| Weapon rating | compbas BR | 100 x DPS x sqrt(range/60) | the one real divergence |
| Heat allocation | BR/heat, 0.25 base | BV/heat, 0.5 base | same algorithm |
| Ammo | up to +0.10 x BR | none (unlimited ammo) | omitted |
| Offense speed | x (1 + 0.005 x speed) | x (1 + speed/200) x sensor | same, plus sensor |

One-off check with a scratch mirror of compute at profile v1 (not regenerated by
the tool): Spearman rank correlation 0.954 over 38 stock variants and over 37
stock weapons; median DPS-BV is 0.54 x mc2bv (0.39 to 0.81). The models rank the
same mechs and differ in scale and weapon rating. One readout: keep mc2bv as the
only future UI number and add a profile v2 with the DPS weapon rating and
coefficients, instead of showing a second, Python-only value. No UI change here.

## In-engine value (profile v2) and the review fixes

The engine computes the same value as `tools/battle_value.py` (`code/battle_value.cpp`, coefficients in
`data/defs/rules/battle_value.fit`, `BvProfile = 2`). The profile-1 ammo-aware calculator still loads from a mod profile
that says `BvProfile = 1`. The baked mission table in `code/difficulty_estimate.h` is regenerated with
`difficulty_table.py` (removed 2026-12-23) and the engagement share recalibrated (four Mad Cats read Veteran on the hardest stock missions).

Fixes from the fable-bv-check review, in both implementations:

- **Missile hit**: one per-hit damage unit for every missile row (`ammoAmount` is stock 1; rack size is visual only, e79d5e45d).
  The weapon's value multiplies its damage by the missiles that land.
- **Heat**: the lab rule is `sum(trunc(heat)) <= Heat Index + sum(trunc(sink damage))`. Jump-jet heat comes off the budget first;
  a weapon that does not fit keeps half its value (`ExcessValue`). Runtime heat is a separate alpha-strike model.
- **Ammo**: no ammo term; a weapon with ammunition is rated like any other (the "Faster Weapons" rule does not change BV).

Pinned values (stock chassis CSVs, variant 0): Atlas Prime 3073, Mad Cat Prime 3500, Urbanmech Prime 634. The Python test
`test_atlas_madcat_urbanmech_are_pinned` and the C++ test `battle_value/v2 pins Atlas, Mad Cat and Urbanmech to the offline tool`
assert the same totals, so the two implementations cannot drift.

The Advanced rules `BvWeapon`, `BvArmor`, `BvStructure` and `BvExcess` scale the profile at run time (`docs/game-rulesets.md`).

## Canon BV mod rule (profile v3)

A mod that ships `data/defs/rules/battle_value.fit` with `l BvProfile = 3` (sample: `data/defs/rules/battle_value.canon.sample.fit`) switches BV to the tabletop (Sarna BV2) arithmetic;
no file leaves profile v2 untouched. Same `.fit` reader, no new parser. Inputs keep their tabletop meaning: armor and structure points, run/jump MP, heat efficiency (`heatBudget`), weapon table BV.
Defense `(armor*2.5 + structure*1.5 + equipment) * (1 + TMM/10)`; offense: weapons sorted by BV (heat ascending on ties), cumulative heat past the efficiency keeps `ExcessValue` (0.5), times `round2((1 + (run + ceil(jump/2) - 5)/10)^1.2)`; total rounds half up.
In the game, `variantValue` feeds MC2 stats through this arithmetic; an MC2-to-tabletop weapon conversion table is separate work. Tests: `battle_value/v3 canon...` in tests/unit/test_battle_value.cpp.

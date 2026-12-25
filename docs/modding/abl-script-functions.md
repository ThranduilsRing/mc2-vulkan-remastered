# Script functions that steer one unit

A mission or brain script (`.abl`) calls these for any unit by its part id (`-1` = the unit that runs the script).
Set functions return 0, or -1 when nothing was set. The settings are kept in saves. A mission that calls none of them plays as before.

| Function | What it does |
|---|---|
| `getUnitDamage(unit)` | Damage in percent of all armor and structure. Works for mechs and vehicles; buildings and turrets answer as in `getObjectDamage`, which keeps returning 0 for mechs and vehicles. |
| `getUnitDmgPts(unit)` | The same in points lost. |
| `setUnitAttackRate(unit, percent)` | Rate of fire: 100 = normal, 50 = half as often, 0 = holds fire. Ramming is not affected. |
| `setUnitGunnery(unit, skill)` | Gunnery skill 0 to 100, for this mission only. |
| `setUnitAutoTarget(unit, on)` | `false`: the unit's target priority list gives it no target. An attack order or `setTarget` still does, a target it already has stays, and `requestTarget` still answers. |
| `setUnitAttackRadius(unit, metres)` | How far away a target may be before the unit drops it. |
| `setUnitTargetPriority(unit, index, type, p1, p2, p3)` | One line of the unit's target list, with the values of `setTargetPriority`. |
| `setUnitSensorVisible(unit, on)` | `false`: no sensor shows the unit, the player's included; it is still seen by eye. Works like a null signature: no sensor-only mark on the map. |
| `orderUnitTurnTo(unit, degrees)` | A standing unit turns to a heading. Ends when it faces it or has a target to fight. |
| `orderUnitShootPoint(unit, point)` | Shoots at a point (`real[3]`) from where it stands, until its next order. |

The two orders return the usual order result (1 = already done, 0 = under way or refused).

Multiplayer: on a client that is not the host, the set and order functions do nothing. `setUnitSensorVisible` does nothing in any match.

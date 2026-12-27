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

## Coordinating scripted groups

`findGroupContact(unit, range, types, roster, first, count, focus)` returns an enemy part id or -1.
Pass a range in metres and a slice of an integer array of part ids, starting at zero-based `first`.
The slice must include the caller's unit and at least one other live teammate.
Combine type bits for ground vehicles (1), mechs (2), aircraft (4), turrets (32) and buildings (64).
Add 128 to allow unarmed movers of the requested types.

With `focus` true, peers report their current opponent and attackers from the last five seconds.
The first eligible report in roster order wins. With `focus` false, any report alerts the unit to
choose its own nearest eligible enemy. Both modes respect the unit's contact or sight, range and type checks.
The query issues no orders. The caller chooses how to react when no peer can help.

Single-player scripts share 64 zero-based mode slots via `setGroupMode(index, mode)` and
`getGroupMode(index)`. Each script decides how a mode affects acquisition. The default is zero.

## Field guidance

In solo MW4 campaigns and battles, the mission save keeps group modes and field guidance
separate from the ABL declarations. Older saves have no route history and retain the old
always-revealed query result for that mission.

- `setFieldPoint(slot, x, y, number, visible, label)` defines slot 1 through 32 in world coordinates.
  Use the radar number for the map and a character array for the heading strip (up to 39 bytes).
  A numbered but invisible point also hides a matching static objective marker in the field.
  A negative number keeps the previous number. Once revealed, a point remains visible.
  Query it with `fieldPointVisible(slot)`.
- `setFieldFocus(slot, part)` selects a visible point and optionally designates a mover. Use zero to
  clear either argument. A negative slot keeps the selected point. A live, detected mover takes precedence while in contact. Losing it restores
  the point. A designation grants no weapon lock. `setUnitSensorVisible(unit, false)` suppresses radar
  and guidance even for friendly movers. Direct sight still works and reveal restores the original signature.

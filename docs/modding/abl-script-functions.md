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

## MC2X mission compatibility

The 0.2.2 run at `2573b2afa9` had 41 failed mission scripts. Zaccarias had only a failed
warrior script, bringing the total to 42 missions. **Uses** counts distinct campaign/mission
pairs with the form in a failing file, including calls after its first error and excluding
comments. **First** counts pairs where that form was on the first error line of a file.
A mission can have several failing files. Repeated unit loads count once.

| Identifier | Args | Argument types in order | Uses | First | Behavior |
|---|---:|---|---:|---:|---|
| `mapsize` | 0 | none | 41 | 9 | Integer switch value. All 41 scripts declare it as an eternal. Nine missions have patrol brains that read it. Without a declaration the terrain side in vertices is used. |
| `setBisMsg` | 3 | integer, char[], integer | 27 | 4 | Show text in the HUD for the given seconds. All calls use channel 0. Each `&` starts a line. |
| `getPilotPhoto` | 1 | integer | 15 | 15 | Return the pilot's integer PictureIndex or -1. Uprise finds Rebel by index 63. |
| `getCurrentTonnage` | 1 | integer | 7 | 5 | Return the object's tonnage as a real, or zero for a missing object. |
| `setNewPilot` | 3 | integer, char[], char[] | 3 | 3 | Assign the named pilot profile and brain to the transferred mover. |
| `setUnitWounds` | 2 | integer, integer | 1 | 1 | Apply the existing pilot wound setter to the unit id and wound count. |
| `setPilotWounds` | 2 | integer, integer | 1 | 0 | Existing setter. REAP2 M19 passes an integer oxygen counter. |
| `removeMoverFromPlayer` | 1 | integer | 1 | 1 | Remove the mover from the home roster and HUD. Dungeons destroys it separately. |
| `autoRepairWithinRadius` | 2 | integer, real | 3 | 3 | The callers compare the result with 2. Return integer 0 without issuing a repair order. |
| `addMoverToInventory` | 3 | integer, integer, integer | 2 | 0 | No-op. Calls pass a part id, 0 or 1, and 0. The inventory flags are unknown. |
| `toggleSalavageCraft` | 0 | none | 3 | 3 | Toggle salvage availability. The spelling is in the scripts. |
| `setAirStrikeEnabled` | 1 | boolean | 1 | 0 | Enable or disable air strikes. |
| `setArtilleryPieceEnabled` | 1 | boolean | 2 | 1 | Control mobile artillery. |
| `setSensorStrikeEnabled` | 1 | boolean | 4 | 1 | Control sensor probes. |
| `setScoutCopterEnabled` | 1 | boolean | 3 | 0 | Control scout copters. |
| `setDroneEnabled` | 1 | boolean | 5 | 0 | Control the drone on the MC2X support page. |
| `setRescueEnabled` | 1 | boolean | 4 | 0 | Control the rescue vehicle. |
| `setSupplyEnabled` | 1 | boolean | 2 | 0 | Control the supply vehicle. |
| `setHumveeEnabled` | 1 | boolean | 1 | 0 | Control the Humvee. |
| `setStingerEnabled` | 1 | boolean | 1 | 0 | Control the Stinger. |
| `setTransportEnabled` | 1 | boolean | 1 | 0 | Control the transport VTOL. |
| `setMarinesEnabled` | 1 | boolean | 4 | 2 | No matching marine support entry. |
| `setElementalEnabled` | 1 | boolean | 3 | 0 | No matching Elemental entry. |
| `setHoverEnabled` | 1 | boolean | 2 | 0 | No unambiguous hovercraft entry. REAP distinguishes hover and lander. |
| `setSpotterEnabled` | 1 | boolean | 2 | 1 | No matching spotter entry. |
| `setDeployerEnabled` | 1 | boolean | 1 | 1 | No matching deployer entry. |
| `toggleDeployer` | 0 | none | 3 | 3 | No matching deployer entry. |

Unsupported calls consume their arguments and log `event=unsupported_mc2x` once per command
per mission. The existing void repair statement and three-argument removal keep their original
signatures. Mission variables, functions and library members take precedence over new names.

## Every command

The game registers these commands. The game writes each row itself: after adding a command, run
`mc2 --dump-script-commands docs/modding/abl-script-functions.md` and commit the page. Names are lower case as registered; scripts are not case sensitive.

<!-- script-commands:begin -->
<!-- script-commands:end -->

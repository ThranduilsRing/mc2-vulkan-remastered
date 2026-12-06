# Pilot mode (direct piloting of a player mech)

Enable: option `PilotMode` (Display tab row) or dev env `MC2_PILOT_MODE=1`. With it off nothing below exists and replays are unchanged.
Only the possessed mech is driven; it uses the same mover control interface and the same weapon fire path as an AI mech
(range, recycle, heat, ammo rules are the sim's own). All pilot input is journaled per sim tick (`P <tick> <payload>` rows).

## Controls (while possessed in the chase or cockpit view; the tactical command hotkeys are quiet there)
| Key | Action |
|---|---|
| W | throttle up (hold; the setting HOLDS when released): forward |
| S | throttle down, then (a second press past zero) reverse |
| A / D | turn the legs left / right: pivots in place when standing (the sim yaws legs regardless of gait), turns on the move while walking |
| Mouse | torso twist and aim, independent of the legs; X full stop; C centre torso |
| F8 | possess the first lance mech / hand it back to the AI |
| F7 | cycle chase, cockpit, tactical view |
| Shift+W | full throttle |
| X | full stop |
| Numpad 0-9 | set the throttle to 0, 11 ... 100 percent in one press |
| Mouse, or Q / E | twist the torso, aim up and down |
| Left / right / middle mouse button (Space / V / B) | fire weapon group 1 / 2 / 3 |
| G | fire weapon group 4 |
| F | alpha strike, every weapon |
| J | jump jets (mechs that have them) |

## Weapon groups
Default: group 1 energy, group 2 ballistic, group 3 missiles, group 4 empty. The weapon list (right side) shows each weapon's group
marks (a dot is an empty slot), name, ammo (`--` is unlimited), recycle bar (green = ready) and an `R` when the reticle point is out of
that weapon's range.
| Key | Action |
|---|---|
| `[` / `]` | move the list highlight |
| 1 - 4 | put the highlighted weapon in / take it out of that group (a weapon can be in several groups) |
| Shift + 1 - 4 | toggle chain fire for the group: one weapon per press, the next one in list order each time; held, one per 0.2 s |
| Home | restore the stock grouping |
A mech keeps its grouping for the rest of the mission across hand-back and re-possession (not across a save or load).

## Speed
The throttle bar shows the current speed in km/h (sim velocity is metres per second), the speed the throttle setting asks for
(`TARGET`) and the chassis top speed (`MAX`). A reverse setting reads `REVERSE`. Target speed uses the same gait rule as the mover:
a walk scales with the throttle percent, above half throttle the mech runs at its run speed.

## Torso, heat
C (held) swings the torso back to the legs' heading at the twist rate. The dial at the bottom centre shows the legs heading (blue, up), the
torso needle and the chassis twist limits (amber ticks); `TORSO +n` is the twist in degrees. The heat bar prints `HEAT WARNING` above 80 percent.

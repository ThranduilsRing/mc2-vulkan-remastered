# Pilot mode (direct piloting of a player mech)

Enable: option `PilotMode` (Display tab row), ON by default (ENGINE-ARCH-02.6); dev env `MC2_PILOT_MODE=1` forces it on. Swap at will: F8 takes the selected (else first) lance mech and gives it back, F7 cycles chase, cockpit and tactical. With the option off nothing below exists and replays are unchanged; with it on and no mech taken the sim is unchanged and the early kick stays on (pilot::drawReadsLiveSim).
Only the possessed mech is driven; it uses the same mover control interface and the same weapon fire path as an AI mech
(range, recycle, heat, ammo rules are the sim's own). All pilot input is journaled per sim tick (`P <tick> <payload>` rows).

## Controls (while possessed in the chase or cockpit view; the tactical command hotkeys are quiet there)
| Key | Action |
|---|---|
| W | throttle up (hold; the setting HOLDS when released): forward |
| S | throttle down, then (a second press past zero) reverse |
| A / D | option "Pilot steering" = Keys: turn the legs left / right (pivots in place when standing). = Mouse (default): while moving, lean the legs' heading 45 degrees off the aim, so that A always goes to the left of the screen and D to the right, also in reverse; released, they swing back under the aim; no effect standing |
| Mouse | aim (torso twist + reticle). Pilot steering = Mouse (default): under throttle (forward or reverse) the legs turn toward the aim at the chassis turn rate and the torso twist shrinks to zero; standing, the legs turn only when the aim leaves the torso twist range, in place. Pilot steering = Keys: the legs ignore the mouse. X full stop; C centre torso |
| F8 | possess the first lance mech / hand it back to the AI (Shift+F8 always toggles the weapon range rings) |
| F7 | cycle chase, cockpit, tactical view |
| (cockpit view) | the possessed mech's own body and attached geometry are not drawn from its eye (sim and RT shadow untouched). The cockpit uses a 90-degree horizontal FOV and a 10 cm near plane. Leaving the cockpit restores the FOV that was active on entry |
| Z | swap the over-the-shoulder side (option "Pilot camera" picks Centered, Over shoulder or Cockpit on taking a mech) |
| Shift+W | full throttle |
| X | full stop |
| Numpad 0-9 | set the throttle to 0, 11 ... 100 percent in one press |
| Mouse, or Q / E | twist the torso, aim up and down |
| Left / right / middle mouse button (N / V / B) | fire weapon group 1 / 2 / 3 |
| G | fire weapon group 4 |
| F | alpha strike, every weapon |
| Space (J alias) | jump jets (mechs that have them) |
| F1 / F2 / F3 / F4 | lance orders: follow me / move to the reticle point / attack the locked target (else the one under the reticle) / hold. The roster tags the lance FOLLOW, MOVING, ATTACK or HOLD. Orders are journaled with the weapon ops. |

## Weapon groups
Missile lock (LRM family, Streak SRM; plain SRM dumb-fires): keep the reticle on a detected enemy in range for half a second to lock. A target within 6 degrees of the reticle ray starts the dwell, the lock holds while it stays within 16 degrees, and survives 1.25 s outside that cone (owner 12-07: "the LRMs take a lot of effort to fire"; the cones were 3 / 10 degrees and the grace 0.75 s; the half-second dwell is the owner's number and is unchanged). Constants: code/pilot_targeting.h.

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

## Pilot display
Option `PilotDisplay` ("Pilot display", Pilot section; applies at once): `0` Automatic (default: the MechWarrior 4 display in missions of a mod whose `mod.json` `campaign_group` is `MechWarrior 4`, the standard HUD everywhere else), `1` Standard, `2` MechWarrior 4. The choice in force logs `[PILOT v1] event=hud_style`. The standard HUD is the one described above, unchanged.
The MechWarrior 4 display (code/pilot_hud_mw4.cpp, layout `makeMw4HudLayout` in code/pilot_hud_layout.h: authored at 1080p, scaled with the height, the 2.5 % side inset, no overlap at 4:3, 16:9 and 21:9) is drawn with our own lines and shapes, bright green on see-through dark green, from the same values the standard HUD reads:
| Place | Part |
|---|---|
| top centre | heading strip, numbers every 10 degrees, own heading boxed; enemy marks red, the objective mark blue |
| under the strip | arrow toward the current objective marker (first shown, unresolved primary objective), its name and distance |
| top left | lance: pilot and mech per line, the possessed one marked, coloured by health |
| top right | weapon table: group cells 1-4, ready light, weapon, ammunition; the firing group lit, a reloading weapon yellow with a filling bar, a destroyed one struck out |
| centre | reticle at the aim point, range above it; torso twist scale under it, tilt scale beside it; red corners and the name at the locked target; missile lock ring |
| bottom centre | round radar, heading up, 600 m with rings at 200 / 400 / 600 m, view cone; enemies red, friends green, objectives blue |
| left of the radar | heat (percent of capacity in a box), jump jet bar |
| right of the radar | throttle bar (reverse below the zero mark, target speed tick), speed in km/h |
| bottom left | target box: distance, name, doll coloured by damage, its weapons (destroyed ones struck out) |
| bottom right | own mech by parts: doll, front and rear armour bars per location |
Not drawn, the game has none: zoom window, nav point list, comms log, heat sink / coolant readouts, jump fuel as a quantity (the jump bar is full when the jets are ready, empty in flight), weapon groups 5-6. The lance order confirmation and the control hint list are standard-display only. No MechWarrior 4 art, font, picture or sound is used.

## Targeting
| Key | Action |
|---|---|
| T / Shift+T | lock the next / previous enemy by range (wraps) |
| R | lock the nearest enemy |
| Y | lock the enemy under the reticle |
| U | clear the lock |
The lock is the sim's own current target for the possessed pilot (`setCurrentTarget`). A shot whose reticle ray strikes a mover is aimed (always hits, section from the impact height); a shot with the ray on terrain at a locked target is fired at the lock with the stock to-hit roll (no new hit model), and range is measured to the lock. The lock keys travel in the per-tick journal (bits 16-20 of the pilot ops) and each change logs `[PILOT v1] event=target`. A red bracket marks the lock in the world; the top-right panel shows the locked (else reticle) target's name, variant, range and a front/rear damage doll (armour per location, then structure: green, yellow, orange, red = armour gone, dark = destroyed).

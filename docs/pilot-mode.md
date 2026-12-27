# Pilot mode (direct piloting of a player mech)

Pilot mode lets the player drive one of their own mechs from a chase or cockpit view, MechWarrior style, inside the same simulation: the possessed mech goes through the mover control interface and the weapon fire path the AI uses, so range, recycle, heat and ammo stay the sim's own.
This page is for developers; every statement names its file and function. The pieces: `code/pilot_drive.cpp` (the state, the tick, input, camera, HUD) behind `code/pilot_drive.h`; the pure, unit-tested headers `code/pilot_drive_core.h` (control mapping), `code/pilot_camera.h` (camera rig and sight ray), `code/pilot_targeting.h` (locks), `code/pilot_weapon_groups.h` (weapon groups), `code/pilot_journal.h` (replay journal); the displays
`code/pilot_hud_layout.h` and `code/pilot_hud_mw4.cpp`. `code/pilot_pick.h`, `code/pilot_drag_rule.h` and `code/pilot_kill_result.h` are not part of
pilot mode: they sort roster pilots for `LogisticsData::getBestPilot`, guard the 'Mech Bay drag and count the medals of the mission result.

## On or off, and which mech
- `requested()` (`code/pilot_drive.cpp`): the gate `MC2_PILOT_MODE`, the option "Pilot mode" (`pilotMode`, on by default) or the game rule "Pilot only"
  asks for it. `enabled()` is `pilotAvailable(requested(), mc2::net::active())` (`code/pilot_drive_core.h`): never in a network match, because a pilot's keys are not sent and a driven mech would drift the two games apart.
- With the option on and no mech taken the simulation is unchanged and the early render kick stays on (`drawReadsLiveSim` calls `hudReadsLiveSim`).
- Candidates are the player's own commandable mechs in object-manager order (`gatherCands`; allied AI mechs share the home team but belong to another
  commander). F8 takes the selected own mech, else the first eligible one (`pickInitialMech` in `code/pilot_targeting.h`, through `pickLanceMech`); is there none, the answer is "No mech to pilot" for 5 s.
- Tab / Shift+Tab (`pickSwitchMech`, `pickSwitchTarget`): the next or previous eligible own mech; the old one gets a stop order and the view is kept.
- F8 again hands the mech back: the AI takes it with a stop order (`simTickBegin`, event `release`); the tactical camera returns over the mech with
  the height, angle and zoom from before (`updateCamera`, `s_tacticalCam`).
- A destroyed or disabled mech drops the seat (event `lost`); with "Pilot only" that loses the mission (`loseMission` calls `Mission::forceTerminate`).
- Switching the option off while possessed hands the mech back (`releaseWhenDisabled`). A session whose mech left the object list, or a mission clock
  that went backwards (a new mission, a load), is reset (`validateSessionAt`, `sessionStale`).

## Views and the camera
- Three views (`View` in `code/pilot_drive.h`): Tactical, Chase, Cockpit; the chase view sits over the right shoulder or centred (`Session::shoulder`).
  F7 steps shoulder, centred, cockpit, tactical (`simTickBegin`, event `view`); with "Pilot only" the tactical step is skipped (`ordersLocked`). The option
  "Pilot camera" picks the first view on possession (`possess`: Centered, Over shoulder or Cockpit); Z swaps the shoulder side (`kOpShoulderSwap`).
- Every sim tick in a pilot view `placeSight` places one eye and one optical axis: the yaw is the torso's heading, the pitch comes from `aimPitch`
  (`code/pilot_camera.h`) and the pointer travel (`mouse::pitchGain`). `traceAim` traces the sight along that axis and `updateCamera` draws through
  it, so what is drawn is what is tested; collision may shorten the arm, never turn the aim.
- Chase rig (`chaseRig`, `placeChase` in `code/pilot_camera.h`): the slot stands 7.77 m above the foot, times the mech's size scale (`sizeScale`:
  model radius over 7.5 m, at most 2.2); the aim point beside it (`anchor`) is shifted 7 m to the side for the shoulder look (`kShoulderMeters`); the eye sits 30.4 m behind it along the
  view axis, times the size and the wheel zoom (`wheelZoom`, 0.6 to 1.8); the pitch runs from 89.9 degrees up to 50 degrees down, neutral 9.7 degrees down;
  the camera range is 71 m (`kFocusAheadM`).
- The spring arm (`springArm`, `easeArm`): buildings, turrets and terrain objects near the arm are blockers (`chaseBlockers`; a tree counts as its
  trunk only); the eye stops 1.5 m short of a blocker and never comes nearer than 8 m times the size (0.5 m when a blocker sits right at the slot); the terrain is swept from the slot with 2 m
  clearance (`placeChase`). The arm closes at once and eases out 15 percent per tick; shots aimed low close the framing to 12 m times the size.
- Cockpit (`cockpitRig`): the eye is the cockpit node, else the hit nodes, else the raised shape nodes (`FlightCentre`), at least 2 m above ground
  or water; the pitch runs from 89.9 degrees up to 65 degrees down. The lens is 90 degrees horizontal with a 10 cm near plane (`cockpitLens`,
  `cockpitLensFor`); the field of view from before comes back on leaving (`CockpitFovRestore`). The mech's own body is not drawn from its own eye,
  nor in the chase view when the eye had to come inside the body (`hidesOwnBody`).
- Display only: `displayRig` slides the drawn eye along the axis when the visual terrain is higher than the gameplay height; `Camera::MIN_PERSPECTIVE`
  is widened while a pilot view is up and restored after (`updateCamera`); trees whose crown holds the eye or the eye-to-mech line are not drawn
  (`updateFoliageFade`, at most 32); movers standing in the pilot's sight are hidden for the draw (`collectObstructions`, `obscuresPilot`,
  `hidesObstruction`), never for contacts or collision.

## The sight
- `traceAim` casts the ray from the eye along the axis and keeps the nearest of: the terrain or water surface (`surfaceHit` walks the terrain grid
  edges); detected live enemy movers as 7 m spheres (`sightHit`; a fallen one is flattened; picking starts at the pilot's depth); buildings and
  turrets as cylinders or spheres (`rayCylinderHit`, `raySphereHit`: an enemy structure becomes the target, a friendly one only blocks, `structureStrike`).
  Open sky names a point at the reach of the longest weapon, measured from the shooter (`skyDistance`).
- The result `Aim` carries the point, the target, the 3D range from the mech (`targetRangeM`) and the impact height as a fraction (`heightFrac`);
  `fireHeld` turns the fraction into a section (above 0.62 top, below 0.33 bottom).
- Target lock (`pickTarget` in `code/pilot_targeting.h`, sampled in `simTickBegin`): the live detected enemies, ordered by range then id; keys T next,
  Shift+T previous, R nearest, Y under the reticle, U clear; a lock whose target died or dropped off the sensors goes. The lock becomes the mech
  pilot's current target (`setCurrentTarget`), so the sim's own weapons follow it.
- Missile lock for lock-required weapons (`lockStep`, `lockRequired`): a detected, in-range target within 6 degrees of the ray starts a dwell of
  15 ticks; the lock holds within 16 degrees and survives 38 ticks off target. The sample is the reticle's target, else the nearest enemy in the
  cone, else the nearest non-friendly structure (`simTickBegin`). Such a weapon flies at the HUD lock when it is in 3D reach, else at the reticle
  lock (`missileAimSource`, `pickMissile`); no lock, no shot.
- Aim assist (`clampAimAssist`, `aimFallsBackToLock`): Off, only a ray that strikes a unit connects; "Lock assist", a shot whose ray strikes nothing
  goes at the locked target with the stock to-hit roll, unless a surface lies between.

## Controls (`sampleFrameInput` once per render frame; acted on by `simTickBegin` and `driveStep`)
| Key | Action |
|---|---|
| W | walk forward; released, the setting falls back to the numpad speed or to zero (`step` in `code/pilot_drive_core.h`) |
| Shift+W | run, when the chassis can |
| S | slow down; held on, the setting rests one tick at zero and then reverses (a detent at zero) |
| X or Backspace | full stop |
| Numpad 0-9 | set the speed to 0, 11 ... 100 percent (`opSetThrottle`, `throttleForStep`); W or S cancels it |
| A / D | option "Pilot steering" = Keys: turn the legs. = Mouse (default): lean the legs' heading 45 degrees off the aim (`mouseSteerTurn`, `kLeanDeg`): under throttle the legs turn toward the aim; standing, only when the aim leaves the torso twist range; in reverse the lean swaps (`leanFor`) |
| Mouse | twist the torso and aim up and down (`twistGain`, `pitchGain`); Q / E twist by keys; the wheel zooms the chase view (`accumulateWheel`) |
| C (held) | swing the torso back to the legs' heading at the twist rate (`kOpCenterTorso`, `step`) |
| Space or J | jump jets, one hop per press (`JumpEdge::tick`, `pickJumpGoal`) |
| Left / right / middle mouse button, N / V / B | fire weapon group 1 / 2 / 3; G group 4; F alpha strike |
| `[` / `]`, 1-4, Shift+1-4, Home | edit the weapon groups (below) |
| T / Shift+T, R, Y, U | the target lock (above) |
| Z | swap the shoulder side |
| F8 | take or hand back a mech (Shift+F8 is always the weapon range rings) |
| F7; Tab / Shift+Tab | cycle the views; switch mechs |
| F1-F4 (F5 with "Pilot only") | lance orders (below) |
| H or P | show the control hints for 40 s (not journaled) |
A joystick or HOTAS adds to the keys and the mouse through the same fields and the journal (`gos::joystick::state()` in `sampleFrameInput`, experimental).

## Driving (`driveStep`, called from `BattleMech::updateMovement` for the possessed mech only)
- `step` (`code/pilot_drive_core.h`) turns the input into what the mover control interface takes: a gesture (stand, walk, run, reverse), a
  throttle percent, a leg turn and a torso turn. The setting rises and falls at 0.5 per second; a walk scales 35 to 100 percent (`gaitFor`); the
  leg turn per tick is the chassis turn rate the mover passes in, cut by up to 40 percent at speed; `chassisTurnRate` computes an MW-style rate from the tonnage (45 to 120 deg/s).
  In the tactical view while possessed the mech holds a full stop, and the keys and the mouse go to the command view (`commandKeyPassesInPilotView`, `hidesGui`).
- The mech translates along the torso's heading, the camera's ground heading (`moveVector`); with mouse steering plus the A/D lean.
- Blocked ground: the step slides along it (`slideStep`); a collision, or 75 ticks (2.5 s) without moving although the throttle asks for it, blocks
  the mech (`stallStep`, `blockStep`): the setting drops, the legs stand and the HUD says BLOCKED until the pilot lets go of W, turns or presses a
  numpad key. The stock deflection by trees and terrain objects does not turn a possessed mech (`suppressCollisionTurn`), and the stock brake does not hold a throttled one (`holdsBrake`).
- Heat belongs to the pilot session (`fireHeld`): every shot adds its weapon heat (`mc2::heat::weaponCost`); at capacity the mech shuts down
  (throttle 0, no fire) and restarts at half. A shut-down mech coasts to a halt (`driveStep`); it cools through its sinks (`cooledHeat`, `coolingCapacity`).

## Weapon groups (`code/pilot_weapon_groups.h`)
- Up to 16 weapons (`kMaxWeapons`) in four groups. `groupOf` (`code/pilot_drive.cpp`) sorts by the weapon's form; `resetDefaults` puts energy on 1,
  ballistic on 2, missiles on 3, group 4 empty. A weapon may be in several groups; each group has a chain-fire bit, and the list has a highlight.
- Edits are bit ops OR-ed into the tick's journal word (`applyOps`): `[` / `]` move the highlight, 1-4 put the highlighted weapon in or out of that
  group (`opToggleMember`), Shift+1-4 toggle chain fire (`opToggleChain`), Home restores the stock grouping (`kOpResetDefaults`). They count only while a pilot view is up (`simTickBegin`).
- The set is kept per mech for the rest of the mission (`saveGroups`, `loadGroups`, keyed by part id) and reused only for the same loadout
  (`sameLoadout`); it is not saved with the game.
- Fire (`fireHeld`): alpha fires every weapon, a held group its members (`groupFireList`); a chain group fires one weapon per press, then one every
  6 ticks (0.2 s) while held, cycling from after the last one (`chainCandidates`, `chainDue`, `chainFired`). Each weapon goes through
  `BattleMech::fireWeapon` like an AI shot: a disabled, destroyed or empty weapon is skipped, range is checked with `weaponInRange`, and the sim may still refuse (recycle).

## Lance orders (`issueLanceOrder`)
- F1 follow me, F2 move to the reticle point, F3 attack the lock, F4 hold (`lanceOrderOf` in `code/pilot_targeting.h`); F5 free fire only with
  "Pilot only". They send the player's other mechs the same pilot orders the tactical command bar issues. Follow is sent again when the pilot
  moved 15 m and 60 ticks passed (`followDue`); free fire is re-issued every 60 ticks, and a mate farther than 60 m comes back (`kFreeRegroupMeters`). Journaled with the weapon ops.

## Pilot only (game rule "Pilot only", `pilotOnly`)
- `pilotOnly()` is the rule in force and no match. The seat is the mech driven so far or the one a save names (`pickOnlySeat`, `setLoadedSeat`,
  `onlySeatWatchId`), else the first own mech on the force bar; a lost mech never passes the seat on. `ordersLocked()`: only Esc reaches the
  tactical handler (`commandKeyPasses`); F8 and Tab do nothing. A force without a mech plays as usual (`sampleFrameInput` sets `onlyNone` when `pickOnlyMech` finds none). The lance follows from the start.

## Displays (`drawHud`; the rectangles in `makeHudLayout`, `code/pilot_hud_layout.h`, authored at 1080p and scaled by the window height)
- Standard: the reticle and the target label with its range, `LOCK` / `NO LOCK`, `TORSO +n`, `TWIST LIMIT`, `BLOCKED`; the throttle bar (`THROTTLE`, `REVERSE`); the
  heat bar with `HEAT WARNING` above 80 percent and `HEAT  SHUTDOWN`; the target panel with front and rear views of the stock mech icon, recoloured per
  location (`drawTargetPanel`); the own panel, the compass and the roster (`drawOwnPanel`, `drawCompass`, `drawRoster`). Fire warnings
  of `Volley::warning`: `MUZZLE BLOCKED`, `OUT OF RANGE`, `LOCK OUT OF RANGE`, `LOCK OFF SIGHT`, `SIGHT OUT OF RANGE`; of `fireHeld`: `SHUTDOWN`, `PARKED`, `FALLEN`.
- Option "Pilot display" (`mw4DisplayWanted`): Automatic uses the MechWarrior 4 display in the missions of a mod whose campaign group is
  "MechWarrior 4" (`PlayerFrontEnd::scanModCampaigns`), ours elsewhere; Standard and MechWarrior 4 force one. The MechWarrior 4 display is drawn
  with ImDrawList lines and shapes in `code/pilot_hud_mw4.cpp` (`drawMw4Hud`: heading strip, lance, weapon table, radar, gauges, target box, own
  mech, reticle, lock corners) on the rectangles of `makeMw4Layout` (`code/pilot_hud_layout.h`); its values are gathered in `drawMw4Display`
  (`code/pilot_drive.cpp`). The dolls use the game's mech icons, tinted green (`dollImage`).

## How it differs from the command view
| | Command view | Pilot view |
|---|---|---|
| Screen | the tactical GUI and command bar (`tacticalGuiDrawn`) | hidden while a pilot view is up and the menu is closed (`hidesGui`, `pilotOwnsScreen`); the results always show |
| Keys | the stock command table | only Esc, and everything while the menu is open (`commandKeyPassesInPilotView`, `commandKeyPasses`) |
| Mouse | orders, selection, drag box | the pointer is hidden and only its travel counts (`sampleFrameInput`); the stock GUI gets no pointer event (`stockMouseReaches`) |
| Selection marks | bars, brackets and name | off for the possessed mech (`maskDrawFlags`; `setDrawBars(false)` and friends in `simTickBegin`) |
| Movement | the brain's path | `driveStep` fills the same control settings the AI path fills |
| Firing | the brain's fire orders | `fireHeld` calls `fireWeapon` weapon by weapon; the heat is the session's |
| Camera | the stock camera | the eye the tick placed (`updateCamera`), without the stock terrain clamp |
- The in-mission menu (Esc): `setMenuOpen` yields the keys, the mouse and the screen to it; the pilot view stays behind it.
- The simulation of every other mech is the same in both views.

## Journal, replay and logs
- Per sim tick the whole pilot input is one value `TickInput` (`code/pilot_journal.h`): the held controls, the pointer travel, the possess, view
  and switch requests, the wheel steps, the weapon-group ops, the starting camera and the settings in force (aim assist, steering, mouse).
  `encodeTick` writes it as hex words, `decodeTick` reads it back, and a replay feeds `simTickBegin` the row of the tick (`mc2::replay::pilotPlayback`).
  A row is written only for gameplay input, or for a take (`journalWorthy`).
- Not journaled, derived from the simulation each tick: the aim, the target lock candidates and the missile lock (`lockStep`).
- Logs: `[PILOT v1]` rows from many functions, with events such as possess, release, switch, view, nomech, lost, target, mlock, mlock_dwell_start,
  mlock_dwell_lost, fire, nofire, nolock, blocked, shutdown, restart, session_reset, pilot_only_lost, only_seat, steer, assist, lance, slid, jump,
  after_release, hud_hidden, plus a row per tick; `[PILOTCAM v1]` per frame from `updateCamera`, and the blockers and the foliage from `placeSight` and `updateFoliageFade`.

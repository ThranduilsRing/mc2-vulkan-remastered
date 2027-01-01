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

The game prints each row itself. After adding a command, run `MC2_LOG=1 mc2.exe --dump-script-commands > rows.txt` in an installed game (the switch needs an installed game: it starts no window and reads the game data; without `MC2_LOG=1` the game sends its output to nowhere), keep the lines of rows.txt that begin with `|`, and paste them between the two marker comments. Names are lower case as registered; scripts are not case sensitive.

<!-- script-commands:begin -->
| Command | Parameters | Returns | Order |
|---|---|---|---|
| `getid` | none | integer | no |
| `gettime` | none | real | no |
| `gettimeleft` | none | real | no |
| `selectobject` | integer | integer | no |
| `selectwarrior` | integer | integer | no |
| `getwarriorstatus` | integer | integer | no |
| `getcontacts` | integer[], integer, integer | integer | no |
| `getenemycount` | integer | integer | no |
| `selectcontact` | integer, integer | integer | no |
| `getcontactid` | none | integer | no |
| `iscontact` | integer, integer, integer | integer | no |
| `getcontactstatus` | integer[] | integer | no |
| `getcontactrelativeposition` | real, real | integer | no |
| `settarget` | integer, integer | nothing | no |
| `gettarget` | integer | integer | no |
| `getweaponsready` | integer[], integer | integer | no |
| `getweaponslocked` | integer[], integer | integer | no |
| `getweaponsinrange` | integer[], integer | integer | no |
| `getweaponshots` | integer | integer | no |
| `getweaponranges` | integer, real[] | nothing | no |
| `getobjectposition` | integer, real[] | nothing | no |
| `getintegermemory` | integer | integer | no |
| `getrealmemory` | integer | real | no |
| `getalarmtriggers` | integer[] | integer | no |
| `getchallenger` | integer | integer | no |
| `gettimewithoutorders` | none | real | no |
| `getfireranges` | real[] | nothing | no |
| `getattackers` | integer[], real | integer | no |
| `getattackerinfo` | integer | real | no |
| `setchallenger` | integer, integer | integer | no |
| `setintegermemory` | integer, integer | nothing | no |
| `setrealmemory` | integer, real | nothing | no |
| `hasmovegoal` | none | boolean | no |
| `hasmovepath` | none | boolean | no |
| `sortweapons` | integer[], integer, integer | integer | no |
| `getvisualrange` | integer | real | no |
| `getunitmates` | integer, integer[] | integer | no |
| `gettacorder` | integer, real, integer[] | integer | no |
| `getlasttacorder` | integer, real, integer[] | integer | no |
| `getobjects` | integer, integer[] | integer | no |
| `orderwait` | real, boolean | integer | no |
| `ordermoveto` | real[], boolean | integer | no |
| `ordermovetoobject` | integer, boolean | integer | no |
| `ordermovetocontact` | boolean | integer | no |
| `orderpowerdown` | none | integer | no |
| `orderpowerup` | none | integer | no |
| `orderattackobject` | integer, integer, integer, integer, boolean | integer | no |
| `orderattackcontact` | integer, integer, integer, boolean | integer | no |
| `orderwithdraw` | none | integer | no |
| `objectinwithdrawal` | integer | integer | no |
| `damageobject` | integer, integer, integer, real, integer, real, real | integer | no |
| `setattackradius` | real | real | no |
| `objectchangesides` | integer, integer | nothing | no |
| `distancetoobject` | integer, integer | real | no |
| `distancetoposition` | integer, real[] | real | no |
| `objectsuicide` | integer | nothing | no |
| `objectcreate` | integer | integer | no |
| `objectexists` | integer | integer | no |
| `objectstatus` | integer | integer | no |
| `objectstatuscount` | integer, integer[] | nothing | no |
| `objectvisible` | integer, integer | integer | no |
| `objectside` | integer | integer | no |
| `objectcommander` | integer | integer | no |
| `objectclass` | integer | integer | no |
| `settimer` | integer, integer or real | integer | no |
| `checktimer` | integer | real | no |
| `endtimer` | integer | nothing | no |
| `setobjectivestatus` | integer, integer | integer | no |
| `checkobjectivestatus` | integer | integer | no |
| `setobjectivetype` | integer, integer | integer | no |
| `checkobjectivetype` | integer | integer | no |
| `playdigitalmusic` | integer | integer | no |
| `stopmusic` | none | integer | no |
| `playsoundeffect` | integer | integer | no |
| `playvideo` | char[] | integer | no |
| `setradio` | integer, boolean | integer | no |
| `playspeech` | integer, integer | integer | no |
| `playbetty` | integer | integer | no |
| `setobjectactive` | integer, boolean | integer | no |
| `objecttypeid` | integer | integer | no |
| `getterrainobjectpartid` | integer, integer | integer | no |
| `objectremove` | integer | integer | no |
| `inarea` | integer, real[], real, integer | boolean | no |
| `createinfantry` | integer, integer, real[], integer | integer | no |
| `getsensorsworking` | integer | integer | no |
| `getcurrentbrvalue` | integer | integer | no |
| `setcurrentbrvalue` | integer, integer | nothing | no |
| `getarmorpts` | integer | integer | no |
| `getmaxarmor` | integer | integer | no |
| `getpilotid` | integer | integer | no |
| `getpilotwounds` | integer | real | no |
| `setpilotwounds` | integer, integer | nothing | no |
| `getobjectactive` | integer | integer | no |
| `getobjectdamage` | integer | integer | no |
| `getobjectdmgpts` | integer | integer | no |
| `getobjectmaxdmg` | integer | integer | no |
| `setobjectdamage` | integer, integer | integer | no |
| `getglobalvalue` | integer | real | no |
| `setglobalvalue` | integer, integer or real | nothing | no |
| `setobjectivepos` | integer, integer or real, integer or real, integer or real | nothing | no |
| `setsensorrange` | integer, real | nothing | no |
| `settonnage` | integer, real | nothing | no |
| `setexplosiondamage` | integer, real | nothing | no |
| `setexplosionradius` | integer, real | nothing | no |
| `setsalvage` | integer, integer, integer | boolean | no |
| `setsalvagestatus` | integer, boolean | boolean | no |
| `setanimation` | integer, integer, integer | nothing | no |
| `setrevealed` | integer, integer or real, real[] | nothing | no |
| `getsalvage` | integer, integer, integer[], integer[] | nothing | no |
| `orderrefit` | integer, integer | nothing | no |
| `setcaptured` | integer | nothing | no |
| `ordercapture` | integer, integer | nothing | no |
| `setcapturable` | integer, boolean | nothing | no |
| `iscaptured` | integer | integer | no |
| `iscapturable` | integer, integer | boolean | no |
| `wasevercapturable` | integer | boolean | no |
| `setbuildingname` | integer, integer | nothing | no |
| `callstrike` | integer, integer, real, real, real, boolean | nothing | no |
| `callstrikeex` | integer, integer, real, real, real, boolean, real | nothing | no |
| `orderloadelementals` | integer | nothing | no |
| `orderdeployelementals` | integer | nothing | no |
| `addprisoner` | integer, integer | integer | no |
| `lockgateopen` | integer | nothing | no |
| `lockgateclosed` | integer | nothing | no |
| `releasegatelock` | integer | nothing | no |
| `isgateopen` | integer | boolean | no |
| `getrelativepositiontopoint` | real[], real, real, integer, real[] | nothing | no |
| `getrelativepositiontoobject` | integer, real, real, integer, real[] | nothing | no |
| `getunitstatus` | integer | real | no |
| `repair` | integer, real | nothing | no |
| `getfixed` | integer, integer, integer | integer | no |
| `getrepairstate` | integer | integer | no |
| `isteamtargeting` | integer, integer, integer | boolean | no |
| `isteamcapturing` | integer, integer, integer | boolean | no |
| `sendmessage` | integer, integer | nothing | no |
| `getmessage` | integer | integer | no |
| `gethometeam` | none | integer | no |
| `isserver` | none | boolean | no |
| `calcpartid` | integer, integer, integer, integer | integer | no |
| `setdebugstring` | integer, integer, char[] | nothing | no |
| `break` | none | nothing | no |
| `pathexists` | integer, integer, integer, integer, integer | integer | no |
| `convertcoords` | integer, real[], integer[] | integer | no |
| `newmoveto` | real[], integer | integer | yes |
| `newmovetoobject` | integer, integer | integer | yes |
| `newpower` | boolean | integer | yes |
| `newpower_part` | integer, boolean | integer | yes |
| `newattack` | integer, integer | integer | yes |
| `newcapture` | integer, integer | integer | yes |
| `newscan` | integer, integer | integer | yes |
| `newcontrol` | integer, integer | integer | yes |
| `coremoveto` | real[], integer | integer | yes |
| `coremovetoobject` | integer, integer | integer | yes |
| `corepower` | boolean | integer | yes |
| `coreattack` | integer, integer | integer | yes |
| `corecapture` | integer, integer | integer | yes |
| `corescan` | integer, integer | integer | yes |
| `corecontrol` | integer, integer | integer | yes |
| `coreeject` | none | integer | yes |
| `setpilotstate` | integer | integer | no |
| `getpilotstate` | none | integer | no |
| `getnextpilotevent` | integer[] | integer | no |
| `settargetpriority` | integer, integer, integer, integer, integer | integer | no |
| `setdebugwindow` | integer, integer | integer | no |
| `setmoviemode` | none | nothing | no |
| `endmoviemode` | none | nothing | no |
| `fadetocolor` | integer, real | nothing | no |
| `forcemovieend` | none | integer | no |
| `getcameraposition` | real[] | nothing | no |
| `setcameraposition` | real[] | nothing | no |
| `setcameragoalposition` | real[], real | nothing | no |
| `getcameragoalposition` | real[] | nothing | no |
| `getcamerarotation` | real[] | nothing | no |
| `setcamerarotation` | real[] | nothing | no |
| `setcameragoalrotation` | real[], real | nothing | no |
| `getcameragoalrotation` | real[] | nothing | no |
| `getcamerazoom` | none | real | no |
| `setcamerazoom` | real | nothing | no |
| `getcameragoalzoom` | none | real | no |
| `setcameragoalzoom` | real, real | nothing | no |
| `setcameravelocity` | real[] | nothing | no |
| `getcameravelocity` | real[] | nothing | no |
| `setcameragoalvelocity` | real[], real | nothing | no |
| `getcameragoalvelocity` | real[] | nothing | no |
| `setcameralookobject` | integer | nothing | no |
| `getcameralookobject` | none | integer | no |
| `getcameraframelength` | none | real | no |
| `getmissionwon` | none | boolean | no |
| `getmissionlost` | none | boolean | no |
| `getobjectivesuccess` | none | boolean | no |
| `getobjectivefailed` | none | boolean | no |
| `getenemydestroyed` | none | boolean | no |
| `getfriendlydestroyed` | none | boolean | no |
| `getplayerincombat` | none | boolean | no |
| `getsensorsactive` | none | boolean | no |
| `getcurrentmusicid` | none | integer | no |
| `getmissiontune` | none | integer | no |
| `requesthelp` | integer, real[], real, real[], real, integer | real | no |
| `requesttarget` | real[], real | integer | no |
| `requestshelter` | integer or real | integer | no |
| `mcprint` | any | nothing | no |
| `getmissionstatus` | none | integer | no |
| `addtriggerarea` | integer, integer, integer, integer, integer, integer | integer | no |
| `istriggerareahit` | integer | boolean | no |
| `resettriggerarea` | integer | nothing | no |
| `removetriggerarea` | integer | nothing | no |
| `getweapons` | integer[], integer | integer | no |
| `setmovearea` | real[], real | nothing | no |
| `getweaponsstatus` | integer[] | integer | no |
| `cleartacorder` | none | nothing | no |
| `playwave` | char[], integer | integer | no |
| `objectteam` | integer | integer | no |
| `setwillhelp` | boolean | boolean | no |
| `getlastscan` | none | integer | no |
| `getmapinfo` | integer[] | nothing | no |
| `getgeneralalarm` | none | integer | no |
| `setgeneralalarm` | integer | nothing | no |
| `isoffmap` | real[] | boolean | no |
| `setgoalplanning` | boolean | boolean | no |
| `seteject` | boolean | boolean | no |
| `setkeepmoving` | boolean | boolean | no |
| `animationcallout` | integer, boolean, boolean, real, integer | boolean | no |
| `tutorialtext` | integer | nothing | no |
| `guiisaoe` | none | boolean | no |
| `logisticsscreenid` | none | integer | no |
| `logisticsanimationcallout` | integer, boolean, real, integer | boolean | no |
| `logisticsincallout` | none | boolean | no |
| `isplayingvoiceover` | none | boolean | no |
| `getlogisticstime` | none | real | no |
| `stopvoiceover` | none | nothing | no |
| `incallout` | none | boolean | no |
| `setinvulnerable` | boolean | nothing | no |
| `freezegui` | boolean | nothing | no |
| `setwillrequesthelp` | boolean | nothing | no |
| `tdebugstring` | char[] | nothing | no |
| `isdeadorfled` | integer | boolean | no |
| `printteamstatus` | integer | nothing | no |
| `settextmsg` | integer, any, integer | nothing | no |
| `setlargemsg` | integer, any, integer | nothing | no |
| `setmissiontune` | integer | nothing | no |
| `addresourcepoints` | integer | nothing | no |
| `addmoney` | integer | nothing | no |
| `settxtbuildingname` | integer, char[] | nothing | no |
| `ablprint` | char[], integer or real | nothing | no |
| `teleporttopoint` | integer, real[] | nothing | no |
| `addmovertoplayer` | integer, integer, integer | nothing | no |
| `removemoverfromplayer` | integer, integer, integer | nothing | no |
| `setbrain` | integer, char[] | nothing | no |
| `setbrainnew` | integer, char[] | nothing | no |
| `setpartid` | integer, integer | nothing | no |
| `destroymechbodylocation` | integer, integer | nothing | no |
| `damagemecharmor` | integer | nothing | no |
| `setmechgesture` | integer, integer | nothing | no |
| `setunitforcegroup` | integer, integer | nothing | no |
| `toggleairstrike` | none | nothing | no |
| `togglesensorstrike` | none | nothing | no |
| `toggleartillerypiece` | none | nothing | no |
| `togglerepairtruck` | none | nothing | no |
| `togglesalvagecraft` | none | nothing | no |
| `setrepairtruckenabled` | boolean | nothing | no |
| `setsalvagecraftenabled` | boolean | nothing | no |
| `gettargetrelativeposition` | integer, real variable, real variable | nothing | no |
| `getrelativepositiontotarget` | integer, integer or real, integer, real[] | nothing | no |
| `newdistancetoposition` | integer, real[] | real | no |
| `numfriendswithinradius` | integer, integer or real | integer | no |
| `numenemieswithinradius` | integer, integer or real | integer | no |
| `hasorderfromplayer` | none | boolean | no |
| `isselected` | none | boolean | no |
| `isrefit` | none | boolean | no |
| `needsrefit` | none | boolean | no |
| `hirepilot` | char[] | nothing | no |
| `addnewpilot` | integer, char[], char[] | nothing | no |
| `addnewpilottoplayer` | integer, char[], char[] | nothing | no |
| `autorepairwithinradius` | integer, integer or real | nothing | no |
| `automedicalwithinradius` | integer, integer or real | nothing | no |
| `autoscan` | none | boolean | no |
| `scanareacapture` | integer or real | integer | no |
| `scanarearepair` | integer or real | nothing | no |
| `setcampaignglobalvar` | integer, integer | nothing | no |
| `getcampaignglobalvar` | integer | integer | no |
| `setfixedbuildingrp` | integer, integer | nothing | no |
| `gettimeoflaststep` | none | real | no |
| `iscurtacordermoveorder` | none | boolean | no |
| `getcurtacordertime` | none | real | no |
| `clearmoveorders` | none | nothing | no |
| `setunitgunnery` | integer, integer | integer | no |
| `getunitdamage` | integer | integer | no |
| `getunitdmgpts` | integer | integer | no |
| `setunitattackrate` | integer, integer | integer | no |
| `setunitautotarget` | integer, boolean | integer | no |
| `setunitattackradius` | integer, real | integer | no |
| `setunittargetpriority` | integer, integer, integer, integer, integer, integer | integer | no |
| `setunitsensorvisible` | integer, boolean | integer | no |
| `orderunitturnto` | integer, real | integer | no |
| `orderunitshootpoint` | integer, real[] | integer | no |
| `mw4face` | integer, integer | boolean | no |
| `mw4lastattacker` | integer, real | integer | no |
| `mw4newstrikes` | real[] | integer | no |
| `mw4event` | char[] | boolean | no |
| `mw4showgoal` | integer | nothing | no |
| `mw4hidegoal` | integer | nothing | no |
| `mw4difficulty` | none | integer | no |
| `mw4strength` | none | integer | no |
| `mw4findtarget` | integer, real, integer | integer | no |
| `findgroupcontact` | integer, real, integer, integer[], integer, integer, boolean | integer | no |
| `setfieldpoint` | integer, real, real, integer, boolean, char[] | nothing | no |
| `setfieldfocus` | integer, integer | nothing | no |
| `fieldpointvisible` | integer | boolean | no |
| `setgroupmode` | integer, integer | nothing | no |
| `getgroupmode` | integer | integer | no |
| `mapsize` | none | integer | no |
| `getpilotphoto` | integer | integer | no |
| `getcurrenttonnage` | integer | real | no |
| `setunitwounds` | integer, integer | nothing | no |
| `setnewpilot` | integer, char[], char[] | nothing | no |
| `setbismsg` | integer, char[], integer | nothing | no |
| `togglesalavagecraft` | none | nothing | no |
| `setairstrikeenabled` | boolean | nothing | no |
| `setartillerypieceenabled` | boolean | nothing | no |
| `setsensorstrikeenabled` | boolean | nothing | no |
| `setscoutcopterenabled` | boolean | nothing | no |
| `setdroneenabled` | boolean | nothing | no |
| `sethumveeenabled` | boolean | nothing | no |
| `setrescueenabled` | boolean | nothing | no |
| `setstingerenabled` | boolean | nothing | no |
| `setsupplyenabled` | boolean | nothing | no |
| `settransportenabled` | boolean | nothing | no |
| `setdeployerenabled` | boolean | nothing | no |
| `setelementalenabled` | boolean | nothing | no |
| `sethoverenabled` | boolean | nothing | no |
| `setmarinesenabled` | boolean | nothing | no |
| `setspotterenabled` | boolean | nothing | no |
| `toggledeployer` | none | nothing | no |
| `addmovertoinventory` | integer, integer, integer | nothing | no |
| `:removemoverfromplayer` | integer | nothing | no |
| `:autorepairwithinradius` | integer, real | integer | no |
<!-- script-commands:end -->

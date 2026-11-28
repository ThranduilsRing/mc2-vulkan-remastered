# playpath (merge gate stage): the owner's first minutes with the owner's mod set. Cold start -> New Campaign -> Game Rules + MODS panel:
# toggle one add-on, LAUNCH (the game relaunches straight into the campaign cinema; the child resumes this script) -> skip the cinema -> mission selection -> briefing -> mech bay -> purchase screen (buy 2) -> add mech -> pilots -> launch -> play -> 3 alt-tab
# cycles by window message -> quick save / quick load -> close the window. FAILS on MAIN_STALL, a missing EXIT_REASON, a crash bundle, a
# frame over 250 ms after load, a blank screen, an unresponsive window, a game that will not exit. Run with --env MC2_LAUNCHER_ENV_JSON=1 (the game writes options.cfg ActiveMod/ModDeps/StartOnBoot itself at the LAUNCH relaunch).
# Coordinates are 800x600 canvas pixels (window 854x480). Not walked: mech walking orders.
#! timeout 900
#! watch
#! needs mods/mw5_mechs
#! expect \[INPUT_SCRIPT v1\] resume skip_lines=
#! expect \[SAVELOAD\] op=load
#! nonblank rules
#! nonblank mission_select
#! nonblank purchase
#! nonblank bay
#! nonblank pilots
#! nonblank play0
#! nonblank after_focus
#! nonblank after_load
#! nonblank play_end
await \[INPUT_SCRIPT v1\] frame=0 script= 90
wait 150
key SPACE
# The menu is ready when the engine says so (a frame count is wall-time dependent: an unlocked gate install runs ~160 fps).
await \[MENU_READY v1\] 180
wait 60
move 300 300
wait 20
click 401 135
wait 150
click 229 248
wait 30
click 554 435
wait 200
shot {out}/rules.tga
wait 20
# MAGIC BALLISTIC WEAPONS row: a real add-on (the first six rows are cheats, which need no relaunch), shipped in the lean seed, so the
# click and the relaunch do not depend on how many mech/vehicle packs are installed.
click 613 326
wait 30
click 400 509
await \[INPUT_SCRIPT v1\] resume skip_lines= 120
wait 300
key SPACE
wait 400
shot {out}/mission_select.tga
wait 10
click 722 565
wait 300
click 722 565
wait 300
click 665 277
wait 150
shot {out}/purchase.tga
wait 10
key F8
wait 60
key F8
wait 60
click 730 565
wait 150
click 662 111
wait 40
click 433 78
wait 60
shot {out}/bay.tga
wait 10
click 722 565
wait 200
click 198 141
wait 40
click 596 259
wait 40
click 449 88
wait 40
shot {out}/pilots.tga
wait 10
click 722 565
await \[FIRST60 v1\] 150
wait 700
shot {out}/play0.tga
wait 2000
mark fc
await \[INPUT_SCRIPT v1\] frame=\d+ cmd=mark fc 120
focuscycle 3 2
wait 300
shot {out}/after_focus.tga
wait 30
key ESCAPE
wait 90
click 700 154
wait 30
key ESCAPE
await \[SAVELOAD\] op=save 30
wait 90
key ESCAPE
wait 90
click 700 180
wait 30
key ESCAPE
await \[SAVELOAD\] op=load 30
wait 600
shot {out}/after_load.tga
wait 1500
shot {out}/play_end.tga
wait 30
mark done

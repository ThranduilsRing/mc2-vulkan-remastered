# quickload_cursor: GitHub #53 "mouse cursor for Capture is broken after loading a quicksave". Mission 2 (it has capturable buildings; mission 1 has none)
# is reached through the soak harness env (logistics launched without clicks, the auto-win pushed out of reach). The one auto-bought mech is selected,
# ESC -> QUICK SAVE, ESC -> QUICK LOAD (the same menu clicks as load_game.pp), then the camera goes to the Steiner resource building (the first
# capture objective, 4160 960) and the mouse hovers it. The hover happens only after the load, so the capture line below can only come from the
# reloaded mission: groundMech=true blocked=false is MC2_CURSOR_LOG's per-selected-mech verdict input and cursor state 35 is mState_CAPTURE
# (36 is XCapture). The XCapture side (a selected mech that cannot capture) has no scripted fixture: this harness buys one mech; it is covered by
# tests/unit/test_cursor_selection_policy.cpp.
#! timeout 420
#! env MC2_BOOT_TO_BAY=campaign
#! env MC2_BOOT_TO_MISSION=mc2_02
#! env MC2_MENU_CANARY_SKIP_INTRO=1
#! env MC2_SOAK_AUTOWIN=1
#! env MC2_SOAK_WIN_AFTER_SEC=99999
#! env MC2_SOAK_AUTO_PURCHASE=1
#! env MC2_PURCHASE_ALL=1
#! env MC2_CURSOR_LOG=1
#! env MC2_UI_COMMAND_FILE={out}/ui.cmd
#! expect \[FIRST60 v1\]
#! expect \[SAVELOAD\] op=save file=\S*savegame
#! expect \[SAVELOAD\] op=load_slotMission file=\S*savegame
#! expect cursor-log: quickload: selection preserved
#! expect cursor-log: capture candidate groundMech=true blocked=false
#! expect cursor-log: set state \d+ -> 35
#! forbid cursor-log: set state \d+ -> 36
#! nonblank after_load
await \[FIRST60 v1\] 300
wait 400
uicmd select all
wait 10
uicmd camera 4160 960
wait 30
move 120 100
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
uicmd status
wait 10
uicmd camera 4160 960
wait 60
move 440 340
wait 40
shot {out}/after_load.tga
wait 30
mark done

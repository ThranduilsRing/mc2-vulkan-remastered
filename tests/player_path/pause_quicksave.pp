# pause_quicksave: the pause menu's QUICK SAVE is written while the game stays paused (it used to wait for the resume). Mission 2 through the soak
# harness env as in quickload_cursor.pp; ESC -> QUICK SAVE, and the save line must come with no second ESC. The save then loads back (clicks as in quickload_cursor.pp), so a failed save cannot pass.
#! timeout 300
#! env MC2_BOOT_TO_BAY=campaign
#! env MC2_BOOT_TO_MISSION=mc2_02
#! env MC2_MENU_CANARY_SKIP_INTRO=1
#! env MC2_SOAK_AUTOWIN=1
#! env MC2_SOAK_WIN_AFTER_SEC=99999
#! env MC2_SOAK_AUTO_PURCHASE=1
#! env MC2_PURCHASE_ALL=1
#! expect \[FIRST60 v1\]
#! expect \[SAVELOAD\] op=save file=\S*savegame
#! expect \[SAVELOAD\] op=load_slotMission file=\S*savegame
#! expect \[SAVELOAD\] op=save_done file=\S*savegame
#! forbid op=save_ABORT_diskspace
#! forbid save: (?:couldn't open|writer threw|writing .* failed|couldn't restore)
await \[FIRST60 v1\] 300
wait 400
key ESCAPE
wait 90
click 700 154
await \[SAVELOAD\] op=save_done 30
wait 30
key ESCAPE
wait 90
key ESCAPE
wait 90
click 700 180
wait 30
click 498 396
await \[SAVELOAD\] op=load 30
wait 300
mark done

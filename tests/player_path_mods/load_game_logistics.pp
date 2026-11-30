# load_game_logistics: new campaign to mission 1, ESC -> QUICK SAVE -> ESC (the save runs at the next sim tick, so the menu must close) -> ESC -> QUICK LOAD -> ESC, run ~1500 frames after the reload.
# (The main-menu Load Game dialog needs a campaign .fit fixture; the in-mission quick save/load round-trip is used instead.)
#! timeout 420
#! expect (?i)\[VIDEO\] init: opened \S*v1a
#! expect \[FIRST60 v1\]
#! expect \[SAVELOAD\] op=save file=\S*savegame
#! expect \[SAVELOAD\] op=load_slotMission file=\S*savegame
#! needs mods/mw5_mechs
#! forbid smoke mode active
await \[INPUT_SCRIPT v1\] frame=0 script= 60
wait 150
key SPACE
wait 1400
move 300 300
wait 20
click 401 135
wait 150
click 229 248
wait 30
click 554 435
wait 150
key Return
await (?i)\[VIDEO\] init: opened \S*cinema1 120
wait 300
key SPACE
# Mission 1 opens logistics with the packs installed: the same walk as new_campaign.pp.
wait 400
click 722 565
wait 300
click 722 565
wait 300
click 665 479
wait 150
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
click 722 565
wait 200
click 198 141
wait 40
click 596 259
wait 40
click 449 88
wait 40
click 722 565
await \[FIRST60 v1\] 150
await \[VIDEO v1\] event=play_requested name=V1A 120
wait 700
key ESCAPE
wait 90
click 700 154
wait 30
key ESCAPE
await \[SAVELOAD\] op=save 30
wait 90
shot {out}/before_load.tga
key ESCAPE
wait 90
click 700 180
wait 30
key ESCAPE
await \[SAVELOAD\] op=load 30
wait 600
shot {out}/after_load.tga
wait 1500
mark done

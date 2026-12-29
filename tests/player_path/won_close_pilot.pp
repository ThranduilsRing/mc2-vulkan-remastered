# won_close_pilot: new campaign (empty user folder), mission 1 won by the test command (end_mission win), closed with the window X on the first result page (pilot review; mission 1 has no salvage page). 1699 start 1 of 2: won_close_pilot_load.pp starts again in the same folder.
#! timeout 600
#! watch
#! env MC2_UI_COMMAND_FILE={out}/ui.cmd
#! env MC2_USER_DIR={out}/user
#! expect \[FIRST60 v1\]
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
await \[FIRST60 v1\] 120
wait 900
uicmd end_mission win
wait 1000
shot {out}/p1.tga
wait 1000
shot {out}/p2.tga
mark done

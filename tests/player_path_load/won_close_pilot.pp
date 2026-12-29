# won_close_pilot_load (start 2 of 2 of won_close_pilot.pp, same folder): main menu -> LOAD GAME -> the after-mission save of mission 1 -> LOAD; the next mission's screen shows mission 1 done.
#! timeout 300
#! watch
#! env MC2_USER_DIR={out}/user
wait 150
key SPACE
wait 1400
move 300 300
wait 20
click 401 176
wait 150
shot {out}/list.tga
click 554 435
wait 900
shot {out}/loaded.tga
wait 300
shot {out}/loaded2.tga
mark done

# New Campaign -> Game Rules: clicking a MODS row must not change AI BEHAVIOUR or open the AI DIFFICULTY list
#! timeout 400
#! watch
#! expect \[MENU_READY v1\]
#! nonblank rules_before
#! nonblank rules_after
wait 150
key SPACE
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
# VANILLA ONLY off, then ADVANCED: the full list
click 400 145
wait 30
click 365 565
wait 60
shot {out}/rules_before.tga
wait 20
click 613 324
wait 60
shot {out}/rules_after.tga
wait 30
mark done

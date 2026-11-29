# mods_save: MCO campaign to the mech bay, MAIN MENU -> SAVE GAME (a campaign .fit save made in a mod layer set; mods_load.pp loads it from a fresh stock session).
#! timeout 400
#! needs mods/MechCommanderOmnitech
#! expect \[SCREENSHOT v1\] wrote \S*save_done\.tga
#! forbid \[CRASHBUNDLE\]
#! forbid smoke mode active
await \[INPUT_SCRIPT v1\] frame=0 script= 60
wait 150
key SPACE
wait 1400
move 300 300
wait 20
click 401 135
wait 150
click 229 283
wait 30
click 554 435
wait 200
key Return
wait 600
click 722 565
wait 300
click 722 565
wait 300
click 665 479
wait 150
shot {out}/01_purchase_mco.tga
key F8
wait 60
shot {out}/02_bought_mco.tga
click 730 565
wait 150
click 662 111
wait 150
click 698 26
wait 200
shot {out}/save_menu.tga
click 401 221
wait 150
text mco
shot {out}/save_dialog.tga
wait 20
click 553 436
wait 150
shot {out}/save_done.tga
mark done

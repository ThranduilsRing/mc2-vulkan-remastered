# mods_load: a save made in the MCO campaign (mods_save.pp; fixtures/mco.fit, made by mods_save, copied in by the setup line), loaded from a fresh stock session:
# main menu -> LOAD GAME -> the save -> LOAD -> mech bay -> deploy the saved mech -> mission 1 -> [FIRST60 v1].
#! timeout 500
#! needs mods/MechCommanderOmnitech
#! expect \[FIRST60 v1\]
#! forbid \[CRASHBUNDLE\]
setup save mco.fit mco
await \[INPUT_SCRIPT v1\] frame=0 script= 60
wait 150
key SPACE
wait 1400
move 300 300
wait 20
click 401 179
wait 150
shot {out}/01_load_list.tga
click 229 248
wait 30
click 554 435
wait 600
shot {out}/02_loaded.tga
click 722 565
wait 300
click 722 565
wait 300
shot {out}/02b_bay.tga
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
await \[FIRST60 v1\] 200
wait 30
shot {out}/03_mission.tga
mark done

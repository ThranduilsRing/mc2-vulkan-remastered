# mods_switch: New Campaign -> the Omnitech family header -> its "Exodus" row (the raw folder's import, exodus-dca4afc8::campaign) -> Rules ACCEPT
# -> logistics (buy a mech) -> FIRST60 -> ESC to main menu -> stock row -> FIRST60.
# Needs mods/MechCommanderOmnitech + mods/mco-compat in the install (copied from E:/mc2-ref/campaign-mods; its import appears beside it).
# Canvas pixels as in new_campaign.pp, for merge_gate.py's CANDIDATE_MODS fixtures (no extra campaign packs):
# Carver V 249, Training 266, + MechCommander Omnitech 283; open: Exodus 300, MechWarrior 2 Mercenaries 317.
#! timeout 600
#! needs mods/MechCommanderOmnitech
#! needs mods/exodus-dca4afc8
#! expect \[FIRST60 v1\]
#! expect \[mod\].*active 'exodus-dca4afc8'
#! expect \[LOGISTICS_START v1\] campaign=campaign mission=a_0_1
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
click 229 300
wait 30
shot {out}/00_picker_mco.tga
click 554 435
wait 200
key Return
await \[LOGISTICS_START v1\] campaign=campaign mission=a_0_1 150
wait 600
click 722 565
wait 300
click 722 565
wait 300
click 684 270
wait 150
shot {out}/01_purchase_mco.tga
key F8
wait 60
shot {out}/02_bought_mco.tga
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
wait 30
shot {out}/03_mission_mco.tga
wait 60
key Escape
wait 60
shot {out}/04_esc.tga
click 689 234
wait 90
shot {out}/05_after_abort.tga
click 498 395
wait 600
click 698 26
wait 300
shot {out}/05_main_menu.tga
click 401 135
wait 150
click 229 248
wait 30
shot {out}/06_picker_stock.tga
click 554 435
wait 200
key Return
await (?i)\[VIDEO\] init: opened \S*cinema1 120
wait 300
key SPACE
wait 400
click 722 565
wait 300
click 722 565
wait 300
click 684 270
wait 150
shot {out}/07_purchase_stock.tga
key F8
wait 60
shot {out}/08_bought_stock.tga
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
# [FIRST60 v1] prints once per process (gos_smoke.cpp samplePerf statics), so the second mission of the session is witnessed by its own mission_ready.
await \[MISSION\] t=\s*[\d.]+s\s+phase=mission_ready 150
wait 150
shot {out}/09_mission_stock.tga
mark done

# mechlab_omni_rules: a Mad Cat in the CLASSIC lab loses and regains an armor plate (the original rule), then the EXPERIMENTAL (hardpoint) lab refuses
# both with "OmniMech armor is fixed and cannot be changed." and keeps the armor the classic lab left.
# The lab remembers its layout in options.cfg: the script first puts it on CLASSIC (the confirm click lands on empty ground when no dialog asks) and leaves it there.
#! env MC2_BOOT_TO_BAY=campaign
#! env MC2_MENU_CANARY_SKIP_INTRO=1
#! env MC2_SOAK_AUTOWIN=1
#! env MC2_SOAK_WIN_AFTER_SEC=2
#! env MC2_SOAK_STOP_AT_BAY=1
#! env MC2_SOAK_AUTO_PURCHASE=1
#! env MC2_BOOT_TO_MECHLAB=1
#! env MC2_PURCHASE_ALL=1
#! env MC2_MOD_DEPS=
#! env MECH_PREVIEW_CHASSIS=mad cat
#! env MC2_WIDTH=1200
#! env MC2_HEIGHT=900
#! env MC2_WINDOWED=1
#! timeout 300
#! expect (?s)mechlab: part removed id=25 name=Armor ok=true.*mechlab: part added id=25 name=Armor result=0.*mechlab: part removed id=25 name=Armor ok=true.*mechlab: refused: OmniMech armor is fixed and cannot be changed\.
#! forbid mechlab: part (?:added .* result=[1-9]\d*|removed .* ok=false)
#! forbid \[CRASHBUNDLE\]
await \[SOAK.*auto-purchase mech 100
wait 500
click 229 69
wait 60
click 499 393
wait 150
shot {out}/a_classic.tga
wait 10
click 445 366
wait 40
click 459 109
wait 60
click 769 133
wait 90
click 769 480
wait 15
click 769 480
wait 15
click 769 480
wait 15
click 769 480
wait 15
click 769 480
wait 15
click 769 480
wait 15
click 769 480
wait 15
click 769 480
wait 15
click 769 480
wait 15
click 769 480
wait 15
wait 40
click 667 467
wait 40
click 393 109
wait 60
shot {out}/b_plate_readded.tga
wait 10
click 445 366
wait 40
click 459 109
wait 60
shot {out}/c_plate_removed.tga
wait 10
click 155 69
wait 120
click 499 380
wait 150
shot {out}/d_hardpoint_lab.tga
wait 10
click 408 319
wait 40
click 297 106
wait 60
shot {out}/e_remove_refused.tga
wait 10
click 356 189
wait 60
shot {out}/f_stepper_refused.tga
wait 10
click 651 477
wait 40
click 227 106
wait 60
shot {out}/g_add_refused.tga
wait 10
click 229 69
wait 120
click 499 380
wait 150
mark done

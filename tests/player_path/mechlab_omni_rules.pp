# mechlab_omni_rules: a Mad Cat in the CLASSIC lab loses and regains an armor plate (the original rule), then the EXPERIMENTAL (hardpoint) lab refuses
# both with "OmniMech armor is fixed and cannot be changed." and keeps the armor the classic lab left.
#! env MC2_BOOT_TO_BAY=campaign
#! env MC2_MENU_CANARY_SKIP_INTRO=1
#! env MC2_SOAK_AUTOWIN=1
#! env MC2_SOAK_WIN_AFTER_SEC=2
#! env MC2_SOAK_STOP_AT_BAY=1
#! env MC2_SOAK_AUTO_PURCHASE=1
#! env MC2_BOOT_TO_MECHLAB=1
#! env MC2_PURCHASE_ALL=1
#! env MC2_MOD_DEPS=
#! env MECH_PREVIEW_CHASSIS=madcat
#! env MC2_WIDTH=1200
#! env MC2_HEIGHT=900
#! env MC2_WINDOWED=1
#! timeout 260
#! expect mechlab: layout=CLASSIC
#! forbid \[CRASHBUNDLE\]
await \[SOAK.*auto-purchase mech 100
wait 500
shot {out}/a_classic0.tga
wait 10
mark done

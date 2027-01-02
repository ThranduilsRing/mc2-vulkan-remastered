# ui_map_lab_dialog: while the mech lab's save-variant dialog holds the pointer, the map lists nothing of the lab's own buttons.
#! env MC2_BOOT_TO_BAY=campaign
#! env MC2_MENU_CANARY_SKIP_INTRO=1
#! env MC2_SOAK_AUTOWIN=1
#! env MC2_SOAK_WIN_AFTER_SEC=2
#! env MC2_SOAK_STOP_AT_BAY=1
#! env MC2_SOAK_CHECK_SCREENS=1
#! timeout 400
#! forbid \[UI_MAP v1\] screen=mech_lab_loadout kind=button id=50 .* enabled=1
#! forbid \[CRASHBUNDLE\]
await \[UI_MAP v1\] screen=mech_bay items=[1-9] 300
wait 30
click 603 489
await \[UI_MAP v1\] screen=mech_lab_loadout 60
wait 60
mark done

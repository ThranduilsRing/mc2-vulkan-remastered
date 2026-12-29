# quit_dialog_pane_abort: the pause menu's confirm question (LogisticsOKDialog) keeps its dark message pane. Signed legacyColor -16711680 in mcl_dialog.fit must parse (parseUInt); the picture shows it.
#! timeout 420
#! env MC2_BOOT_TO_BAY=campaign
#! env MC2_BOOT_TO_MISSION=mc2_01
#! env MC2_MENU_CANARY_SKIP_INTRO=1
#! env MC2_SOAK_AUTOWIN=1
#! env MC2_SOAK_WIN_AFTER_SEC=99999
#! env MC2_SOAK_AUTO_PURCHASE=1
#! env MC2_BOOT_PAUSED=1
#! env MC2_BOOT_PAUSED_CONFIRM=abort
#! expect \[FIRST60 v1\]
#! nonblank dialog
await \[FIRST60 v1\] 300
wait 400
shot {out}/dialog.tga
mark done

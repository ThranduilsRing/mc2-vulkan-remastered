# The original campaign's shop sells the mechs of its purchase file (12-25: built-in sensors counted as parts and emptied it).
#! env MC2_BOOT_TO_BAY=campaign
#! env MC2_BOOT_TO_MECHLAB=1
#! env MC2_MENU_CANARY_SKIP_INTRO=1
#! env MC2_SOAK_AUTOWIN=1
#! env MC2_SOAK_WIN_AFTER_SEC=2
#! env MC2_SOAK_STOP_AT_BAY=1
#! env MC2_SOAK_AUTO_PURCHASE=1
#! timeout 90
#! expect \[PURCHASE_LIST\] listed=[1-9]
#! forbid \[PURCHASE_LIST\] listed=0
wait 1200
mark done

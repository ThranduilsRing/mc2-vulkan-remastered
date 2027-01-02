# ui_map_bay: the mech bay prints where its buttons are, and a click on the printed centre of BUY/SELL MECHS (id=54, 687 271) opens the purchase
# screen, which prints its own block. Boot path as shop_first_missions: campaign bay after a won first mission, no purchase by code.
#! env MC2_BOOT_TO_BAY=campaign
#! env MC2_MENU_CANARY_SKIP_INTRO=1
#! env MC2_SOAK_AUTOWIN=1
#! env MC2_SOAK_WIN_AFTER_SEC=2
#! env MC2_SOAK_STOP_AT_BAY=1
#! timeout 400
#! expect \[UI_MAP v1\] screen=mech_bay kind=button id=54 x=687 y=271 .* text=BUY/SELL_'MECHS
#! expect \[UI_MAP v1\] screen=mech_purchase items=[1-9]
#! forbid \[CRASHBUNDLE\]
await \[UI_MAP v1\] screen=mech_bay items=[1-9] 300
wait 30
click 687 271
await \[UI_MAP v1\] screen=mech_purchase items= 30
wait 60
mark done

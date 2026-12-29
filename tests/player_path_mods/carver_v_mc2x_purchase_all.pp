# 1702: a Carver V community campaign starts with its author's money and shop in the running game (order 1563 table). Needs the mod installed
# (deploy_payload --extra-mods). Empty user folder per start. Run with --scenario-dir tests/player_path_mods.
#! env MC2_ACTIVE_MOD=carver-v-mc2x-edition-352ace55
#! env MC2_MOD_DEPS=compat-core,mc2x-compat
#! env MC2_BOOT_TO_BAY=main_campaign
#! env MC2_MENU_CANARY_SKIP_INTRO=1
#! env MC2_SOAK_AUTOWIN=1
#! env MC2_SOAK_WIN_AFTER_SEC=2
#! env MC2_SOAK_STOP_AT_BAY=1
#! env MC2_PURCHASE_ALL=1
#! env MC2_USER_DIR={out}/user
#! timeout 420
#! expect \[LOGISTICS_START v1\] campaign=.+ mission=\S+ cbills=1000000 
#! expect \[PURCHASE_LIST\] listed=
await \[SOAK\] parked screen=2,1 400
wait 150
shot {out}/01_bay.tga
click 684 269
wait 200
click 602 101
wait 200
shot {out}/02_shop.tga
wait 60
mark done

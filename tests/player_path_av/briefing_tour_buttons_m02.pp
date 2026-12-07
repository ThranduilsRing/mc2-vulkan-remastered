# briefing_tour_buttons_m02 (briefing-av-2): STOP halts the Mission Briefing objective tour, PAUSE resumes it where it
# stopped, PAUSE again halts it and PAUSE once more resumes it (mc2_02, booted straight to its briefing).
# Coordinates are 800x600 canvas pixels (mcl_mn pause button rect 330,419, 32x32; stop button rect 330,468, 32x32).
# Waits are frames (60 a second on the box), so every await that follows a wait allows for it.
# env: MC2_BOOT_TO_BAY=campaign MC2_BOOT_TO_MISSION=mc2_02 MC2_BOOT_TO_SCREEN=briefing MC2_MENU_CANARY_SKIP_INTRO=1 MC2_DIAG_TAGS=BRIEFING,LOGISTICS
#! timeout 420
#! expect (?s)cmd=click 346 484(?:(?!tour item=).)*cmd=click 346 435.*?\[BRIEFING\] tour item=
#! expect (?s)cmd=click 346 435.*?\[BRIEFING\] tour item=.*?cmd=click 346 435(?:(?!tour item=).)*cmd=click 346 435.*?\[BRIEFING\] tour item=
#! nonblank stopped
#! nonblank stopped_held
#! nonblank resumed
await (?i)\[BRIEFING\] tour item= 90
await (?i)\[BRIEFING\] tour item= 90
wait 30
click 346 484
wait 30
shot {out}/stopped.tga
wait 600
shot {out}/stopped_held.tga
click 346 435
await (?i)\[BRIEFING\] tour item=\d 120
wait 30
shot {out}/resumed.tga
click 346 435
wait 600
click 346 435
await (?i)\[BRIEFING\] tour item= 120
mark done

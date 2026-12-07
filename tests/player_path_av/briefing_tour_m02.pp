# briefing_tour_m02 (briefing-av-2): the Mission Briefing screen's 3D objective tour (the Vidcom preview) of the second
# mission (mc2_02) runs by itself, a click halts it, and PLAY starts it again at the first objective, after which it keeps
# going. The second half of the second expect proves the halt: no tour step is logged between the two clicks.
# Coordinates are 800x600 canvas pixels (mcl_mn play button rect 330,370, 32x32; the click that halts the tour lands on
# the mission map, 107,93, 256x256). Waits are frames (60 a second on the box), so every await that follows a wait
# allows for it.
# env: MC2_BOOT_TO_BAY=campaign MC2_BOOT_TO_MISSION=mc2_02 MC2_BOOT_TO_SCREEN=briefing MC2_MENU_CANARY_SKIP_INTRO=1 MC2_DIAG_TAGS=BRIEFING,LOGISTICS
# (the boot names the mission: no front-end log line carries it on this screen, so result.json's env and the capture are the record)
#! timeout 420
#! expect (?s)\[BRIEFING\] tour item=(\d+) objective=(-?\d+).*?cmd=click 150 130(?:(?!tour item=).)*cmd=click 346 386.*?\[BRIEFING\] tour item=\1 objective=\2
#! expect (?s)cmd=click 346 386.*?\[BRIEFING\] tour item=(\d+) objective=-?\d+.*?\[BRIEFING\] tour item=(?!\1\b)\d+ objective=
#! nonblank tour
#! nonblank skipped_a
#! nonblank skipped_b
#! nonblank play_a
#! nonblank play_b
await (?i)\[BRIEFING\] tour item= 90
await (?i)\[BRIEFING\] tour item= 90
wait 30
shot {out}/tour.tga
click 150 130
wait 30
shot {out}/skipped_a.tga
wait 600
shot {out}/skipped_b.tga
click 346 386
await (?i)\[BRIEFING\] tour item= 120
wait 30
shot {out}/play_a.tga
await (?i)\[BRIEFING\] tour item= 60
wait 30
shot {out}/play_b.tga
mark done

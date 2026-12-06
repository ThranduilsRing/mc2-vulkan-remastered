# briefing_vidcom_m02 (briefing-av-1 item 1): the vidcom on the second mission's mission-select screen (op1_2, NODE_02, with its
# audio track). Autoplay, STOP (skip), PLAY: the movie must restart from frame 0 with sound, twice over. Stock has no operation movie
# for this group, so nothing else holds the mixer's video PCM stream here.
# Coordinates are 800x600 canvas pixels (mission_selection play/pause/stop button rects 381,232 / 381,274 / 381,316, 32x32).
# env: MC2_BOOT_TO_BAY=campaign MC2_BOOT_TO_MISSION=mc2_02 MC2_BOOT_TO_SCREEN=campaign_missions MC2_MENU_CANARY_SKIP_INTRO=1
#! timeout 420
#! expect (?i)\[VIDEO\] init: opened \S*node_02
#! expect (?i)\[VIDEO\] first_frame_presented path=\S*node_02
#! expect (?i)\[VIDEO\] audio samples submitted: path=\S*node_02
#! expect (?i)\[VIDEO\] stop path=\S*node_02
#! expect (?i)\[VIDEO\] restart path=\S*node_02
#! expect (?i)\[AUDIO_START\] \S+ path=\S*node_02 \S+ caller=video_restart
#! forbid (?i)audio stalled
#! nonblank autoplay_a
#! nonblank replay_a
#! nonblank replay2_a
#! differ autoplay_a autoplay_b 0.02
#! differ stopped replay_a 0.02
#! differ replay_a replay_b 0.02
#! differ replay2_a replay2_b 0.02
await (?i)\[VIDEO\] first_frame_presented path=\S*node_02 180
wait 90
shot {out}/autoplay_a.tga
wait 180
shot {out}/autoplay_b.tga
click 397 332
await (?i)\[VIDEO\] stop path=\S*node_02 60
wait 90
shot {out}/stopped.tga
click 397 248
await (?i)\[VIDEO\] restart path=\S*node_02 60
await (?i)\[VIDEO\] audio samples submitted: path=\S*node_02 60
await (?i)\[VIDEO\] first_frame_decoded path=\S*node_02 60
wait 60
shot {out}/replay_a.tga
wait 180
shot {out}/replay_b.tga
click 397 332
await (?i)\[VIDEO\] stop path=\S*node_02 60
wait 60
click 397 248
await (?i)\[VIDEO\] restart path=\S*node_02 60
await (?i)\[VIDEO\] audio samples submitted: path=\S*node_02 60
await (?i)\[VIDEO\] first_frame_decoded path=\S*node_02 60
wait 60
shot {out}/replay2_a.tga
wait 180
shot {out}/replay2_b.tga
mark done

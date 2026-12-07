# briefing_vidcom_m10 (briefing-av-1 item 1, a second mission): the vidcom on op2_1's mission-select screen (NODE_10, with its
# audio track), handed over stopped as in briefing_vidcom_m02. PLAY must start it from frame 0 with sound, STOP must stop it, PLAY
# must start it again. The boot path never hands out the group's pre-video, so CINEMA2 (the "Day 35" cutscene) is not played here.
# Coordinates are 800x600 canvas pixels (mission_selection play/stop button rects 381,232 / 381,316, 32x32).
# env: MC2_BOOT_TO_BAY=campaign MC2_BOOT_TO_MISSION=mc2_10 MC2_BOOT_TO_SCREEN=campaign_missions MC2_MENU_CANARY_SKIP_INTRO=1
#! timeout 420
#! expect (?i)\[VIDEO\] init: opened \S*node_10
#! expect (?i)\[VIDEO\] restart path=\S*node_10
#! expect (?i)\[VIDEO\] audio samples submitted: path=\S*node_10
#! expect (?i)\[VIDEO\] first_frame_decoded path=\S*node_10
#! expect (?i)\[VIDEO\] stop path=\S*node_10
#! expect (?i)\[AUDIO_START\] \S+ path=\S*node_10 \S+ caller=video_restart
#! forbid (?i)audio stalled
#! nonblank play_a
#! nonblank stopped
#! nonblank replay_a
#! differ play_a play_b 0.02
#! differ stopped replay_a 0.02
#! differ replay_a replay_b 0.02
wait 300
shot {out}/before.tga
click 397 248
await (?i)\[VIDEO\] restart path=\S*node_10 60
await (?i)\[VIDEO\] audio samples submitted: path=\S*node_10 60
await (?i)\[VIDEO\] first_frame_decoded path=\S*node_10 60
wait 60
shot {out}/play_a.tga
wait 180
shot {out}/play_b.tga
click 397 332
await (?i)\[VIDEO\] stop path=\S*node_10 60
wait 90
shot {out}/stopped.tga
click 397 248
await (?i)\[VIDEO\] restart path=\S*node_10 60
await (?i)\[VIDEO\] audio samples submitted: path=\S*node_10 60
await (?i)\[VIDEO\] first_frame_decoded path=\S*node_10 60
wait 60
shot {out}/replay_a.tga
wait 180
shot {out}/replay_b.tga
mark done

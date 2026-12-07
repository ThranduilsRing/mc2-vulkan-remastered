# briefing_vidcom_m02 (briefing-av-1 item 1): the vidcom on the second mission's mission-select screen (op1_2, NODE_02, with its
# audio track). The boot hands the screen over with its video already shown, so the vidcom is stopped: the state a player is in after
# skipping it earlier. PLAY must start it from frame 0 with sound; STOP must stop it; PLAY must start it again.
# Coordinates are 800x600 canvas pixels (mission_selection play/stop button rects 381,232 / 381,316, 32x32).
# env: MC2_BOOT_TO_BAY=campaign MC2_BOOT_TO_MISSION=mc2_02 MC2_BOOT_TO_SCREEN=campaign_missions MC2_MENU_CANARY_SKIP_INTRO=1
#! timeout 420
#! expect (?i)\[VIDEO\] init: opened \S*node_02
#! expect (?i)\[VIDEO\] restart path=\S*node_02
#! expect (?i)\[VIDEO\] audio samples submitted: path=\S*node_02
#! expect (?i)\[VIDEO\] first_frame_decoded path=\S*node_02
#! expect (?i)\[VIDEO\] stop path=\S*node_02
#! expect (?i)\[AUDIO_START\] \S+ path=\S*node_02 \S+ caller=video_restart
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
await (?i)\[VIDEO\] restart path=\S*node_02 60
await (?i)\[VIDEO\] audio samples submitted: path=\S*node_02 60
await (?i)\[VIDEO\] first_frame_decoded path=\S*node_02 60
wait 60
shot {out}/play_a.tga
wait 180
shot {out}/play_b.tga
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
mark done

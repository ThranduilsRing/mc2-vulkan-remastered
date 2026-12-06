# briefing_cinema_m10 (briefing-av-1 item 2 + item 1): boot to op2_1 (mc2_10). The mission-select screen is begun first (vidcom NODE_10
# opens with audio and holds the mixer's one video PCM stream), then the operation movie CINEMA2 (the player's silent "Day 35" cutscene)
# plays over it. CINEMA2 must get sound; after it is skipped the vidcom takes the stream back, and its own Play must restart it after a
# skip. Audio device: the SDL dummy driver (the box has no speakers: the log lines are the evidence).
# Coordinates are 800x600 canvas pixels (mission_selection play/stop button rects 381,232 / 381,316, 32x32).
# env: MC2_BOOT_TO_BAY=campaign MC2_BOOT_TO_MISSION=mc2_10 MC2_BOOT_TO_SCREEN=campaign_missions MC2_MENU_CANARY_SKIP_INTRO=1
#! timeout 480
#! expect (?i)\[VIDEO\] init: opened \S*node_10
#! expect (?i)\[VIDEO\] init: opened \S*cinema2
#! expect (?i)\[VIDEO\] audio stream taken from a movie that presented=0
#! expect (?i)\[AUDIO_START\] \S+ path=\S*cinema2
#! expect (?i)\[VIDEO\] audio samples submitted: path=\S*cinema2
#! expect (?i)\[VIDEO\] audio stream reclaimed path=\S*node_10
#! expect (?i)\[VIDEO\] audio samples submitted: path=\S*node_10
#! expect (?i)\[VIDEO\] stop path=\S*node_10
#! expect (?i)\[VIDEO\] restart path=\S*node_10
#! expect (?i)\[AUDIO_START\] \S+ path=\S*node_10 \S+ caller=video_restart
#! forbid (?i)audio stalled
#! nonblank cinema
#! nonblank vidcom
#! nonblank vidcom_replay
#! differ vidcom_a vidcom_b 0.02
#! differ vidcom_stop vidcom_replay 0.02
#! differ vidcom_replay vidcom_replay_b 0.02
await (?i)\[VIDEO\] audio samples submitted: path=\S*cinema2 180
wait 300
shot {out}/cinema.tga
key SPACE
await (?i)\[VIDEO\] audio stream reclaimed path=\S*node_10 120
await (?i)\[VIDEO\] audio samples submitted: path=\S*node_10 60
await (?i)\[VIDEO\] first_frame_presented path=\S*node_10 60
wait 90
shot {out}/vidcom_a.tga
wait 180
shot {out}/vidcom_b.tga
click 397 332
await (?i)\[VIDEO\] stop path=\S*node_10 60
wait 90
shot {out}/vidcom_stop.tga
click 397 248
await (?i)\[VIDEO\] restart path=\S*node_10 60
await (?i)\[VIDEO\] audio samples submitted: path=\S*node_10 60
await (?i)\[VIDEO\] first_frame_decoded path=\S*node_10 60
wait 60
shot {out}/vidcom_replay.tga
wait 180
shot {out}/vidcom_replay_b.tga
mark done

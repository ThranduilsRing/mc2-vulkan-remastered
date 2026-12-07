# briefing_cinema_m10 (briefing-av-1 item 2): the "Day 35" sequence. Boot to op2_1 (mc2_10): the mission-select screen is begun first
# (its vidcom NODE_10 opens with audio and holds the mixer's one video PCM stream), then the operation's pre-video CINEMA2 is handed
# out (event=pre_video site=campaign_start) and plays over it. CINEMA2 must get sound; once skipped, the vidcom must take the stream
# back. The intro canary stays unset on purpose: with it, a boot-to-bay run skips every full-screen video (reason=boot_to_bay).
# The opening movie (MSFT) is left to play out: a SPACE held across its skip was still down when CINEMA2 opened and skipped that too.
# Audio device: the SDL dummy driver (the box has no speakers: the log lines are the evidence).
# env: MC2_BOOT_TO_BAY=campaign MC2_BOOT_TO_MISSION=mc2_10 MC2_BOOT_TO_SCREEN=campaign_missions   (NO MC2_MENU_CANARY_SKIP_INTRO)
#! timeout 480
#! expect \[VIDEO v1\] event=pre_video site=campaign_start name=cinema2
#! expect (?i)\[VIDEO\] init: opened \S*node_10
#! expect (?i)\[VIDEO\] init: opened \S*cinema2
#! expect (?i)\[VIDEO\] audio stream taken from a movie that presented=0
#! expect (?i)\[AUDIO_START\] \S+ path=\S*cinema2\S* \S+ caller=tryOpenAudio
#! expect (?i)\[VIDEO\] audio samples submitted: path=\S*cinema2
#! expect (?i)\[VIDEO\] audio stream reclaimed path=\S*node_10
#! expect (?i)\[VIDEO\] audio samples submitted: path=\S*node_10
#! forbid \[VIDEO v1\] event=skip name=cinema2
#! forbid (?i)audio stalled
#! nonblank cinema
#! nonblank vidcom
await (?i)\[VIDEO\] audio samples submitted: path=\S*cinema2 240
wait 300
shot {out}/cinema.tga
key SPACE
await (?i)\[VIDEO\] audio stream reclaimed path=\S*node_10 120
await (?i)\[VIDEO\] audio samples submitted: path=\S*node_10 60
wait 120
shot {out}/vidcom.tga
mark done

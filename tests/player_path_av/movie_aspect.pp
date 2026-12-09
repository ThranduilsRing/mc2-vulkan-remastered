# movie_aspect: shots of the 4:3 intro (MSFT) and the 16:9 CINEMA2 at 1920x1080 for the aspect proof (RELEASE-04.1).
# Boot to op2_1 with the opening movie left to play out; the operation pre-video CINEMA2 (320x180) then plays full screen.
# env: MC2_BOOT_TO_BAY=campaign MC2_BOOT_TO_MISSION=mc2_10 MC2_BOOT_TO_SCREEN=campaign_missions   (NO MC2_MENU_CANARY_SKIP_INTRO)
#! timeout 480
#! expect \[VIDEO v1\] event=pre_video site=campaign_start name=cinema2
#! expect (?i)\[VIDEO\] init: opened \S*node_10
#! expect (?i)\[VIDEO\] init: opened \S*cinema2
#! expect (?i)\[VIDEO\] audio samples submitted: path=\S*cinema2
#! forbid \[VIDEO v1\] event=skip name=cinema2
#! nonblank intro
#! nonblank cinema
wait 90
shot {out}/intro.tga
await (?i)\[VIDEO\] audio samples submitted: path=\S*cinema2 240
wait 300
shot {out}/cinema.tga
mark done

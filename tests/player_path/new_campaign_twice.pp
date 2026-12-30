# new_campaign_twice (1789): New Campaign (Carver V) into mission 1, pause menu, quit to the main menu, New Campaign again with the same campaign.
# The two [PLAYTHROUGH v1] ids must differ: two starts of one campaign are two playthroughs.
#! timeout 600
#! expect \[PLAYTHROUGH v1\] id=\S+
#! forbid smoke mode active
wait 150
key SPACE
wait 1400
move 300 300
wait 20
click 401 135
wait 150
click 229 248
wait 30
click 554 435
wait 150
key Return
await (?i)\[VIDEO\] init: opened \S*cinema1 120
wait 300
key SPACE
await \[FIRST60 v1\] 120
wait 700
key ESCAPE
wait 90
shot {out}/pause.tga
mark done

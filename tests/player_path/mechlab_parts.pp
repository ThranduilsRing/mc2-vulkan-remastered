# mechlab_parts: issue 57/58, original campaign, Starslayer in the mech lab: Components tab, sensors/ECM and jump jets out and back in,
# then four more parts after the list is scrolled to the top. Every part added or removed logs one "mechlab: part added|removed" line.
# The env below is the soak harness's way into the lab (no campaign clicks): MC2_BOOT_TO_MECHLAB opens the lab on the first purchased mech.
# Coordinates are canvas pixels at MC2_WIDTH x MC2_HEIGHT below; they were read off captures (E:/mc2-live/proofs/github-1223/run4).
#! env MC2_BOOT_TO_BAY=campaign
#! env MC2_MENU_CANARY_SKIP_INTRO=1
#! env MC2_SOAK_AUTOWIN=1
#! env MC2_SOAK_WIN_AFTER_SEC=2
#! env MC2_SOAK_STOP_AT_BAY=1
#! env MC2_SOAK_AUTO_PURCHASE=1
#! env MC2_BOOT_TO_MECHLAB=1
#! env MC2_PURCHASE_ALL=1
#! env MECH_PREVIEW_CHASSIS=starslayer
#! env MC2_WIDTH=1200
#! env MC2_HEIGHT=900
#! env MC2_WINDOWED=1
#! timeout 260
#! expect (?s)mechlab: part removed id=10 name=Jump Jets ok=true.*mechlab: part added id=10 name=Jump Jets result=0
#! expect mechlab: part added id=43 name=Active Probe result=0
#! expect mechlab: part added id=38 name=MkI ECM Suite result=0
#! forbid mechlab: part (?:added .* result=[1-9]\d*|removed .* ok=false)
#! nonblank i_top
#! forbid \[CRASHBUNDLE\]
#! forbid no match for
await \[SOAK.*auto-purchase mech 100
wait 500
shot {out}/a_lab0.tga
wait 10
click 445 405
wait 60
shot {out}/b_jets_selected.tga
wait 10
click 456 128
wait 60
shot {out}/c_jets_removed.tga
wait 10
click 760 150
wait 90
shot {out}/d_components.tga
wait 10
click 693 223
wait 40
click 393 128
wait 60
shot {out}/e_add1.tga
wait 10
click 693 300
wait 40
click 393 128
wait 60
shot {out}/f_add2.tga
wait 10
click 693 357
wait 40
click 393 128
wait 60
shot {out}/g_add3.tga
wait 10
click 693 455
wait 40
click 393 128
wait 60
shot {out}/h_add4.tga
click 771 168
wait 15
click 771 168
wait 15
click 771 168
wait 15
click 771 168
wait 15
click 771 168
wait 15
click 771 168
wait 15
click 771 168
wait 15
click 771 168
wait 15
click 771 168
wait 15
click 771 168
wait 15
click 771 168
wait 15
click 771 168
wait 15
wait 40
shot {out}/i_top.tga
wait 10
click 693 223
wait 40
click 393 128
wait 60
shot {out}/j_top.tga
wait 10
click 693 300
wait 40
click 393 128
wait 60
shot {out}/k_top.tga
wait 10
click 693 357
wait 40
click 393 128
wait 60
shot {out}/l_top.tga
wait 10
click 693 455
wait 40
click 393 128
wait 60
shot {out}/m_top.tga
wait 10
wait 30
mark done

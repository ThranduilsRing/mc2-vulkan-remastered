#!/bin/bash
# PERF-54 S0 ablation, resume script (UNTESTED as a whole).
# profile_4k on this branch accepts exactly two arms, so each invocation is base + one arm, 1 pair = one short lease.
# 9 arms x 3 rounds x 2 poses = 54 invocations. Retries only on a busy lease; any other failure stops with FAIL.
M=MC2_SHADOW_DEBUG_MODE
for pose in s0_12 s0_25; do
 for r in 1 2 3; do
  for kv in baseB:0 treeRay:5001 propRay:5002 mover:5004 lightPool:5008 ao:5016 detail:5032 combined:5063 fat:5064; do
   arm=${kv%%:*}
   out=G:/mc2-proofs/perf-54-s0/abl/$pose/r$r-$arm
   mkdir -p G:/mc2-proofs/perf-54-s0/abl/$pose
   ok=0
   for i in $(seq 1 1500); do
     py -3 A:/Games/mc2-ops/whose_mc2.py >/dev/null 2>&1
     if [ $? -ne 3 ]; then
       MC2_PROFILE_CAMERA_SET=$pose py -3 -u G:/mc2-tmp/slot04/s0_run.py run --exe G:/mc2-installs/pc-lane-04/mc2.exe --out $out --scenes mc2_10 --gpu xtx --pairs 1 --sha acbb09120b --arm base:$M=0 --arm $arm:$M=${kv##*:} > $out.log 2>&1
       if [ -f $out/mc2_10/pair0/base/frames.jsonl ] && [ -f $out/mc2_10/pair0/$arm/frames.jsonl ]; then ok=1; break; fi
       grep -qE "QuietLeaseBusy|host game lease" $out.log || break
     fi
     py -3 -c "import time; time.sleep(5)"
   done
   [ $ok = 1 ] || { echo "FAIL $pose r$r $arm, see $out.log"; exit 1; }
   echo "$pose r$r $arm done"
  done
 done
done
echo ABL_DONE

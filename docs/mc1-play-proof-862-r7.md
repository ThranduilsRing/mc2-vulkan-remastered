# 862 r7: 43-mission DRIVEN play (game tip 4535ead7a3, claude/mc1-port, NOT FOR MAIN)

Result: DRIVEN WIN 2/43 (mc1_0103, mc1_0501). r6 was 2/43 (0205, 0501), r5 3/43. 0103 is restored; 0205 is NOT: it times out with 1 objective pending (also at b2ccc5d4 and at the tip, same counts 24/4/10), so the 4535ead7a3 moving-part-leg change did not win it. Net vs r6: 0103 +, 0205 -. Undriven and plain runs: NOT RUN this round (the lane spent its time on driven; r5 undriven 0/43 and plain 3/3 stand).
Caveats: the batch runs A,B1..B5 ran at b2ccc5d4 (only the 0205 route-leg commit 4535ead7a3 came after; converter and drive data unchanged), B6 (dm_06..dm_11) at the tip produced no play logs (run_smoke rc=1 for all 6, evidence dir not copied), dm_12 never ran. Final re-run of 0103/0205/0501/0302 at the tip is `play-driven-final.log`. F: is dead, so the final re-run used data reconverted on E: with --no-content-check and a re-fetched polyhaven cache; the verdict lines read ERROR/harness_failed with content_error for 0205 and 0501 (their objective verdicts PASS 1/0/0 and TIMEOUT are the engine's). Not a clean table.
Proof [4535ead7a3, E:/mc2-live/proofs/862-mc1-objective-driver-r7-1221/play-driven-final.log + play-driven-{A,B1..B6}.log, MEASURED]

| stem | engine verdict passed/failed/pending | time s | enemies/reacted/destroyed | cause if not WIN |
|---|---|---|---|---|
| mc1_0103 | PASS 2/0/0 | 32.77 | 18/5/1 | WIN |
| mc1_0501 | PASS 1/0/0 | 170.51 | 22/5/3 | WIN |
| mc1_0101 | TIMEOUT 0/0/4 | 1800 | 17/4/4 | engaged-no-objective |
| mc1_0102 | TIMEOUT 0/0/3 | 1800 | 16/8/1 | no objective done |
| mc1_0104 | TIMEOUT 1/0/2 | 1800 | 24/8/16 | engaged-no-objective |
| mc1_0105 | TIMEOUT 0/0/1 | 1800 | 32/1/0 | no-contact |
| mc1_0106 | TIMEOUT 0/0/1 | 1800 | 28/24/12 | engaged-no-objective |
| mc1_0201 | TIMEOUT 0/0/1 | 1800 | 56/5/12 | engaged-no-objective |
| mc1_0202 | TIMEOUT 0/0/2 | 1800 | 42/2/6 | engaged-no-objective |
| mc1_0203 | TIMEOUT 0/0/1 | 1800 | 53/29/14 | engaged-no-objective |
| mc1_0204 | FAIL 0/1/0 | 900 | 36/24/29 | objective failed |
| mc1_0205 | TIMEOUT 0/0/1 | 1800 | 24/4/10 | engaged-no-objective (route leg 0 never completes) |
| mc1_0206 | FAIL 0/2/0 | 63.07 | 27/5/3 | objective failed |
| mc1_0301 | TIMEOUT 0/0/3 | 1800 | 23/11/0 | engaged-no-objective |
| mc1_0302 | TIMEOUT 0/0/2 | 1800 | 27/3/2 | no objective done |
| mc1_0303 | TIMEOUT 0/0/2 | 1800 | 27/1/1 | no-contact |
| mc1_0304 | FAIL 0/1/2 | 258.73 | 41/23/3 | objective failed |
| mc1_0305 | TIMEOUT 0/0/4 | 1800 | 30/11/0 | engaged-no-objective |
| mc1_0306 | TIMEOUT 1/0/2 | 1800 | 32/16/5 | engaged-no-objective |
| mc1_0401 | TIMEOUT 1/0/1 | 1800 | 47/3/0 | no-contact |
| mc1_0402 | TIMEOUT 0/0/2 | 1800 | 32/22/8 | engaged-no-objective |
| mc1_0403 | TIMEOUT 0/0/3 | 1800 | 41/22/20 | engaged-no-objective |
| mc1_0404 | TIMEOUT 0/0/3 | 1800 | 36/5/0 | no-contact |
| mc1_0405 | TIMEOUT 0/0/1 | 1800 | 18/0/0 | no-contact |
| mc1_0406 | TIMEOUT 0/0/3 | 1800 | 54/7/15 | engaged-no-objective |
| mc1_0502 | FAIL 0/1/0 | 900 | 8/1/0 | objective failed |
| mc1_0503 | TIMEOUT 0/0/3 | 1800 | 50/6/3 | engaged-no-objective |
| mc1_0504 | FAIL 0/1/2 | 1800 | 41/1/3 | objective failed |
| mc1_0505 | FAIL 0/2/0 | 1200 | 55/19/9 | objective failed |
| mc1_0506 | TIMEOUT 0/0/1 | 1800 | 29/16/1 | engaged-no-objective |
| mc1_0507 | TIMEOUT 0/0/4 | 1800 | 41/9/2 | engaged-no-objective |
| mc1dm_01 | TIMEOUT 0/0/3 | 1800 | 38/0/6 | no-contact |
| mc1dm_02 | TIMEOUT 0/0/3 | 1800 | 19/1/1 | no-contact |
| mc1dm_03 | TIMEOUT 0/0/4 | 1800 | 24/9/4 | engaged-no-objective |
| mc1dm_04 | TIMEOUT 0/0/3 | 1800 | 30/5/4 | engaged-no-objective |
| mc1dm_05 | FAIL 0/6/0 | 1500 | 29/7/0 | objective failed |
| mc1dm_06..11 | NOT RUN (no play logs; run_smoke rc=1 at the tip, see play-driven-B6.log) | - | - | harness |
| mc1dm_12 | NOT RUN (never batched) | - | - | - |

Heuristic cause labels (engaged-no-objective = reacted>=5 or destroyed>=3 with pending objectives; no-contact = reacted<=1) are mine from the counts, not traced per mission. Counts: engaged-no-objective ~19, no-contact 7, objective failed 7. Next lane: trace 3 engaged-no-objective missions (0106, 0203, 0403 have the most kills with pending objectives), restore 0205 (route leg 0), rerun dm_06..12.

# 862 r8: 43-mission DRIVEN play (game tip 1f31aa3eb7, claude/mc1-port, NOT FOR MAIN)

Result: DRIVEN WIN 2/43 (mc1_0103, mc1_0501), same as r7 (2/43). 0205 is NOT restored (see below). All 43 rows now present: dm_06..dm_12 have play logs (r7: none). Undriven and plain runs: NOT RUN this round (r5 undriven 0/43 and plain 3/3 stand); LOSS: NOT RUN (no lance-destroyed driver). FORCED never counts.
Proof [1f31aa3eb7, E:/mc2-live/proofs/862-mc1-objective-driver-r8-1221/play-driven-B1.log + play-driven-B2.log + play-driven-B3.log, MEASURED]. Probe runs: play-driven-A.log (0205 one leg, 0103, 0501, 0201 stepped route), dm06/ (dm_06 alone).

Findings
1. dm_06..11 "run_smoke rc=1, no play logs" (r7): not the smoke row. run_smoke rc=1 is content_error/vk_validation_error on every mission (also on wins). The play never started because the whole port-smoke ssh command line (every --play-drive route) overran cmd's limit ("The command line is too long"); dm_07/dm_09/dm_10/dm_11 routes were 60 legs long. Fix: write_drive merges legs of the same objective and kind within 200 units of the previous one (drive.py ROUTE_MERGE) and the 43 stems run in 3 batches (15/15/13). dm_06..12 now play (rows below).
2. Also needed: polyhaven cache default F: -> D: (F: is D: now); the converter would not run without it.
3. 0205: the route is not the cause. One leg (775,9448), two legs, tagged or untagged all end TIMEOUT 24/4/10. The lance arrives at the first car start (y 9431); the cars wait at 775,9648; one car (id 768) leaves its start and drives south along x~789 to the player start (66,663) and is never killed. The r5/r6 win (176.78 s) is a run where that car met the lance on the road at y~9378. The win depends on the car passing the lance, not on a static leg; a fix needs the walker to hunt the live position of the moving part (engine change, not done).
4. 0201 (engaged-no-objective): the lance is pulled to the map centre (z 16-22 basin, pgoal 21.3,-21.3) and never leaves it even for a goal 100 units away (-300,-700); the objective needs the whole player force (including the escortee HunchbackIIC, which never moves, pstep 0/0) within 75 of 4925,-2500. Two blockers, neither fixed: (a) the escortee does not move, (b) the brain's contact chase overrides the route. 0101 and 0203 not traced.

| stem | engine verdict passed/failed/pending | time s | enemies/reacted/destroyed | cause if not WIN (heuristic from counts) |
|---|---|---|---|---|
| mc1_0101 | TIMEOUT 0/0/4 | 1800.02 | 17/5/4  engaged-no-objective |
| mc1_0102 | TIMEOUT 0/0/3 | 1800.02 | 16/8/1  engaged-no-objective |
| mc1_0103 | PASS 2/0/0 | 32.77 | 18/5/1  WIN |
| mc1_0104 | TIMEOUT 1/0/2 | 1800.02 | 24/10/18  engaged-no-objective |
| mc1_0105 | TIMEOUT 0/0/1 | 1800.02 | 32/1/0  no-contact |
| mc1_0106 | TIMEOUT 0/0/1 | 1800.02 | 28/16/6  engaged-no-objective |
| mc1_0201 | TIMEOUT 0/0/1 | 1800.02 | 56/5/12  engaged-no-objective |
| mc1_0202 | TIMEOUT 0/0/2 | 1800.02 | 42/2/6  engaged-no-objective |
| mc1_0203 | TIMEOUT 0/0/1 | 1800.02 | 53/29/14  engaged-no-objective |
| mc1_0204 | FAIL 0/1/0 | 900.00 | 36/24/29  objective failed |
| mc1_0205 | TIMEOUT 0/0/1 | 1800.02 | 24/4/10  moving car outruns the lance (see below) |
| mc1_0206 | FAIL 0/2/0 | 63.07 | 27/5/3  objective failed |
| mc1_0301 | TIMEOUT 0/0/3 | 1800.02 | 23/11/0  engaged-no-objective |
| mc1_0302 | TIMEOUT 0/0/2 | 1800.02 | 27/3/2  no objective done |
| mc1_0303 | TIMEOUT 0/0/2 | 1800.02 | 27/1/1  no-contact |
| mc1_0304 | FAIL 0/1/2 | 258.73 | 41/23/3  objective failed |
| mc1_0305 | TIMEOUT 0/0/4 | 1800.02 | 30/11/0  engaged-no-objective |
| mc1_0306 | TIMEOUT 1/0/2 | 1800.02 | 32/16/5  engaged-no-objective |
| mc1_0401 | TIMEOUT 1/0/1 | 1800.02 | 47/3/0  no objective done |
| mc1_0402 | TIMEOUT 0/0/2 | 1800.02 | 32/22/9  engaged-no-objective |
| mc1_0403 | TIMEOUT 0/0/3 | 1800.02 | 41/22/20  engaged-no-objective |
| mc1_0404 | TIMEOUT 0/0/3 | 1800.02 | 36/5/0  engaged-no-objective |
| mc1_0405 | TIMEOUT 0/0/1 | 1800.02 | 18/0/0  no-contact |
| mc1_0406 | TIMEOUT 0/0/3 | 1800.02 | 54/7/15  engaged-no-objective |
| mc1_0501 | PASS 1/0/0 | 170.51 | 22/5/3  WIN |
| mc1_0502 | FAIL 0/1/0 | 900.00 | 8/1/0  objective failed |
| mc1_0503 | TIMEOUT 0/0/3 | 1800.02 | 50/6/3  engaged-no-objective |
| mc1_0504 | TIMEOUT 0/1/2 | 1800.02 | 41/1/3  no-contact |
| mc1_0505 | FAIL 0/2/0 | 1200.03 | 55/19/8  objective failed |
| mc1_0506 | TIMEOUT 0/0/1 | 1800.02 | 29/16/1  engaged-no-objective |
| mc1_0507 | TIMEOUT 0/0/4 | 1800.02 | 41/9/2  engaged-no-objective |
| mc1dm_01 | TIMEOUT 0/0/3 | 1800.02 | 38/0/6  no-contact |
| mc1dm_02 | TIMEOUT 0/0/3 | 1800.02 | 19/1/1  no-contact |
| mc1dm_03 | TIMEOUT 0/0/4 | 1800.02 | 24/9/4  engaged-no-objective |
| mc1dm_04 | TIMEOUT 0/0/3 | 1800.02 | 30/5/4  engaged-no-objective |
| mc1dm_05 | FAIL 0/6/0 | 1500.02 | 29/7/0  objective failed |
| mc1dm_06 | TIMEOUT 0/0/3 | 1800.02 | 16/0/0  no-contact |
| mc1dm_07 | TIMEOUT 0/6/0 | 1800.02 | 35/12/0  engaged-no-objective |
| mc1dm_08 | TIMEOUT 0/0/4 | 1800.02 | 31/17/6  engaged-no-objective |
| mc1dm_09 | TIMEOUT 0/0/3 | 1800.02 | 46/8/13  engaged-no-objective |
| mc1dm_10 | FAIL 0/1/5 | 159.04 | 52/6/3  objective failed |
| mc1dm_11 | FAIL 0/1/0 | 1500.02 | 51/22/9  objective failed |
| mc1dm_12 | TIMEOUT 0/0/4 | 1800.02 | 23/4/0  no objective done |

Counts: {'engaged-no-objective': 22, 'WIN': 2, 'no-contact': 7, 'objective failed': 8, 'moving car outruns the lance (see below)': 1, 'no objective done': 3}. Delta vs r7: 0103 WIN, 0501 WIN, 0205 TIMEOUT (unchanged); dm_06..12 now measured (0 WIN); engaged-no-objective count is not reduced.
Lane 339 (owner pack) re-queue from this table: no (2/43 wins).
Next lane: (1) player-force-wide area objectives need the escortee/whole force to move (0201); (2) the brain's contact chase overrides the route (engaged-no-objective); (3) walker hunts live positions of moving parts (0205).

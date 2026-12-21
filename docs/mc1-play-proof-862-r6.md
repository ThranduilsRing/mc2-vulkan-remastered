# 862 r6: 43-mission DRIVEN play with the full converter route (game tip 3ffaba720b, claude/mc1-port, NOT FOR MAIN)

Change vs r5: no game code. r5 passed only the FIRST drive target (goto); r6 passes the whole drive.json route (x,y;x,y;...) that the engine walker (8bbdde254a) already supports. Harness: orch lane862-drive worktree with PORT_DRIVE_RX widened to accept ';' routes (scratch, not committed). Reconverted all 43 (convert-all.log), 43 drive files, laptop GTX 1050 Ti, --play 30 --play-invulnerable.
Proof [3ffaba720b, E:/mc2-live/proofs/862-mc1-objective-driver-r6-play-1220/{play-driven-A,play-driven-B}.log, MEASURED]

| stem | r5 driven (first target only) | r6 driven (route) | passed/failed/pending | time s |
|---|---|---|---|---|
| mc1_0101 | TIMEOUT 0/4 | TIMEOUT | 0/0/4 | 1800.02 |
| mc1_0102 | TIMEOUT 0/3 | TIMEOUT | 0/0/3 | 1800.02 |
| mc1_0103 | PASS 2/2 | TIMEOUT | 1/0/1 | 1800.02 |
| mc1_0104 | TIMEOUT 1/3 | TIMEOUT | 1/0/2 | 1800.02 |
| mc1_0105 | TIMEOUT 0/1 | TIMEOUT | 0/0/1 | 1800.02 |
| mc1_0106 | TIMEOUT 0/1 | TIMEOUT | 0/0/1 | 1800.02 |
| mc1_0201 | TIMEOUT 0/1 | TIMEOUT | 0/0/1 | 1800.02 |
| mc1_0202 | TIMEOUT 0/2 | TIMEOUT | 0/0/2 | 1800.02 |
| mc1_0203 | TIMEOUT 0/1 | TIMEOUT | 0/0/1 | 1800.02 |
| mc1_0204 | FAIL 0/1 | FAIL | 0/1/0 | 900.00 |
| mc1_0205 | PASS 1/1 | PASS | 1/0/0 | 176.78 |
| mc1_0206 | FAIL 0/2 | FAIL | 0/2/0 | 63.07 |
| mc1_0301 | TIMEOUT 0/3 | TIMEOUT | 0/0/3 | 1800.02 |
| mc1_0302 | TIMEOUT 0/2 | TIMEOUT | 0/0/2 | 1800.02 |
| mc1_0303 | NOT RUN (no drive file: no target hint) | TIMEOUT | 0/0/2 | 1800.02 |
| mc1_0304 | FAIL 0/3 | FAIL | 0/1/2 | 222.49 |
| mc1_0305 | TIMEOUT 0/4 | TIMEOUT | 0/0/4 | 1800.02 |
| mc1_0306 | TIMEOUT 0/3 | TIMEOUT | 0/0/3 | 1800.02 |
| mc1_0401 | TIMEOUT 1/2 | TIMEOUT | 1/0/1 | 1800.02 |
| mc1_0402 | TIMEOUT 0/2 | TIMEOUT | 0/0/2 | 1800.02 |
| mc1_0403 | TIMEOUT 0/3 | TIMEOUT | 0/0/3 | 1800.02 |
| mc1_0404 | TIMEOUT 0/3 | TIMEOUT | 0/0/3 | 1800.02 |
| mc1_0405 | NOT RUN (no drive file: no target hint) | TIMEOUT | 0/0/1 | 1800.02 |
| mc1_0406 | TIMEOUT 0/3 | TIMEOUT | 0/0/3 | 1800.02 |
| mc1_0501 | PASS 1/1 | PASS | 1/0/0 | 171.71 |
| mc1_0502 | NOT RUN (no drive file: no target hint) | FAIL | 0/1/0 | 900.00 |
| mc1_0503 | TIMEOUT 0/3 | TIMEOUT | 0/0/3 | 1800.02 |
| mc1_0504 | TIMEOUT 0/3 | TIMEOUT | 0/1/2 | 1800.02 |
| mc1_0505 | FAIL 0/2 | FAIL | 0/2/0 | 1200.03 |
| mc1_0506 | TIMEOUT 0/1 | TIMEOUT | 0/0/1 | 1800.02 |
| mc1_0507 | TIMEOUT 0/4 | TIMEOUT | 0/0/4 | 1800.02 |
| mc1dm_01 | TIMEOUT 0/3 | ERROR | 0/0/3 | 1800.02 |
| mc1dm_02 | TIMEOUT 0/3 | TIMEOUT | 0/0/3 | 1800.02 |
| mc1dm_03 | TIMEOUT 0/4 | TIMEOUT | 0/0/4 | 1800.02 |
| mc1dm_04 | TIMEOUT 0/3 | TIMEOUT | 0/0/3 | 1800.02 |
| mc1dm_05 | FAIL 0/6 | FAIL | 0/6/0 | 1500.02 |
| mc1dm_06 | NOT RUN (no drive file: no target hint) | ERROR | 0/0/3 | 1800.02 |
| mc1dm_07 | TIMEOUT 0/6 | ERROR | 0/6/0 | 1800.02 |
| mc1dm_08 | TIMEOUT 0/4 | TIMEOUT | 0/0/4 | 1800.02 |
| mc1dm_09 | TIMEOUT 0/3 | TIMEOUT | 0/0/3 | 1800.02 |
| mc1dm_10 | FAIL 0/6 | FAIL | 0/1/5 | 161.24 |
| mc1dm_11 | FAIL 0/1 | FAIL | 0/1/0 | 1500.02 |
| mc1dm_12 | TIMEOUT 0/4 | TIMEOUT | 0/0/4 | 1800.02 |

REAL WIN (DRIVEN, route): 2/43 (mc1_0205, mc1_0501); r5 first-target: 3/43 (0103, 0205, 0501). Undriven not rerun: no game code changed since r5 (0/43, 862-r5 logs). Plain/LOSS not rerun (no new WIN).
mc1_0103 REGRESSED (PASS 2/2 -> TIMEOUT 1/2): the lance reaches leg 1 (988,-3278) then walks to leg 2 (2050,-3227) before objective 2 completes.
Bucket of the 40 r5 failures: TIMEOUT-engaged-no-objective 21, TIMEOUT-no-contact 9, FAIL-objective 8, TIMEOUT-partial 2. The route walk fixes none of them (no mission gained a PASS).
Next lane: dwell on each leg until the objective status flips (advance by objective index, not by distance) and read per-objective state; for the 21 engaged-no-objective missions check whether the objective condition (kill/capture of the named building or force) is ever met.

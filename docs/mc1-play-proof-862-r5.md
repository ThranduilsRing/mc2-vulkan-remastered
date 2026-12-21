# 862 r5 play proof, 43 missions (31 base + 12 DM), game tip 4454a58b68 (claude/mc1-port, NOT FOR MAIN)

Method: laptop GTX 1050 Ti, orch laptop_gate.py port-smoke from scratch orch worktree F:/mc2-tmp/orch-862 (branch lane862-drive: orch origin/main 985cfac + lane 600/440 harness commits d3950df..bd98baf, incl. --drive), --play 30 --play-invulnerable, drive file = 606 drive-all.json (39 stems; no target hint for 0303, 0405, 0502, dm_06: DRIVEN NOT RUN, their undriven row is used). Reconverted all 43 at the tip (convert-all.log; port install re-seeded from _lean-seed + install_pool --allow-overwrite + REAP3 jaegermech tgl). WIN = engine MISSION_VERDICT PASS (engine verdict used where the harness rewrote it to ERROR/harness_failed: dm_01, dm_06, dm_07 are engine TIMEOUT). Raw port-smoke row verdicts are FAIL for the smoke/validation rows (vk validation text), as in 443/606. "plain" = DRIVEN without --play-invulnerable. LOSS: no lance-destroyed driver in the harness, NOT RUN. FORCED (complete:) never used.
Proof [4454a58b68, logs E:/mc2-live/proofs/862-mc1-objective-driver-r5-play-1220/{play-driven-A,play-driven-B,play-undriven-A,play-undriven-B,play-plain-wins}.log, MEASURED]

| stem | undriven (invuln) | DRIVEN (invuln) | plain (driven, vulnerable) | LOSS | time s | enemies/reacted/destroyed | cause if not WIN | delta vs 606 |
|---|---|---|---|---|---|---|---|---|
| mc1_0101 | TIMEOUT 2/4 | TIMEOUT 0/4 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 17/4/3 | TIMEOUT-engaged-no-objective: 0/4 with 3 destroyed, 4 pending | 606: driven TIMEOUT 0/4 |
| mc1_0102 | TIMEOUT 0/3 | TIMEOUT 0/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 16/8/2 | TIMEOUT-engaged-no-objective: 0/3 with 2 destroyed, 3 pending | 606: driven TIMEOUT 0/3 |
| mc1_0103 | TIMEOUT 1/2 | PASS 2/2 | PASS 2/2 | NOT RUN (no lance-destroyed driver) | 32.77 | 18/5/1 | WIN | 606: driven PASS 2/2 |
| mc1_0104 | TIMEOUT 1/3 | TIMEOUT 1/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 24/10/16 | TIMEOUT-partial: 1/3 done, 2 pending | 606: driven TIMEOUT 1/3 |
| mc1_0105 | TIMEOUT 0/1 | TIMEOUT 0/1 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 32/1/0 | TIMEOUT-no-contact: 0/1, reacted 1 of 32 | 606: driven TIMEOUT 0/1 |
| mc1_0106 | TIMEOUT 0/1 | TIMEOUT 0/1 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 28/12/8 | TIMEOUT-engaged-no-objective: 0/1 with 8 destroyed, 1 pending | 606: driven TIMEOUT 0/1 |
| mc1_0201 | TIMEOUT 0/1 | TIMEOUT 0/1 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 56/5/12 | TIMEOUT-engaged-no-objective: 0/1 with 12 destroyed, 1 pending | 606: driven TIMEOUT 0/1 |
| mc1_0202 | TIMEOUT 0/2 | TIMEOUT 0/2 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 42/3/6 | TIMEOUT-no-contact: 0/2, reacted 3 of 42 | 606: driven TIMEOUT 0/2 |
| mc1_0203 | TIMEOUT 0/1 | TIMEOUT 0/1 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 53/29/14 | TIMEOUT-engaged-no-objective: 0/1 with 14 destroyed, 1 pending | 606: driven TIMEOUT 0/1 |
| mc1_0204 | FAIL 0/1 | FAIL 0/1 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 900.00 | 36/23/27 | FAIL-objective: 1 objective(s) failed at 900.00s | 606: driven FAIL 0/1 |
| mc1_0205 | TIMEOUT 0/1 | PASS 1/1 | PASS 1/1 | NOT RUN (no lance-destroyed driver) | 176.78 | 24/4/11 | WIN | 606: driven PASS 1/1 |
| mc1_0206 | FAIL 0/2 | FAIL 0/2 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 63.07 | 27/5/3 | FAIL-objective: 2 objective(s) failed at 63.07s | 606: driven FAIL 0/2 |
| mc1_0301 | TIMEOUT 0/3 | TIMEOUT 0/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 23/11/1 | TIMEOUT-engaged-no-objective: 0/3 with 1 destroyed, 3 pending | 606: driven TIMEOUT 0/3 |
| mc1_0302 | TIMEOUT 0/2 | TIMEOUT 0/2 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 27/3/2 | TIMEOUT-no-contact: 0/2, reacted 3 of 27 | 606: driven TIMEOUT 0/2 |
| mc1_0303 | TIMEOUT 0/2 | NOT RUN (no drive file: no target hint) | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 27/1/1 | TIMEOUT-no-contact: 0/2, reacted 1 of 27 | 606: driven NOT RUN (no drive file: converter has no target hint) |
| mc1_0304 | FAIL 0/3 | FAIL 0/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 222.49 | 41/24/7 | FAIL-objective: 1 objective(s) failed at 222.49s | 606: driven FAIL 0/3 |
| mc1_0305 | TIMEOUT 0/4 | TIMEOUT 0/4 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 30/11/0 | TIMEOUT-engaged-no-objective: 0/4 with 0 destroyed, 4 pending | 606: driven TIMEOUT 0/4 |
| mc1_0306 | TIMEOUT 0/3 | TIMEOUT 0/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 32/16/5 | TIMEOUT-engaged-no-objective: 0/3 with 5 destroyed, 3 pending | 606: driven TIMEOUT 0/3 |
| mc1_0401 | TIMEOUT 1/2 | TIMEOUT 1/2 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 47/3/0 | TIMEOUT-partial: 1/2 done, 1 pending | 606: driven TIMEOUT 1/2 |
| mc1_0402 | TIMEOUT 0/2 | TIMEOUT 0/2 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 33/23/4 | TIMEOUT-engaged-no-objective: 0/2 with 4 destroyed, 2 pending | 606: driven TIMEOUT 0/2 |
| mc1_0403 | TIMEOUT 0/3 | TIMEOUT 0/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 41/22/20 | TIMEOUT-engaged-no-objective: 0/3 with 20 destroyed, 3 pending | 606: driven TIMEOUT 0/3 |
| mc1_0404 | TIMEOUT 0/3 | TIMEOUT 0/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 36/5/0 | TIMEOUT-engaged-no-objective: 0/3 with 0 destroyed, 3 pending | 606: driven TIMEOUT 0/3 |
| mc1_0405 | TIMEOUT 0/1 | NOT RUN (no drive file: no target hint) | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 18/0/0 | TIMEOUT-no-contact: 0/1, reacted 0 of 18 | 606: driven NOT RUN (no drive file: converter has no target hint) |
| mc1_0406 | TIMEOUT 0/3 | TIMEOUT 0/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 54/7/15 | TIMEOUT-engaged-no-objective: 0/3 with 15 destroyed, 3 pending | 606: driven TIMEOUT 0/3 |
| mc1_0501 | TIMEOUT 0/1 | PASS 1/1 | PASS 1/1 | NOT RUN (no lance-destroyed driver) | 171.71 | 22/5/4 | WIN | 606: driven PASS 1/1 |
| mc1_0502 | FAIL 0/1 | NOT RUN (no drive file: no target hint) | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 900.00 | 8/2/0 | FAIL-objective: 1 objective(s) failed at 900.00s | 606: driven NOT RUN (no drive file: converter has no target hint) |
| mc1_0503 | TIMEOUT 0/3 | TIMEOUT 0/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 50/6/3 | TIMEOUT-engaged-no-objective: 0/3 with 3 destroyed, 3 pending | 606: driven TIMEOUT 0/3 |
| mc1_0504 | TIMEOUT 0/3 | TIMEOUT 0/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 41/1/3 | TIMEOUT-no-contact: 0/3, reacted 1 of 41 | 606: driven TIMEOUT 0/3 |
| mc1_0505 | FAIL 0/2 | FAIL 0/2 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1200.03 | 55/19/8 | FAIL-objective: 2 objective(s) failed at 1200.03s | 606: driven FAIL 0/2 |
| mc1_0506 | TIMEOUT 0/1 | TIMEOUT 0/1 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 29/16/1 | TIMEOUT-engaged-no-objective: 0/1 with 1 destroyed, 1 pending | 606: driven TIMEOUT 0/1 |
| mc1_0507 | TIMEOUT 0/4 | TIMEOUT 0/4 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 41/9/2 | TIMEOUT-engaged-no-objective: 0/4 with 2 destroyed, 4 pending | 606: driven TIMEOUT 0/4 |
| mc1dm_01 | TIMEOUT 0/3 | TIMEOUT 0/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 38/0/6 | TIMEOUT-no-contact: 0/3, reacted 0 of 38 | 606: driven TIMEOUT 0/3 |
| mc1dm_02 | TIMEOUT 0/3 | TIMEOUT 0/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 19/1/0 | TIMEOUT-no-contact: 0/3, reacted 1 of 19 | 606: driven TIMEOUT 0/3 |
| mc1dm_03 | TIMEOUT 0/4 | TIMEOUT 0/4 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 24/9/4 | TIMEOUT-engaged-no-objective: 0/4 with 4 destroyed, 4 pending | 606: driven TIMEOUT 0/4 |
| mc1dm_04 | TIMEOUT 0/3 | TIMEOUT 0/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 30/12/7 | TIMEOUT-engaged-no-objective: 0/3 with 7 destroyed, 3 pending | 606: driven TIMEOUT 0/3 |
| mc1dm_05 | FAIL 0/6 | FAIL 0/6 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1500.02 | 29/7/0 | FAIL-objective: 6 objective(s) failed at 1500.02s | 606: driven FAIL 0/6 |
| mc1dm_06 | TIMEOUT 0/3 | NOT RUN (no drive file: no target hint) | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 19/0/0 | TIMEOUT-no-contact: 0/3, reacted 0 of 19 | 606: driven NOT RUN (no drive file: converter has no target hint) |
| mc1dm_07 | TIMEOUT 0/6 | TIMEOUT 0/6 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 37/12/0 | TIMEOUT-engaged-no-objective: 0/6 with 0 destroyed, 0 pending | 606: driven TIMEOUT 0/6 |
| mc1dm_08 | TIMEOUT 0/4 | TIMEOUT 0/4 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 31/17/6 | TIMEOUT-engaged-no-objective: 0/4 with 6 destroyed, 4 pending | 606: driven TIMEOUT 0/4 |
| mc1dm_09 | TIMEOUT 0/3 | TIMEOUT 0/3 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 49/8/13 | TIMEOUT-engaged-no-objective: 0/3 with 13 destroyed, 3 pending | 606: driven TIMEOUT 0/3 |
| mc1dm_10 | FAIL 0/6 | FAIL 0/6 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 161.24 | 55/9/3 | FAIL-objective: 1 objective(s) failed at 161.24s | 606: driven FAIL 0/6 |
| mc1dm_11 | FAIL 0/1 | FAIL 0/1 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1500.02 | 51/22/9 | FAIL-objective: 1 objective(s) failed at 1500.02s | 606: driven FAIL 0/1 |
| mc1dm_12 | TIMEOUT 0/4 | TIMEOUT 0/4 | NOT RUN (no WIN) | NOT RUN (no lance-destroyed driver) | 1800.02 | 26/4/0 | TIMEOUT-engaged-no-objective: 0/4 with 0 destroyed, 4 pending | 606: driven TIMEOUT 0/4 |

REAL WIN: DRIVEN 3/43 (before 3/43); undriven 0/43; FORCED 0. plain WIN 3/3.
Causes: {'TIMEOUT-engaged-no-objective': 21, 'WIN': 3, 'TIMEOUT-partial': 2, 'TIMEOUT-no-contact': 9, 'FAIL-objective': 8}

# PERF-55 S0 results: water mode 0 vs mode 4 at 60 deg (mc2_01, 4096x2160, XTX)

Tag for every number: [sha 0b26c2237b (branch claude/perf-55, profiling-only GPU scope VKIsl.Water.Absorb), G:/mc2-proofs/perf-55/s0/s0a.log + pose-medians.txt (from frames.jsonl; raw captures deleted afterwards), MEASURED].
Install: G:/mc2-installs/pc-lane-03 redeployed with scripts/deploy_payload.py --ninja --allow-new-target (exe built 19:23 from 0b26c2237b); 3 interleaved pairs (base=MC2_WATER_DEBUG_MODE=0, m4=MC2_WATER_DEBUG_MODE=4), quiet gate passed 3/3.
Method: median per-pass GPU ms per pose, first 30 records per pose skipped. Pose 60 deg = alt 6000.

## Water pass (VKIsl.Water), 60 deg
| pair | mode 0 | mode 4 | delta |
|---|---|---|---|
| 0 | 1.658 | 1.203 | 0.455 |
| 1 | 1.667 | 1.206 | 0.461 |
| 2 | 1.666 | 1.210 | 0.456 |
mean delta = 0.457 ms (spread 0.006). Whole-frame GPU p50 at 60 deg: 5.25-5.30 (mode 0) vs 4.80-4.84 (mode 4), delta ~0.47 ms.
VKIsl.Water.Absorb (mode 0 / mode 4): 0.103-0.105 / 0.104-0.106, i.e. unchanged by mode 4 (the absorption draw is not what mode 4 removes).

## Other poses (Water mode0 -> mode4, mean of 3)
10 deg alt150: 0.174 -> 0.128 | 12 deg alt150: 0.136 -> 0.099 | 35 deg alt1200: 0.399 -> 0.293.
paired-mc2_01.md (whole-frame p50 over the default scene window, 35 deg pose dominated): d GPU +0.0186 ms, not detected; not the gate metric.

## Kill gate
Water(mode 0) - Water(mode 4) >= 0.30 ms at 60 deg: 0.457 ms -> PASS, GO to S1.
Caveat: mode 4 is a debug mode; its cost removal may include more than the target term. The gate as written is met with margin (1.5x).

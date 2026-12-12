# PERF-54 S0 results (PARTIAL: ablation captured 2 rounds at 12 deg, 1 at 25 deg; see the last section)

Tag for every number: [sha acbb09120b on 34784e87ef (branch claude/perf-54-s0, diagnostic, never merged), log, status].

## 1. Survival / hidden-fragment census (candidate A) -- MEASURED
Method: terrain fragment shader forced to flat magenta (MC2_SHADOW_DEBUG_MODE=40), 4096x2160, night mc2_10 and day mc2_01, poses s0_12/s0_25/s0_60.
Each pose captured twice: normal, and with props+trees+mechs hidden (UI cmd `debug_hide props,trees,mechs`, acked "ok" at f=118, before capture frame 120).
Hidden count = magenta px (hidden run) - magenta px (normal run), same classifier ("dominant": min(r,b)-g>=60; letterbox/sky/HUD cancel).
f = hidden / Terrain.Patches fs per frame (VK_GPU_TRIS, n=27).

| map | pose | terrain fs/frame | magenta normal | magenta no-occluders | hidden px | f |
|---|---|---|---|---|---|---|
| mc2_10 | 12 | 8,918,086 | 6,754,948 | 7,637,599 | 882,651 | **9.9%** |
| mc2_10 | 25 | 8,910,210 | 6,704,847 | 7,586,800 | 881,953 | 9.9% |
| mc2_10 | 60 | 8,848,798 | 6,150,179 | 6,790,581 | 640,402 | 7.2% |
| mc2_01 | 12 | 7,437,620 | 5,227,861 | 6,391,160 | 1,163,299 | 15.6% |
| mc2_01 | 25 | 7,745,379 | 5,108,538 | 5,954,843 | 846,305 | 10.9% |
| mc2_01 | 60 | 8,394,425 | 2,704,504 | 3,146,025 | 441,521 | 5.3% |
Logs: surv_none/*/*_capture.log, surv_hide/*/*_capture.log, surv_*_mc2_*.log; PNGs alongside. [acbb09120b, those logs, MEASURED]
Loose-classifier cross-check mc2_10 12 deg: +887,822 px (9.96%).
Caveats: hidden px counts only opaque-occluder coverage of terrain that exists behind it; terrain fs/frame includes sky-free full coverage (overdraw ~1.0).
Contradiction 9.15M vs 2.1-2.3M settled: main-view Terrain.Patches shades 8.85-8.92M px/frame (about 1.0 per screen px) at all three poses; the 2.1-2.3M figure is Terrain.Refl.Patches (2.02-2.22M) and the old mode-23 coverage tool (sun-path-classified px only). [acbb09120b, surv/mc2_10/mc2_10_capture.log, MEASURED]

## 2. RGA folds (candidate B) -- MEASURED offline (gfx1100, spirv-opt frozen spec consts)
| fold (cumulative) | non-RT VGPR | RT VGPR |
|---|---|---|
| F0 production main-view spec | 138 | 147 |
| F1 no cement | 129 | 146 |
| F2 + no shoreline | 116 | 137 |
| F3 + no pool lights | 103 | 123 |
| F4 + no detail/POM | 105 | 124 |
| F5 + no AO | 96 | 117 |
| F6 + no rays/movers | 58 | 58 |
| FAT (F0 + 16-VGPR pad, mask 64) | 154 | 161 |
Spills 0; wave64 (301 s_and_saveexec_b64, 0 exec_lo in F0 ISA). 138 -> alloc 144 -> 5 waves; FAT 154 -> 160 -> 4 waves; F3 103 -> alloc 112 -> 6 waves; F5 96 -> 8 waves (non-RT). A fold <=128 VGPR is reached by F2 (116) non-RT. RT variant needs F4+ (124).
[acbb09120b, rga.log + rga/folds.json + rga/isa, MEASURED]
RGP wave size: NOT RUN (RGP capture is GUI/Developer-Service only, not scriptable here); RGA ISA says wave64.
Fat-arm runtime sensitivity: see section 4. Arm: MC2_SHADOW_DEBUG_MODE=5064 vs 0, n>=3 interleaved.

## 3. Candidate C -- ESTIMATE (static, from plans/TERRAIN-READS-1-survey.md)
Remaining items remove at most: cliff triplanar 3 taps (cliff px only), anti-tile s0 1 (Slang), snow 1, lamp 1, constant texels 1-2. No pixel class gets >=5 fewer static taps. [34784e87ef, TERRAIN-READS-1-survey.md items 1-6, ESTIMATE]

## 4. Ablation and fat arm, mc2_10, 4096x2160, XTX (12-12 04:00-04:43)
Tag for every number in this section: [exe acbb09120b, G:/mc2-proofs/perf-54-s0/abl/<pose>/r<N>-<arm>/{frames.jsonl,engine.log}, MEASURED, CONTENDED].
Every run is CONTENDED (lane builds running; contention.json per run). GPU clocks were not fixed (no RadeonDeveloperPanelCLI).
A screensaver (Ribbons.scr, about 3.5% 3D) was drawing on the game's GPU when sampled after round 1.

Method: one game run per call, one arm, dwell 11 s, median of GPU rows after the first 5 s. Arm = MC2_SHADOW_DEBUG_MODE:
base/baseB 5000 (mask 0), treeRay 5001, propRay 5002, mover 5004, lightPool 5008, ao 5016, detail 5032, combined 5063, fat 5064, prod 0 (shipped).
Base is 5000, not 0, because any nonzero mode switches off the detail early-out (terrain_detail_clamp.slang:7), so mode 0 is not a like-for-like base.

### 4.1 Identical runs disagree (read this first)
At 12 deg some launches ran Terrain.Patches about 3.1 ms slower for the whole run. The other passes did not move.
baseB is the same configuration as base: round 1 4.587 vs 4.603 ms, round 2 7.748 vs 4.618 ms.
So the A-vs-A floor at 12 deg is 3.1 ms (68%), and the median-of-rounds table below is not usable for small arms.
Cause UNKNOWN. Not the shadow bake (warm cache in slow runs r2-prod, r2-propRay etc.; bake.txt). All runs logged a specialized main pipeline.
Both prod runs at 12 deg were slow (7.649, 7.754), so prod vs base at 12 deg is unresolved; at 25 deg prod was +0.145 ms (one run).
No slow run appeared among the nine 25 deg arms (one round, no baseB, so no A-vs-A floor there).

### 4.2 Fast-state runs only (post-hoc selection: ESTIMATE of each arm's effect, values themselves MEASURED)
Delta = arm minus base in the same round, Terrain.Patches ms. Slow runs are left out.

| arm | 12 deg r1 | 12 deg r2 | 25 deg r1 |
|---|---|---|---|
| base (absolute ms) | 4.603 | 4.618 | 4.967 |
| baseB (A-vs-A) | -0.016 | slow | not captured |
| treeRay | -0.909 | slow | -1.145 |
| propRay | -1.123 | slow | -1.196 |
| mover | -0.045 | -0.048 | +0.070 |
| lightPool | -0.163 | -0.194 | -0.147 |
| ao | -0.016 | slow | +0.108 |
| detail | slow | -1.110 | -1.172 |
| combined | -3.750 | -3.765 | -4.099 |
| fat | +0.532 | slow | +0.669 |

Fat arm: +11.6% (12 deg, one run) and +13.5% (25 deg, one run), above the 3% gate. It is NOT a pure register-pressure test:
the arm also adds 4 texture samples per pixel (terrain_tier1_baked.frag.slang, ABL(64) block).

### 4.3 All runs, unfiltered

#### mc2_10 s0_12

| arm | n runs (contended) | frames per run | Terrain.Patches ms (median of runs) | min-max | GPU frame ms | paired d Patches vs base ms (per round) | median d ms | d % of base |
|---|---|---|---|---|---|---|---|---|
| ao | 2 (2) | 816-1131 | 6.152 | 4.587-7.716 | 9.658 | -0.016 +3.099 | +1.541 | +33.4% |
| base | 2 (2) | 1130-1132 | 4.610 | 4.603-4.618 | 8.028 | +0.000 +0.000 | +0.000 | +0.0% |
| baseB | 2 (2) | 818-1131 | 6.168 | 4.587-7.748 | 9.594 | -0.016 +3.130 | +1.557 | +33.8% |
| combined | 2 (2) | 1776-1875 | 0.852 | 0.852-0.853 | 4.276 | -3.750 -3.765 | -3.758 | -81.5% |
| detail | 2 (2) | 949-1322 | 4.901 | 3.507-6.294 | 8.228 | +1.691 -1.110 | +0.290 | +6.3% |
| fat | 2 (2) | 756-1045 | 6.932 | 5.135-8.728 | 10.421 | +0.532 +4.110 | +2.321 | +50.3% |
| lightPool | 2 (2) | 1131-1155 | 4.432 | 4.423-4.440 | 7.834 | -0.163 -0.194 | -0.179 | -3.9% |
| mover | 2 (2) | 1115-1138 | 4.564 | 4.558-4.570 | 7.981 | -0.045 -0.048 | -0.047 | -1.0% |
| prod | 2 (2) | 831-833 | 7.702 | 7.649-7.754 | 11.084 | +3.046 +3.137 | +3.092 | +67.1% |
| propRay | 2 (2) | 899-1303 | 5.061 | 3.480-6.642 | 8.546 | -1.123 +2.025 | +0.451 | +9.8% |
| treeRay | 2 (2) | 895-1282 | 5.208 | 3.694-6.722 | 8.628 | -0.909 +2.104 | +0.598 | +13.0% |

#### mc2_10 s0_25

| arm | n runs (contended) | frames per run | Terrain.Patches ms (median of runs) | min-max | GPU frame ms | paired d Patches vs base ms (per round) | median d ms | d % of base |
|---|---|---|---|---|---|---|---|---|
| ao | 1 (1) | 1075-1075 | 5.075 | 5.075-5.075 | 8.817 | +0.108 | +0.108 | +2.2% |
| base | 1 (1) | 1066-1066 | 4.967 | 4.967-4.967 | 8.455 | +0.000 | +0.000 | +0.0% |
| combined | 1 (1) | 1967-1967 | 0.869 | 0.869-0.869 | 4.367 | -4.099 | -4.099 | -82.5% |
| detail | 1 (1) | 1241-1241 | 3.795 | 3.795-3.795 | 7.522 | -1.172 | -1.172 | -23.6% |
| fat | 1 (1) | 1008-1008 | 5.636 | 5.636-5.636 | 9.474 | +0.669 | +0.669 | +13.5% |
| lightPool | 1 (1) | 1024-1024 | 4.821 | 4.821-4.821 | 8.546 | -0.147 | -0.147 | -3.0% |
| mover | 1 (1) | 1075-1075 | 5.038 | 5.038-5.038 | 8.833 | +0.070 | +0.070 | +1.4% |
| prod | 1 (1) | 1064-1064 | 5.112 | 5.112-5.112 | 8.691 | +0.145 | +0.145 | +2.9% |
| propRay | 1 (1) | 1248-1248 | 3.771 | 3.771-3.771 | 7.428 | -1.196 | -1.196 | -24.1% |
| treeRay | 1 (1) | 1016-1016 | 3.822 | 3.822-3.822 | 7.132 | -1.145 | -1.145 | -23.1% |

Missing: 25 deg baseB round 1 (quiet-gate failure), 25 deg round 2 (stopped), round 3 both poses (stopped).
pilot-base-dwell16 (12 deg, base, dwell 16 s, 5.578 ms) is not in the tables: different window length.

### 4.4 Lease rule
The loop broke the owner's lease cap. Each call held the quiet lease while draining builds and waiting on the quiet gate (900 s deadline),
one call ran 244 s, and the calls ran back to back, which blocked the PERF-52 lane (coordinator report). Stopped 04:43; lease confirmed free.
Before any more timing, use profile_4k.py and quiet_lease.py from origin/main 71769b12a8 or later.
The earlier scripts abl.sh / abl3.sh never produce data (--arm needs exactly two arms and --pairs >= 3) and were removed.
To continue: find the cause of the slow state first; more repeats alone will not resolve arms smaller than 3 ms.

Raw census PNGs were deleted after the counts above were recorded; logs kept.

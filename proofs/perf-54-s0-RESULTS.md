# PERF-54 S0 results (PARTIAL: XTX timing runs held by coordinator for release-hotfix verification)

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
Fat-arm runtime sensitivity (5->4 waves cost vs 3% gate): NOT RUN (XTX hold). Arm: MC2_SHADOW_DEBUG_MODE=5064 vs 0, n>=3 interleaved.

## 3. Candidate C -- ESTIMATE (static, from plans/TERRAIN-READS-1-survey.md)
Remaining items remove at most: cliff triplanar 3 taps (cliff px only), anti-tile s0 1 (Slang), snow 1, lamp 1, constant texels 1-2. No pixel class gets >=5 fewer static taps. [34784e87ef, TERRAIN-READS-1-survey.md items 1-6, ESTIMATE]

## 4. Candidate D and ablation table, A-vs-A floor -- NOT RUN
Arms built (kAbl via MC2_SHADOW_DEBUG_MODE=5000+mask: 1 tree, 2 prop/ring, 4 mover, 8 pool, 16 AO, 32 detail/POM, 63 combined, 64 fat) and deployed to G:/mc2-installs/pc-lane-04; runner script G:/mc2-tmp/slot04/abl.sh (s0_run.py wrapper, poses via MC2_PROFILE_CAMERA_SET=s0_12 / s0_25, 10 arms incl. baseB = A-vs-A, pairs 3). Not started because of the coordinator's XTX hold (and PERF-52 did not publish a table in G:/mc2-proofs/perf-52/ as of last check).
Old reference only: lightPool 0.56-0.62 ms pre-cache (12-06 attribution, MEASURED at older sha).

## Ablation arms and fat-arm timing, 12/25 deg mc2_10: NOT RUN (status 12-12 ~03:55)
[sha acbb09120b, no frames captured, NOT RUN]
Cause: not the quiet gate. The slot's abl.sh passes 10 arms in one call, but profile_4k.py on this branch raises "ValueError: --arm takes exactly two arms (A and B)", so it can never produce data. A split retry (base + 2 arms) hit the same error and was stopped.
Resume (two arms per call, one short lease each, 54 calls; script UNTESTED):
    bash G:/mc2-tmp/slot04/abl3.sh
Needs: slot04, G:/mc2-installs/pc-lane-04, G:/mc2-tmp/slot04/s0_run.py. Output: G:/mc2-proofs/perf-54-s0/abl/<pose>/r<N>-<arm>/.
Raw census PNGs were deleted after the counts above were recorded; logs kept.

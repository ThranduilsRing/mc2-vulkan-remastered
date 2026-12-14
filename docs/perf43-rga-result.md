# PERF-43 RGA occupancy gate: terrain fragment VGPR, rt vs non-rt

Measured with `tools/rga_census.py` (gfx1100, offline amdllpc proxy, -j2) on SPIR-V in build64-ninja/shaders/vulkan
(built 12-14 09:11, after the last shader-dir commit fca758a725 09:09), tree ff43892280. Raw: `docs/perf43-rga-census.csv`.
MEASURED; no GPU timing.

| variant | VGPR | SGPR | spills | LDS | occ~ (waves/SIMD) |
|---|---|---|---|---|---|
| terrain_tier1 (non-rt) | 142 | 106 | 0 | 0 | 10 |
| terrain_tier1_baked (non-rt) | 141 | 106 | 0 | 0 | 10 |
| terrain_tier1_live (non-rt) | 141 | 106 | 0 | 0 | 10 |
| terrain_tier1_rt | 141 | 106 | 0 | 4096 | 10 |
| terrain_tier1_baked_rt | 146 | 106 | 0 | 4096 | 10 |
| terrain_tier1_live_rt | 146 | 106 | 0 | 4096 | 10 |

Prior evidence (G:/mc2-proofs/terrain-reads-2/rga/arms.json): baked 138/142 (off/on), same ballpark.

## Verdict: gate FAIL
VGPR(rt) / VGPR(non-rt) = 146 / 141 = 1.04 (worst case 146/141; vs terrain_tier1 142: 1.03). Gate needs >= 1.5x.
Both sit in the 129-144 VGPR band: 10 waves/SIMD, no spills. Do NOT build the occupancy split.
Next step: occupancy is not the lever; VGPR is ~140 in every variant, so reducing it means shrinking the shared
blend path itself (the per-pixel material blend), which is the already-owned terrain-cost work, not an rt/non-rt split.

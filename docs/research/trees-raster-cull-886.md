<!-- doc-status: research | 2026-12-20 | brief 886 -->
# PERF-TREES raster/cull research (brief 886): high-poly trees within 1-2 ms of stock

Scope: research and measurement only, no product code. Base origin/main 5eb1421fd1.
Evidence tags: MEASURED = number produced by a tool in this or a cited lane; ESTIMATE = bounded by arithmetic from measured inputs, not run.
No game or toy run was made in this lane (see 1c). GPU numbers are reused from briefs 839/841/842 (sha 3e75e92c8f, XTX, 4096x2160, mc2_01).

## 1. Census

### 1a. Geometry census, offline, from the shipped GLBs [MEASURED]
Tool: census.py (E:/mc2-live/proofs/886-trees-raster-cull/census.py), raw rows census_offline.json in the same folder. Source: A:/mc2-seed/_lean-seed/data/model_overrides/*/pristine_intact_lod*.glb.
Method: world-space triangle area from node transforms; projected area = area * |n.v| at elevation 12 and 25 deg, averaged over 8 yaws; model scaled so tree height = P px. "sub1px" = projected area < 1 px^2. "back" = share of triangles with n.v < 0.

| mesh | tris | by material (opaque / opaque / mask, slot order per GLB) | degenerate | back-facing (12 / 25 deg) |
|---|---|---|---|---|
| jacaranda LOD0 | 3,863,832 | 1.23M / 0.23M / 2.40M | 0 | 59% / 68% |
| jacaranda LOD1 | 528,618 | 181k / 115k / 232k | 148,775 (28%) | 43% / 49% |
| jacaranda LOD2 | 102,019 | 51k / 11k / 39k | 36,532 (36%) | 38% / 44% |
| island_tree_01 LOD0 | 1,599,403 | 35k / 1.06M mask / 505k | 0 | 51% / 53% |
| island_tree_02 LOD0 | 1,072,213 | 27k / 715k mask / 330k | 0 | 50% / 51% |
| island_tree_03 LOD0 | 2,085,320 | 21k / 1.41M mask / 655k | 0 | 52% / 54% |
| tree_small_02 LOD0 | 2,062,487 | 95k / 1.94M mask / 28k | 0 | 62% / 72% |

Share of triangles under 1 px^2 projected (12 deg; 25 deg within 0.02), by on-screen tree height P:

| mesh | P=100 | P=200 | P=400 | P=800 |
|---|---|---|---|---|
| jacaranda LOD0 | 100% | 100% | 99% | 86% |
| jacaranda LOD1 | 99% | 90% | 67% | 53% |
| jacaranda LOD2 | 93% | 74% | 55% | 44% |
| island_tree_01 | 100% | 100% | 98% | 85% |
| island_tree_02 | 100% | 100% | 99% | 96% |
| island_tree_03 | 100% | 100% | 99% | 94% |
| tree_small_02 | 100% | 100% | 100% | 91% |

Findings:
1. Every material on every tree is `doubleSided: true` (models.json). The 50-70% back-facing share is therefore NOT cullable: leaf cards and wood are two-sided and must draw from both sides. Cone/backface culling (candidate b) gains ~0 on these assets unless the cook splits two-sided cards into front and back sets (it does not).
2. At any distance where the tree is under ~800 px tall, 85-100% of LOD0 triangles cover under one pixel. Rasterising them is mostly setup cost: each costs a 2x2 quad fill for under 1 px of coverage.
3. jacaranda LOD1 and LOD2 carry 28% / 36% degenerate triangles (zero area). They produce no pixels but are still fetched and set up. Dropping them is free and lossless.
4. jacaranda LOD0 at 3.86M tris is 11.6M index fetches per pass, times each pass the tree is drawn in (shadow, depth, colour).

### 1b. Existing GPU/instance baselines [MEASURED, cited, not re-run]
- 839 TABLE.md (3e75e92c8f): trees ON minus OFF, Props pass: inland_low +0.71 ms, forest_25 +0.99, pulled +0.66, close +0.14, obl12 +0.42; whole frame within +0.41 ms of stock at every pose (Terrain is cheaper with UpdatedTrees=true). CAVEAT 1 of 839: the seed install draws tm_* tree-maker trees on mission trees; jacaranda/island_* did NOT draw. Those numbers are the tm_* cost, not the cost of the high-poly meshes.
- 841 FINAL (LOD stats, px1): inland_low 848 instances, 701,444 tris; pulled 858 instances, 499,556 tris. Instances per LOD0..3 at inland_low: [34, 316, 126, 372].
- 842 (jacaranda LOD0 forced, 60 wu): pristine 1.5M-tri LOD0 group: Props.Core 3.57 ms, Props 5.32, frame 8.53 at jl25; recook (162,790 tris) Props.Core 1.59, frame 4.09. About 1.3 ns per LOD0 triangle (ESTIMATE of the slope from two points; the recook also changed card sizes), and a 9x triangle cut recovered 4.4 ms of frame.

### 1c. Not measured here (and why) [NOT RUN]
- Per-pass GPU ms for depth/shadow/colour per tree, overdraw and early-Z rejection: [VK_GPU_PASSES v1] reports Props.Core and Props.Opaque only, with no per-pass tree split, and no hi-Z/overdraw debug view exists for props (hzb_cull.comp, vegetation_cull.comp, color_prop_cull.comp are culls, not debug views). A game run needs the GPU lease and an install carrying jacaranda; this lane was scoped as research. Slice S1 below is the measurement slice.

## 2. Candidates

(a) View-direction pre-sorted index buffers (Sander/Nehab/Barczak, "Fast Triangle Reordering for Vertex Locality and Reduced Overdraw", SIGGRAPH 2007). Gains reduce overdraw shading by ordering clusters front-to-back for early-Z. Fit here: poor. The dominant cost is per-triangle setup of sub-pixel triangles, not shading overdraw. 6-8 index sets multiply index memory (jacaranda LOD0: 3.86M x 12 B = 46 MB each, ~370 MB for 8). ESTIMATE: under 20% of Props.Core, unmeasured. Defer until overdraw is measured (S1). Not before (c) and (d).

(b) Meshlet cone backface cull and hi-Z/frustum cull. Cone cull: zero gain, all materials are double-sided (finding 1). Frustum/hi-Z: per-instance cull already exists (vegetation_cull.comp, hzb_cull.comp); meshlet-level cull inside a tree helps only for clipped or occluded parts of large clusters, mostly close-ups. Mesh shaders on RDNA3 would rewrite the Props path. Not first.

(c) Small-triangle compute cull (Wihlidal, "Optimizing the Graphics Pipeline with Compute", GDC 2016): drop triangles that miss all sample points or are degenerate after snapping. Finding 2: 85-100% of LOD0 triangles are sub-pixel at P<=800, so this is the biggest lever on LOD0. Two forms:
 - cook-time lossless: remove the 28-36% degenerate triangles in LOD1/LOD2 (finding 3). ESTIMATE: at 1.3 ns/tri and 700k tris in view (841 inland_low), up to ~0.2-0.3 ms of Props.
 - per-frame compute filter dropping triangles that cannot hit a pixel centre. A sub-pixel triangle hits a centre with probability about its area, so most are invisible individually, but in aggregate they build canopy coverage; dropping them thins the canopy (LOOK change; owner approval and captioned variants). Overhead ESTIMATE ~0.1-0.2 ms for a 46 MB index read at XTX bandwidth. This is equivalent to what the 842 recook did offline (9x fewer tris, reported look loss at closest range).

(d) Cluster LOD (Nanite-style DAG) vs classic LOD + impostor tail. Nanite picks ~128-tri clusters from a DAG of simplified groups so each is chosen when its error is under 1 px; cost scales with pixels, not triangles. Unity forests use LOD groups with a billboard tail (SpeedTree style). WARNO/Eugen is believed to use classic LODs plus impostors (general knowledge, not verified here). In this repo 5-level classic LOD already exists (841 TREE_LOD_GROUP) with pre-registered recipes (docs/tree-override-lod-spec.md). Recommend classic LOD with tuned switch distance and a LOD between 0 and 1; a cluster DAG needs a mesh-shader or compute-raster path: high cost. 841 showed px1/px2/px4 error thresholds differ by under 0.05 ms at its poses, so the threshold is not the lever; the lever is triangle count inside LOD0/LOD1 (34 and 316 instances at inland_low).

(e) Depth prepass for alpha-tested leaves vs alpha-to-coverage. Mask material is 62% of jacaranda and 66-94% of island/small trees. Mask triangles need a texture fetch with discard in depth/shadow (shadow_prop_alpha.frag). Alpha-to-coverage needs MSAA or an emulation the renderer does not run and changes the look. A prepass for the opaque trunk/branches only covers 5-35% of triangles. Recommend no change; removing sub-pixel mask tris under (c) cuts the alpha fetches too.

## 3. Ordered slice plan (30-60 min each, measured done test)

S1 Measure (30-60 min). Add jacaranda-cluster poses (jl12, jl25 from 842, plus pulled) to tools/toy_scene/measure.py POSES; capture per-pass tree ms split (shadow, depth, colour) with timestamp scopes and a tri-count/sub-pixel counter. Done: per-pass table per pose, 3 runs, spread under 5%. Replaces 1c.
S2 Cook: drop degenerate triangles (30 min). Remove zero-area triangles from LOD1/LOD2 (28%/36%). Lossless. Done: LOD1 tri count -28%, montage diff = 0, Props.Core at inland_low not worse (expect -0.2 to -0.3 ms).
S3 Cook: intermediate LOD between LOD0 and LOD1 (60 min, LOOK, owner decides). ~25% of LOD0 tris with leaf-card area preserved (842 recook technique, coverage gate 0.102 <= 0.11). Done: Props at jl12/jl25 within 2 ms of stock; owner-viewed captioned montage at 12/25 deg, motion, pulled.
S4 Tighter LOD0 switch (30 min). Move the LOD0 distance to where the sub-1px share passes ~90% (table: P about 800 px). Done: LOD0 instances at inland_low below 34, Props ms down, no pop in a motion clip.
S5 Compute small-triangle filter prototype (60 min, MC2_* gate, default OFF until the owner looks). Index compaction for LOD0/LOD1 groups dropping triangles that cannot hit a pixel centre or are degenerate after snapping. Deterministic from camera and mesh. Done: tri count before/after, Props ms delta, montage diff in the same pose.
S6 Only if S1 shows shading/overdraw-bound: 4 yaw-picked cluster orderings (a). Done: overdraw counter falls, Props.Core down.
S7 Impostor tail review (30 min): far.glb (152 KB) vs a billboard atlas. Done: Props ms at pulled.

Not recommended: cone backface cull (zero on double-sided), mesh-shader port (rewrite bounded by S5), alpha-to-coverage (look change, no MSAA).

## 4. Look risk
Mechs are never temporal and there is no ghosting; a per-frame filter flickers only if its decision flips between frames, so it must be deterministic. S2 is lossless; S3, S4 and S5 are look changes and stay with the owner.

## 5. Unverified assumptions
- On-screen tree height P was swept (100-800 px), not measured in-game; S1 maps P to wu distance.
- Cost per triangle comes from two points in 842; S1 replaces it.
- WARNO/Eugen method is from general knowledge.

#!/bin/bash
# terrain-slang-bake-2 look + cost sheet on the box (a gpu: row; needs $INSTALL and $OUT). 1920x1080, vegetation off for the look arms.
# Staged on the box: /workspace/terrain-bake-stage-r2 (the r2 bake, *.ktx2) and the r1 stage's mat/ + a01/ (cooked mat normals, a_0_1 mission).
# Arms: old = MC2_TERRAIN_SLANG=0 (GLSL), new = Slang + baked. Perf poses are the terrain-perf-1 so1 poses (70/40/15 deg) with GPU timestamps.
set -u
I=${INSTALL:?}; O=${OUT:?}; S=/workspace/terrain-bake-stage; S2=${BAKE_STAGE:-/workspace/terrain-bake-stage-r2}
put() { mkdir -p "$2"; for f in "$1"/*.*; do [ -f "$f" ] && cp --remove-destination "$f" "$2/$(basename "$f")"; done; }
rm -rf "$I/data/terrain_layers/baked"
put $S2 "$I/data/terrain_layers/baked"
put $S/mat "$I/data/textures"; put $S/a01/missions "$I/data/missions"; put $S/a01/textures "$I/data/textures"
rc=0
AWK='{o="TP"; for(i=1;i<=NF;i++) if($i ~ /^(pose=|span_ms=|VKIsl[.]Terrain=|VKIsl[.]Sky=|VKIsl[.]Props=)/) o=o" "$i; print o}'
cap() {   # cap <mission> <bookmark stem> <arm> <tag> [extra env-declare...]
  local m=$1 b=$2 arm=$3 tag=$4; shift 4
  local x=""; [ $arm = old ] && x="--env-declare MC2_TERRAIN_SLANG=0"
  python3 scripts/run_visual_capture.py --mission $m --bookmarks tests/visual/bookmarks/$b.json --exe "$I/mc2" --classic-assets \
    --env-declare MC2_WIDTH=1920 --env-declare MC2_HEIGHT=1080 $x "$@" --out-dir "$O/${tag}_$arm" > "$O/${tag}_$arm.log" 2>&1 || { echo "capture $tag $arm failed"; rc=1; }
  grep -a "baked ground detail\|cooked detail normals" "$O/${tag}_$arm.log" | head -2
  grep -a -h 'VK_GPU_TRIS v1\] pose=so1\|VK_GPU_PASSES v1\] frame.*pose=so1' "$O/${tag}_$arm"/*capture.log 2>/dev/null | awk "$AWK" > "$O/${tag}_$arm.perf"
}
# look arms (vegetation off, as sheet 1)
for arm in new old; do
  cap a_0_1 terrain_bake_look_a01 $arm look_a_0_1 --env-declare MC2_VEGETATION_CARDS=0
  cap mc2_01 terrain_bake_look_mc01 $arm look_mc2_01 --env-declare MC2_VEGETATION_CARDS=0
done
# pulled-back / low angle, day (mc2_01) and night (mc2_10), full game look + GPU timestamps; two reps each for the cost table
for r in 1 2; do for arm in old new; do
  cap mc2_01 shade_once_1_mc2_01 $arm so1_mc2_01_r$r --env-declare MC2_VK_GPU_TIMESTAMPS=1 --env-declare MC2_DIAG_TAGS=VK_GPU_TRIS
  cap mc2_10 shade_once_1_mc2_10 $arm so1_mc2_10_r$r --env-declare MC2_VK_GPU_TIMESTAMPS=1 --env-declare MC2_DIAG_TAGS=VK_GPU_TRIS
done; done
# camera-move pairs (shimmer): close and low angle, 30 frames, 40 deg pan
for pose in low close; do for arm in old new; do
  x=""; [ $arm = old ] && x="--env-declare MC2_TERRAIN_SLANG=0"
  python3 scripts/run_frame_sequence.py --mission a_0_1 --bookmarks tests/visual/bookmarks/terrain_bake_seq_$pose.json --exe "$I/mc2" --classic-assets \
    --frames 30 --drot 40 --size 1920x1080 $x --out-dir "$O/seq_${pose}_$arm" > "$O/seq_${pose}_$arm.log" 2>&1 || { echo "seq $pose $arm failed"; rc=1; }
done; done
exit $rc

#!/bin/bash
# terrain-slang-bake-4: matched old/new look arms from ONE build (old = MC2_TERRAIN_SLANG=0 GLSL, new = Slang + r3 baked set), plus the so1 cost poses.
# Staged on the box: /workspace/terrain-bake-stage-r3 (baked ktx2, 10 layers) and /workspace/terrain-bake-stage (mat/, a01/).
set -u
I=${INSTALL:?}; O=${OUT:?}; S=/workspace/terrain-bake-stage; S2=${BAKE_STAGE:-/workspace/terrain-bake-stage-r3}
put() { mkdir -p "$2"; for f in "$1"/*.*; do [ -f "$f" ] && cp --remove-destination "$f" "$2/$(basename "$f")"; done; }
rm -rf "$I/data/terrain_layers/baked"; put $S2 "$I/data/terrain_layers/baked"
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
for arm in ${ARMS:-old new}; do
  cap a_0_1 terrain_bake_look_a01 $arm look_a_0_1 --env-declare MC2_VEGETATION_CARDS=0
  cap mc2_01 terrain_bake_look_mc01 $arm look_mc2_01 --env-declare MC2_VEGETATION_CARDS=0
done
for r in 1 2; do [ -n "${NOPERF:-}" ] && break; for arm in old new; do
  cap mc2_01 shade_once_1_mc2_01 $arm so1_mc2_01_r$r --env-declare MC2_VK_GPU_TIMESTAMPS=1 --env-declare MC2_DIAG_TAGS=VK_GPU_TRIS
  cap mc2_10 shade_once_1_mc2_10 $arm so1_mc2_10_r$r --env-declare MC2_VK_GPU_TIMESTAMPS=1 --env-declare MC2_DIAG_TAGS=VK_GPU_TRIS
done; done
if [ -n "${DBG7:-}" ]; then for arm in ${ARMS:-old new}; do   # N.L debug view on the a_0_1 poses
  cap a_0_1 terrain_bake_look_a01 $arm dbg7 --env-declare MC2_VEGETATION_CARDS=0 --env-declare MC2_SHADOW_DEBUG_MODE=7
done; fi
exit $rc

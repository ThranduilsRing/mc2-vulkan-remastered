#!/bin/bash
# terrain-slang-bake-1 look sheet on the box: old (MC2_TERRAIN_SLANG=0) vs new terrain shader at 1920x1080, vegetation off.
# Run as a gpu: row (needs $INSTALL and $OUT). Staged on the box at /workspace/terrain-bake-stage: *.ktx2 (release-input bake),
# mat/ (cooked mat0-5_normal.ktx2, absent from the box golden: without them the loader takes the TGA path and the baked set stays off),
# a01/ (the a_0_1 mission files from the owner's Exodus install; the box golden has no a_0_1).
set -u
I=${INSTALL:?}; O=${OUT:?}; S=/workspace/terrain-bake-stage
put() { mkdir -p "$2"; for f in "$1"/*.*; do [ -f "$f" ] && cp --remove-destination "$f" "$2/$(basename "$f")"; done; }   # new directory entries, never through a hardlink
put $S "$I/data/terrain_layers/baked"
put $S/mat "$I/data/textures"; put $S/a01/missions "$I/data/missions"; put $S/a01/textures "$I/data/textures"
rc=0
for pair in a_0_1:terrain_bake_look_a01 mc2_01:terrain_bake_look_mc01; do
  m=${pair%%:*}; b=${pair#*:}
  for arm in new old; do
    x=""; [ $arm = old ] && x="--env-declare MC2_TERRAIN_SLANG=0"
    python3 scripts/run_visual_capture.py --mission $m --bookmarks tests/visual/bookmarks/$b.json --exe "$I/mc2" --classic-assets \
      --env-declare MC2_WIDTH=1920 --env-declare MC2_HEIGHT=1080 --env-declare MC2_VEGETATION_CARDS=0 $x \
      --out-dir "$O/look_${m}_$arm" > "$O/look_${m}_$arm.log" 2>&1 || { echo "capture $m $arm failed"; rc=1; }
    grep -a "baked ground detail\|cooked detail normals" "$O/look_${m}_$arm.log" | head -2
  done
done
exit $rc

#!/bin/bash
# terrain-slang-bake-1 look sheet on the box: old (MC2_TERRAIN_SLANG=0) vs new terrain shader at 1920x1080, vegetation off.
# Run as a gpu: row (needs $INSTALL and $OUT). Baked data staged at /workspace/terrain-bake-stage (the release-input bake).
set -u
I=${INSTALL:?}; O=${OUT:?}
mkdir -p "$I/data/terrain_layers/baked"
for f in /workspace/terrain-bake-stage/*.ktx2; do cp --remove-destination "$f" "$I/data/terrain_layers/baked/$(basename "$f")"; done
rc=0
for pair in a_0_1:terrain_bake_look_a01 mc2_01:terrain_bake_look_mc01; do
  m=${pair%%:*}; b=${pair#*:}
  for arm in new old; do
    x=""; [ $arm = old ] && x="--env-declare MC2_TERRAIN_SLANG=0"
    python3 scripts/run_visual_capture.py --mission $m --bookmarks tests/visual/bookmarks/$b.json --exe "$I/mc2" --classic-assets \
      --env-declare MC2_WIDTH=1920 --env-declare MC2_HEIGHT=1080 --env-declare MC2_VEGETATION_CARDS=0 $x \
      --out-dir "$O/look_${m}_$arm" > "$O/look_${m}_$arm.log" 2>&1 || { echo "capture $m $arm failed"; rc=1; }
    grep -a "baked ground detail" "$O/look_${m}_$arm.log" | head -1
  done
done
exit $rc

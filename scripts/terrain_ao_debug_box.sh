#!/bin/bash
# terrain-slang-bake-3: albedo (6), sun N.L (7) and ground-AO multiplier (14) debug views, baked arm vs the Slang no-bake arm
# (no-bake == GLSL, mean|d| <= 0.006), a_0_1 poses, to find which term carries the dark-blotch mass the bake lost.
set -u
I=${INSTALL:?}; O=${OUT:?}; S=/workspace/terrain-bake-stage; S2=${BAKE_STAGE:-/workspace/terrain-bake-stage-r2}
put() { mkdir -p "$2"; for f in "$1"/*.*; do [ -f "$f" ] && cp --remove-destination "$f" "$2/$(basename "$f")"; done; }
put $S/mat "$I/data/textures"; put $S/a01/missions "$I/data/missions"; put $S/a01/textures "$I/data/textures"
rc=0
for arm in new old; do
  rm -rf "$I/data/terrain_layers/baked"; [ $arm = new ] && put $S2 "$I/data/terrain_layers/baked"
  for mode in ${MODES:-6 7 14}; do
    python3 scripts/run_visual_capture.py --mission a_0_1 --bookmarks tests/visual/bookmarks/terrain_bake_look_a01.json --exe "$I/mc2" --classic-assets \
      --env-declare MC2_WIDTH=1920 --env-declare MC2_HEIGHT=1080 --env-declare MC2_VEGETATION_CARDS=0 --env-declare MC2_SHADOW_DEBUG_MODE=$mode \
      --out-dir "$O/dbg${mode}_$arm" > "$O/dbg${mode}_$arm.log" 2>&1 || { echo "capture dbg$mode $arm failed"; rc=1; }
  done
done
exit $rc

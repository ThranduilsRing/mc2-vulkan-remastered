#!/bin/bash
# terrain-slang-bake-2: detail-normal field (debug view 10 = dN, 13 = dN relative to macro) old vs new on the close/low poses, to compare the slope energy directly.
set -u
I=${INSTALL:?}; O=${OUT:?}; S=/workspace/terrain-bake-stage; S2=${BAKE_STAGE:-/workspace/terrain-bake-stage-r2}
put() { mkdir -p "$2"; for f in "$1"/*.*; do [ -f "$f" ] && cp --remove-destination "$f" "$2/$(basename "$f")"; done; }
rm -rf "$I/data/terrain_layers/baked"; put $S2 "$I/data/terrain_layers/baked"
put $S/mat "$I/data/textures"; put $S/a01/missions "$I/data/missions"; put $S/a01/textures "$I/data/textures"
rc=0
for mode in 10 13; do for arm in new old; do
  x=""; [ $arm = old ] && x="--env-declare MC2_TERRAIN_SLANG=0"
  python3 scripts/run_visual_capture.py --mission a_0_1 --bookmarks tests/visual/bookmarks/terrain_bake_look_a01.json --exe "$I/mc2" --classic-assets \
    --env-declare MC2_WIDTH=1920 --env-declare MC2_HEIGHT=1080 --env-declare MC2_VEGETATION_CARDS=0 --env-declare MC2_SHADOW_DEBUG_MODE=$mode $x \
    --out-dir "$O/dbg${mode}_$arm" > "$O/dbg${mode}_$arm.log" 2>&1 || { echo "capture dbg$mode $arm failed"; rc=1; }
done; done
exit $rc

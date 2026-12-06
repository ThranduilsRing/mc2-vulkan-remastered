#!/bin/bash
# terrain-slang-bake-3: new-arm look captures (a_0_1 + mc2_01 poses) plus the N.L debug view (7) from the r3 baked set. Old arms: earlier runs.
set -u
export BAKE_STAGE=${BAKE_STAGE:-/workspace/terrain-bake-stage-r3}
I=${INSTALL:?}; O=${OUT:?}; S=/workspace/terrain-bake-stage
put() { mkdir -p "$2"; for f in "$1"/*.*; do [ -f "$f" ] && cp --remove-destination "$f" "$2/$(basename "$f")"; done; }
rm -rf "$I/data/terrain_layers/baked"; put $BAKE_STAGE "$I/data/terrain_layers/baked"
put $S/mat "$I/data/textures"; put $S/a01/missions "$I/data/missions"; put $S/a01/textures "$I/data/textures"
rc=0
for pair in a_0_1:terrain_bake_look_a01 mc2_01:terrain_bake_look_mc01; do
  m=${pair%%:*}; b=${pair#*:}
  python3 scripts/run_visual_capture.py --mission $m --bookmarks tests/visual/bookmarks/$b.json --exe "$I/mc2" --classic-assets \
    --env-declare MC2_WIDTH=1920 --env-declare MC2_HEIGHT=1080 --env-declare MC2_VEGETATION_CARDS=0 --out-dir "$O/look_${m}_new" > "$O/look_${m}_new.log" 2>&1 || { echo "capture $m failed"; rc=1; }
done
python3 scripts/run_visual_capture.py --mission a_0_1 --bookmarks tests/visual/bookmarks/terrain_bake_look_a01.json --exe "$I/mc2" --classic-assets \
  --env-declare MC2_WIDTH=1920 --env-declare MC2_HEIGHT=1080 --env-declare MC2_VEGETATION_CARDS=0 --env-declare MC2_SHADOW_DEBUG_MODE=7 \
  --out-dir "$O/dbg7_new" > "$O/dbg7_new.log" 2>&1 || { echo "capture dbg7 failed"; rc=1; }
exit $rc

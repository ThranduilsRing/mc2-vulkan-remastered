#!/bin/bash
# terrain-slang-bake-2: new-arm-only look captures (a_0_1 + mc2_01 look poses, vegetation off) after a bake/shader tweak; old arm = the r2 run.
set -u
I=${INSTALL:?}; O=${OUT:?}; S=/workspace/terrain-bake-stage; S2=${BAKE_STAGE:-/workspace/terrain-bake-stage-r2}
put() { mkdir -p "$2"; for f in "$1"/*.*; do [ -f "$f" ] && cp --remove-destination "$f" "$2/$(basename "$f")"; done; }
rm -rf "$I/data/terrain_layers/baked"; put $S2 "$I/data/terrain_layers/baked"
put $S/mat "$I/data/textures"; put $S/a01/missions "$I/data/missions"; put $S/a01/textures "$I/data/textures"
rc=0
for pair in a_0_1:terrain_bake_look_a01 mc2_01:terrain_bake_look_mc01; do
  m=${pair%%:*}; b=${pair#*:}
  python3 scripts/run_visual_capture.py --mission $m --bookmarks tests/visual/bookmarks/$b.json --exe "$I/mc2" --classic-assets \
    --env-declare MC2_WIDTH=1920 --env-declare MC2_HEIGHT=1080 --env-declare MC2_VEGETATION_CARDS=0 --out-dir "$O/look_${m}_new" > "$O/look_${m}_new.log" 2>&1 || { echo "capture $m failed"; rc=1; }
done
exit $rc

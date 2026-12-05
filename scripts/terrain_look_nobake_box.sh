#!/bin/bash
# terrain-slang-bake-1: third arm for the look sheet. Slang terrain shader with the baked set DISABLED (loader keeps the old taps),
# to tell a Slang-port difference from a bake difference. Same staging as terrain_look_sheet_box.sh.
set -u
I=${INSTALL:?}; O=${OUT:?}; S=/workspace/terrain-bake-stage
put() { mkdir -p "$2"; for f in "$1"/*.*; do [ -f "$f" ] && cp --remove-destination "$f" "$2/$(basename "$f")"; done; }
rm -rf "$I/data/terrain_layers/baked"
put $S/mat "$I/data/textures"; put $S/a01/missions "$I/data/missions"; put $S/a01/textures "$I/data/textures"
rc=0
python3 scripts/run_visual_capture.py --mission a_0_1 --bookmarks tests/visual/bookmarks/terrain_bake_look_a01.json --exe "$I/mc2" --classic-assets \
  --env-declare MC2_WIDTH=1920 --env-declare MC2_HEIGHT=1080 --env-declare MC2_VEGETATION_CARDS=0 \
  --out-dir "$O/look_a_0_1_slangnobake" > "$O/look_a_0_1_slangnobake.log" 2>&1 || { echo "capture failed"; rc=1; }
grep -a "baked ground detail" "$O/look_a_0_1_slangnobake.log" | head -1
exit $rc

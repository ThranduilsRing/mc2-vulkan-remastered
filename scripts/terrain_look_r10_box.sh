#!/bin/bash
# terrain-slang-bake-10: look captures for one ladder arm on the box (1080p, perf-floor-2 poses + close low-angle).
# Row: gpu:ARM=<name> OPTS=<MC2_OPTIONS_OVERRIDE value or empty> [GLSL=1] bash scripts/terrain_look_r9_box.sh
# Output: $OUT/<arm>_<mission>/ (png per bookmark) and <arm>.perf lines (terrain ms per pose from the capture logs).
set -u
I=${INSTALL:?}; O=${OUT:?}; arm=${ARM:?}
x=""
[ -n "${OPTS:-}" ] && x="$x --env-declare MC2_OPTIONS_OVERRIDE=$OPTS"
[ "${GLSL:-0}" = 1 ] && x="$x --env-declare MC2_TERRAIN_SLANG=0"
rc=0
for m in mc2_01 mc2_24 mc2_10; do
  python3 scripts/run_visual_capture.py --mission $m --bookmarks tests/visual/bookmarks/terrain_bake10_$m.json --exe "$I/mc2" --classic-assets \
    --env-declare MC2_WIDTH=1920 --env-declare MC2_HEIGHT=1080 --env-declare MC2_VEGETATION_CARDS=0 $x --out-dir "$O/${arm}_$m" > "$O/${arm}_$m.log" 2>&1 || { echo "capture $m $arm failed"; rc=1; }
  grep -a "baked ground detail" "$O/${arm}_$m.log" | head -1
done
exit $rc

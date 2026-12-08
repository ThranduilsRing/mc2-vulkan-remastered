#!/bin/bash
# terrain-slang-bake-11: terrain ladder / TerrainLowKeep arms in ONE box row (the per-arm rows hit the 5-row launch limit).
# Row: gpu:REP=<n> ARMS="glsl L63 L0 bq1 k64" bash scripts/terrain_arms_r11_box.sh
# Arm: glsl (GLSL terrain), L63 (default), L0 (TerrainLadder=0), L31, bq1 (BaseQuality=1), k<N> (BaseQuality=1 + TerrainLowKeep=N).
# Output: $OUT/<arm>_r<REP>.json (box_gpu_passes) per arm; a failed arm is logged and the loop continues.
set -u
I=${INSTALL:?}; O=${OUT:?}; rep=${REP:?}
POSES="--pose mc2_01=lowwide=2453.333,-1984.0001,-176.75,5.0,2599.0798@60 --pose mc2_01=closelow=2496,-1941,30,15,150@60 --pose mc2_24=tactical=-763,2652,20,42,1800@60 --pose mc2_10=runwaylow=3746.5864,5151.1533,-80,20,450@60"
rc=0
for arm in ${ARMS:?}; do
  ov=""; extra=""
  case $arm in
    glsl) extra="MC2_TERRAIN_SLANG=0";;
    L63) ;;
    L*) ov="TerrainLadder=${arm#L}";;
    bq1) ov="BaseQuality=1";;
    k*) ov="BaseQuality=1,TerrainLowKeep=${arm#k}";;
  esac
  echo "== arm $arm r$rep $(date +%T)"
  env PF_SETTLE=150 PF_SKIP=0 PF_RES=1920x1080 ${ov:+MC2_OPTIONS_OVERRIDE=$ov} $extra \
    python3 tools/box_gpu_passes.py run --install "$I" --out "$O" --name "${arm}_r$rep" --duration 30 --floor 1 $POSES || { echo "ARM FAILED $arm r$rep"; rc=1; }
done
exit $rc

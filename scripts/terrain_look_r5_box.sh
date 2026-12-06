#!/bin/bash
# terrain-slang-bake-5: merge-readiness proofs from ONE build. Arms: old = MC2_TERRAIN_SLANG=0 (GLSL), new = Slang + final baked set,
# nobake = Slang with the baked dir removed (fallback proof). MODE=proof (stills, night, shore, cliff, pans, fallback) or MODE=cost (so1 poses x REPS).
# Staged on the box: /workspace/terrain-bake-stage-r3 (baked ktx2, 10 layers) and /workspace/terrain-bake-stage (mat/, a01/).
set -u
I=${INSTALL:?}; O=${OUT:?}; S=/workspace/terrain-bake-stage; S2=${BAKE_STAGE:-/workspace/terrain-bake-stage-r3}
put() { mkdir -p "$2"; for f in "$1"/*.*; do [ -f "$f" ] && cp --remove-destination "$f" "$2/$(basename "$f")"; done; }
put $S/mat "$I/data/textures"; put $S/a01/missions "$I/data/missions"; put $S/a01/textures "$I/data/textures"
(cd $S2 && sha256sum -c sha256sums.txt > "$O/stage_sha_check.txt" 2>&1; echo "stage sha rc=$?" >> "$O/stage_sha_check.txt")
du -sb $S2 > "$O/stage_bytes.txt"
rc=0
setbaked() { rm -rf "$I/data/terrain_layers/baked"; [ "$1" = nobake ] || put $S2 "$I/data/terrain_layers/baked"; }
AWK='{o="TP"; for(i=1;i<=NF;i++) if($i ~ /^(pose=|span_ms=|VKIsl[.]Terrain=|VKIsl[.]Sky=|VKIsl[.]Props=)/) o=o" "$i; print o}'
cap() {   # cap <mission> <bookmark stem> <arm> <tag> <WxH> [extra env-declare...]
  local m=$1 b=$2 arm=$3 tag=$4 res=$5; shift 5
  local x=""; [ $arm = old ] && x="--env-declare MC2_TERRAIN_SLANG=0"
  python3 scripts/run_visual_capture.py --mission $m --bookmarks tests/visual/bookmarks/$b.json --exe "$I/mc2" --classic-assets \
    --env-declare MC2_WIDTH=${res%x*} --env-declare MC2_HEIGHT=${res#*x} $x "$@" --out-dir "$O/${tag}_$arm" > "$O/${tag}_$arm.log" 2>&1 || { echo "capture $tag $arm failed"; rc=1; }
  grep -a "baked ground detail" "$O/${tag}_$arm.log" | head -1
  grep -a -h 'VK_GPU_TRIS v1\] pose=so1\|VK_GPU_PASSES v1\] frame.*pose=so1' "$O/${tag}_$arm"/*capture.log 2>/dev/null | awk "$AWK" > "$O/${tag}_$arm.perf"
}
seqcap() {   # seqcap <mission> <bookmark stem> <arm> <tag>
  local x=""; [ $3 = old ] && x="--env-declare MC2_TERRAIN_SLANG=0"
  python3 scripts/run_frame_sequence.py --mission $1 --bookmarks tests/visual/bookmarks/$2.json --exe "$I/mc2" --classic-assets \
    --frames 30 --drot 40 --size 1920x1080 $x --out-dir "$O/seq_$4_$3" > "$O/seq_$4_$3.log" 2>&1 || { echo "seq $4 $3 failed"; rc=1; }
}
if [ "${MODE:-proof}" = proof ]; then   # one row per STEP/ARM: gpu rows are capped at 30 min each
  arm=${ARM:-new}
  case ${STEP:-stills} in
  stills)
    setbaked $arm
    cap mc2_10 shade_once_1_mc2_10 $arm night 2560x1440 --env-declare MC2_VEGETATION_CARDS=0
    cap mc2_01 mc2_01_shoreline $arm shore 2560x1440 --env-declare MC2_VEGETATION_CARDS=0
    cap a_0_1 terrain_bake_look_a01 $arm cliff 2560x1440 --env-declare MC2_VEGETATION_CARDS=0;;
  pans)
    setbaked $arm
    seqcap a_0_1 terrain_bake_seq_low $arm low
    seqcap mc2_10 terrain_bake_seq_night $arm night;;
  fallback)   # Slang shader, no baked set on the install, vs the GLSL old arm
    setbaked nobake
    cap mc2_01 terrain_bake_look_mc01 nobake fallback 1920x1080 --env-declare MC2_VEGETATION_CARDS=0
    cap mc2_01 terrain_bake_look_mc01 old fallback 1920x1080 --env-declare MC2_VEGETATION_CARDS=0
    grep -a -c -i "error\|warn\|fail" "$O/fallback_nobake.log" "$O/fallback_old.log" > "$O/fallback_logcounts.txt";;
  cement)   # airport apron/runway: old (GLSL) vs Slang no-bake vs Slang + baked
    for arm in old nobake new; do
      setbaked $arm
      cap mc2_01 terrain_bake_cement_mc01 $arm cem01 1920x1080 --env-declare MC2_VEGETATION_CARDS=0
      cap mc2_10 terrain_bake_cement_mc10 $arm cem10 1920x1080 --env-declare MC2_VEGETATION_CARDS=0
    done;;
  full)   # merge-B proof: one arm (ARM=old|nobake|new) over airport, runway, shoreline, grass/dirt look, cliff
    setbaked $arm
    cap mc2_01 terrain_bake_cement_mc01 $arm cem01 1920x1080 --env-declare MC2_VEGETATION_CARDS=0
    cap mc2_10 terrain_bake_cement_mc10 $arm cem10 1920x1080 --env-declare MC2_VEGETATION_CARDS=0
    cap mc2_01 mc2_01_shoreline $arm shore 1920x1080 --env-declare MC2_VEGETATION_CARDS=0
    cap mc2_01 terrain_bake_look_mc01 $arm look01 1920x1080 --env-declare MC2_VEGETATION_CARDS=0
    cap a_0_1 terrain_bake_look_a01 $arm cliff 1920x1080 --env-declare MC2_VEGETATION_CARDS=0;;
  shoreab)   # shoreline old vs Slang no-bake
    setbaked nobake
    cap mc2_01 mc2_01_shoreline nobake shore 1920x1080 --env-declare MC2_VEGETATION_CARDS=0
    cap mc2_01 mc2_01_shoreline old shore 1920x1080 --env-declare MC2_VEGETATION_CARDS=0;;
  dbgcem)   # cement debug views 15 (pureConcrete,cementHit,useCement) and 16 (word valid,transition,ownAlpha), Slang no-bake
    setbaked nobake
    for m in 15 16; do
      cap mc2_01 terrain_bake_cement_mc01 nobake dbg$m 1920x1080 --env-declare MC2_VEGETATION_CARDS=0 --env-declare MC2_SHADOW_DEBUG_MODE=$m
    done;;
  esac
else
  for r in ${RS:-1}; do for arm in old new; do
    setbaked $arm
    cap mc2_01 shade_once_1_mc2_01 $arm so1d_r$r 1920x1080 --env-declare MC2_VK_GPU_TIMESTAMPS=1 --env-declare MC2_DIAG_TAGS=VK_GPU_TRIS
    cap mc2_10 shade_once_1_mc2_10 $arm so1n_r$r 1920x1080 --env-declare MC2_VK_GPU_TIMESTAMPS=1 --env-declare MC2_DIAG_TAGS=VK_GPU_TRIS
  done; done
fi
exit $rc

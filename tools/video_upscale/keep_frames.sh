#!/bin/bash
# Hard-link a frame range of a clip's SeedVR2 output (work/<clip>/sr/in/in_NNNNNN.png) into keep/<clip>/ as it appears, so the
# batch's cleanup (rmtree of work/<clip>) does not destroy frames needed for later compositing (CINEMA1 map re-lettering).
# usage: keep_frames.sh <clip> <first_idx0> <last_idx0>    (0-based frame indices)
C=$1; A=$2; B=$3; R=/workspace/vu1; mkdir -p $R/keep/$C
while :; do
  for f in $R/work/$C/sr/in/in_*.png; do
    [ -e "$f" ] || continue
    n=$(basename $f .png); i=$((10#${n#in_}))
    [ $i -ge $A ] && [ $i -le $B ] && [ ! -e $R/keep/$C/$n.png ] && ln $f $R/keep/$C/$n.png
  done
  [ $(ls $R/keep/$C | wc -l) -ge $((B-A+1)) ] && break
  sleep 30
done
echo keep_done $(ls $R/keep/$C | wc -l)

#!/bin/sh
# Encode the sample outputs of the given models (VP9 crf24 + Opus) with the source audio of the same 3 s window.
# usage: encode_samples.sh <model> ...   (run in /workspace/vu1)
M=src/data/movies
ss() { case $1 in MSFT) echo 4;; CINEMA1) echo 40;; NODE_13) echo 12;; CLAYMOR1) echo 1;; CHOICE_1) echo 8;; darkrainintro) echo 10;; esac; }
for m in "$@"; do for c in $(ls seg); do
  mkdir -p samples/$m; src=$(ls $M/$c.* | head -1)
  if [ $m = seedvr2 ]; then d=out/seedvr2/$c/$c.in; fmt="$c.in_%06d.png"; START=0; else d=out/$m/$c; fmt="%04d.png"; START=1; fi
  START=$START sh encode_clip.sh $d "$fmt" $src $(ss $c) 3 15 samples/$m/$c.webm 24
  ls -l samples/$m/$c.webm | awk '{print $5, $9}'
done; done

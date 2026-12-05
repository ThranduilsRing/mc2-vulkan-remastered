#!/bin/sh
# Decode a 3 s lossless PNG segment of each sample clip: make_segments.sh <movies_dir> <out_dir>
M=$1; O=$2
seg() { n=$1; ss=$2; f=$(ls $M/$n.* | head -1); mkdir -p $O/$n; ffmpeg -v error -y -ss $ss -i "$f" -t 3 -fps_mode passthrough $O/$n/%04d.png; echo $n $(ls $O/$n | wc -l); }
seg MSFT 4
seg CINEMA1 40
seg NODE_13 12
seg CLAYMOR1 1
seg CHOICE_1 8
seg darkrainintro 10

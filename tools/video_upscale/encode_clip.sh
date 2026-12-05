#!/bin/sh
# Encode a frame directory (+ the source's audio) to VP9/Opus WebM. usage: encode_clip.sh <frames_dir> <glob_fmt e.g. %04d.png> <src_media|-> <ss> <t> <fps> <out.webm> [crf]
D=$1; FMT=$2; SRC=$3; SS=$4; T=$5; FPS=$6; OUT=$7; CRF=${8:-24}
if [ "$SRC" = "-" ]; then
  ffmpeg -v error -y -framerate $FPS -start_number ${START:-1} -i $D/$FMT -c:v libvpx-vp9 -crf $CRF -b:v 0 -row-mt 1 -deadline good -cpu-used 2 -pix_fmt yuv420p -an $OUT
else
  ffmpeg -v error -y -framerate $FPS -start_number ${START:-1} -i $D/$FMT -ss $SS -t $T -i $SRC -map 0:v -map 1:a? -c:v libvpx-vp9 -crf $CRF -b:v 0 -row-mt 1 -deadline good -cpu-used 2 -pix_fmt yuv420p -c:a libopus -b:a 96k -shortest $OUT
fi

#!/bin/sh
# SeedVR2 7B (fp8 mixed) 4x on the sample segments (as lossless FFV1 video so it gets temporal context), 8 GB card with block swap.
# usage: run_seedvr2_samples.sh <gpu> <seg_dir> <out_dir> [dit_model]
GPU=$1; SEG=$2; OUT=$3; DIT=${4:-seedvr2_ema_7b_fp8_e4m3fn_mixed_block35_fp16.safetensors}
cd /workspace/vu1/seedvr2
for n in $(ls $SEG); do
  H=$(ffprobe -v error -show_entries stream=height -of csv=p=0 $SEG/$n/0001.png | head -1 | awk '{print $1*4}')
  mkdir -p $OUT/$n; ffmpeg -v error -y -framerate 15 -i $SEG/$n/%04d.png -c:v ffv1 $OUT/$n.in.mkv
  /usr/bin/time -f "$n %e s" nice -n 10 /workspace/vu1/venv/bin/python inference_cli.py $OUT/$n.in.mkv --output $OUT/$n --output_format png --cuda_device $GPU \
    --dit_model $DIT --model_dir /workspace/vu1/models/seedvr2 \
    --resolution $H --batch_size 5 --seed 42 --blocks_to_swap 24 --swap_io_components --dit_offload_device cpu --vae_offload_device cpu \
    --vae_encode_tiled --vae_encode_tile_size 512 --vae_encode_tile_overlap 64 --vae_decode_tiled --vae_decode_tile_size 512 --vae_decode_tile_overlap 64 --color_correction lab --cache_dit --cache_vae > $OUT/$n.log 2>&1
  echo done $n; tail -1 $OUT/$n.log
done

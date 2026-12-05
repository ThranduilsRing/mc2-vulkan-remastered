#!/usr/bin/env python3
"""4x video super-resolution of a PNG frame directory with Kandinsky 6.0 VSR 2.0 (distilled 2-step, MIT), bf16, model CPU offload (8 GB card).
usage: kandinsky_frames.py <in_dir> <out_dir> [--gpu N] [--seed 1137] [--scale 4]
Whole clip in one call (the pipeline tiles internally); clips longer than ~361 frames must be chunked by the caller with overlap."""
import argparse, time
from pathlib import Path
import torch
from PIL import Image
from diffusers import Kandinsky6SRPipeline

ap = argparse.ArgumentParser()
ap.add_argument("inp"); ap.add_argument("out")
ap.add_argument("--gpu", type=int, default=0); ap.add_argument("--seed", type=int, default=1137)
ap.add_argument("--scale", type=float, default=4); ap.add_argument("--max_frames", type=int, default=361)
a = ap.parse_args()
torch.cuda.set_device(a.gpu)
pipe = Kandinsky6SRPipeline.from_pretrained("/workspace/vu1/models/kandinsky", torch_dtype=torch.bfloat16)
# the bank holds an x2 and an x4 latent upscaler (3.65B together); only one is used per run and the pair does not fit an 8 GB card
bank = pipe.latent_upscaler
bank._models[list(bank.config.scales).index(2 if a.scale == 2.25 else int(a.scale)) ^ 1] = torch.nn.Identity()
pipe.enable_model_cpu_offload(gpu_id=a.gpu)
pipe.transformer.set_attention_backend("flex")  # memory-flat block-mask attention; the default path OOMs 8 GB
torch._inductor.config.max_autotune = True
pipe.transformer.compile_repeated_blocks(fullgraph=True)  # flex attention is only memory-flat once compiled
fs = sorted(Path(a.inp).glob("*.png"))
video = [Image.open(f).convert("RGB") for f in fs][:a.max_frames]; fs = fs[:a.max_frames]
t0 = time.time()
res = pipe(video=video, resolution_scale=a.scale, num_inference_steps=2, generator=torch.Generator("cuda").manual_seed(a.seed))
frames = res.frames[0]
out = Path(a.out); out.mkdir(parents=True, exist_ok=True)
for f, im in zip(fs, frames):
    (im if isinstance(im, Image.Image) else Image.fromarray(im)).save(out / f.name)
print(f"kandinsky: in={len(fs)} out={len(frames)} size={frames[0].size} {time.time()-t0:.1f}s peak_vram={torch.cuda.max_memory_allocated()/2**30:.1f}GiB")

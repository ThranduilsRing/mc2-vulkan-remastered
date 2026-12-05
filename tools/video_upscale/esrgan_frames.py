#!/usr/bin/env python3
"""4x upscale a directory of PNG frames with a Real-ESRGAN-family model (spandrel loader), fp16, deterministic.
usage: esrgan_frames.py <model> <in_dir> <out_dir> [--dn 0..1] [--gpu N]
model: general (realesr-general-x4v3; --dn blends with the wdn weights: 1.0 = general, 0.0 = wdn),
       x4plus (RealESRGAN_x4plus), anime (realesr-animevideov3)"""
import argparse, sys, time
from pathlib import Path
import numpy as np, torch
from PIL import Image
from spandrel import ModelLoader

M = Path("/workspace/vu1/models")
FILES = {"general": "realesr-general-x4v3.pth", "x4plus": "RealESRGAN_x4plus.pth", "anime": "realesr-animevideov3.pth"}

def load(model, dn, dev):
    sd = torch.load(M / FILES[model], map_location="cpu", weights_only=True)
    if model == "general" and dn < 1.0:
        wd = torch.load(M / "realesr-general-wdn-x4v3.pth", map_location="cpu", weights_only=True)
        sd = {"params": {k: dn * v + (1 - dn) * wd["params"][k] for k, v in sd["params"].items()}}
    m = ModelLoader().load_from_state_dict(sd.get("params_ema", sd.get("params", sd))).to(dev).eval().half()
    return m

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("model"); ap.add_argument("inp"); ap.add_argument("out")
    ap.add_argument("--dn", type=float, default=1.0); ap.add_argument("--gpu", type=int, default=0)
    a = ap.parse_args()
    torch.backends.cudnn.deterministic = True; torch.backends.cudnn.benchmark = False
    dev = torch.device(f"cuda:{a.gpu}")
    net = load(a.model, a.dn, dev)
    out = Path(a.out); out.mkdir(parents=True, exist_ok=True)
    fs = sorted(Path(a.inp).glob("*.png")); t0 = time.time()
    with torch.inference_mode():
        for f in fs:
            x = torch.from_numpy(np.asarray(Image.open(f).convert("RGB"))).to(dev).permute(2, 0, 1)[None].half() / 255
            y = net(x).clamp(0, 1)[0].permute(1, 2, 0).mul(255).round().byte().cpu().numpy()
            Image.fromarray(y).save(out / f.name)
    print(f"{a.model} dn={a.dn}: {len(fs)} frames in {time.time()-t0:.1f}s")
main()

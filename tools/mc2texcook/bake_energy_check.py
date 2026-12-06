"""Slope energy of the baked composite (L + D + fine tap) against the old shader's composite (hex base tap + 0.6 macro + 0.8 fine), per material.

Both are evaluated in the baker's own float domain at the L grid, so a difference is the band split / blend, not the encoder or the GPU.
    python tools/mc2texcook/bake_energy_check.py --data DIR [--size 2048] [--only dirt]
"""
import argparse
import hashlib
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bake_terrain_detail as B  # noqa: E402


def rms(x):
    return float(np.sqrt((x ** 2).mean()))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", required=True)
    ap.add_argument("--size", type=int, default=2048)
    ap.add_argument("--only", default="dirt,grass")
    a = ap.parse_args()
    for name in a.only.split(","):
        cfg = B.MATERIALS[name]
        src = B.read_ktx2_l0(Path(a.data) / cfg["src"])
        seed = int(hashlib.sha1(name.encode()).hexdigest()[:8], 16)
        d = B.source_d(src)
        L = B.make_L(name, cfg, src, a.size, seed)[..., 0:2]
        full = B.bake_taps(B.pyramid_of(d), a.size, B.Lattice(B.P_L, 5), ((1.0, 0.0), (0.0, 1.0)), seed)[..., 0:2]
        m = np.array(cfg["macro"], np.float32) / B.P_L
        macro = B.bake_taps(B.pyramid_of(d), a.size, B.Lattice(B.P_L, 2), m.tolist(), seed + 7)[..., 0:2]
        old = full + 0.6 * macro
        D = B.make_D(name, cfg, src, a.size, seed)[..., 0:2]
        new = L + D
        print(f"{name}: old base rms {rms(full):.4f}  old macro*0.6 {rms(0.6 * macro):.4f}  old composite {rms(old):.4f} | "
              f"new L {rms(L):.4f}  D {rms(D):.4f}  L+D {rms(new):.4f}  ratio new/old {rms(new) / rms(old):.3f}", flush=True)


if __name__ == "__main__":
    main()

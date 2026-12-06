"""Block-encode the baked terrain-detail PNGs (bake_terrain_detail.py --raw) to KTX2 BC7, full quality, in parallel.

WHAT: L layers get an area-filtered mip chain of their own image. D layers keep the 4096 upsample only as mip 0; mips 1.. are the
area pyramid of the NATIVE 2048 band (the same chain the old source array's GPU mips had), so a grazing or distant tap sees the same
filtered texels as before instead of an extra [1 2 1] blur from the 2x upsample.
WHY: BC7 blocks are independent, so a level is cut into row strips that texconv encodes in parallel (one 4096^2 level is ~40 CPU-min
single-threaded at full quality).

    py -3 tools/mc2texcook/encode_baked_levels.py RAW_DIR OUT_DIR [--workers N] [--quick] [names...]
"""
import argparse
import hashlib
import json
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.content_pipeline import texcook  # noqa: E402

LAYERS = ["grass_L", "dirt_L", "rock_L", "forest_L", "grass_D", "dirt_D", "rock_D", "forest_D", "grass_F", "dirt_F"]
STRIP_ROWS = 128


def read_rgba(path):
    return cv2.imread(str(path), cv2.IMREAD_UNCHANGED)[..., [2, 1, 0, 3]].copy()


def pyramid(img):
    lv = [img]
    while lv[-1].shape[0] > 1:
        n = lv[-1].shape[0] // 2
        lv.append(cv2.resize(lv[-1], (n, n), interpolation=cv2.INTER_AREA))
    return lv


def apply_gain(level, g):
    """Scale the stored slope (R, G about 0.5) by g; AO and height untouched."""
    out = level.astype(np.float32)
    out[..., :2] = np.clip(0.5 * 255.0 + (out[..., :2] - 127.5) * g, 0, 255)
    return np.round(out).astype(np.uint8)


def levels_for(raw, name, extra=1.0):
    top = read_rgba(raw / f"{name}.png")
    if not name.endswith("_L") and (raw / f"{name}_nat.png").is_file():
        lv = [top] + pyramid(read_rgba(raw / f"{name}_nat.png"))
        gj = raw / f"{name}_gain.json"
        if gj.is_file():   # D only: restore the slope energy lost by splitting the bands (bake_terrain_detail.d_energy_gains)
            g = json.loads(gj.read_text())
            lv = [apply_gain(l, g[min(max(i - 1, 0), len(g) - 1)]) for i, l in enumerate(lv)]
        if extra != 1.0:   # measured residual on the final frames (fine luminance bands -12..-20% vs the old taps)
            lv = [apply_gain(l, extra) for l in lv]
        return lv
    return pyramid(top)


def encode_level(pool, level, quick, tmp):
    h = level.shape[0]
    if h < 2 * STRIP_ROWS:
        return [pool.submit(texcook._texconv_level, level, "BC7_UNORM", tmp / f"s{id(level)}", quick)]
    futs = []
    for i, y in enumerate(range(0, h, STRIP_ROWS)):
        d = tmp / f"s{id(level)}_{i}"
        d.mkdir(parents=True, exist_ok=True)
        futs.append(pool.submit(texcook._texconv_level, np.ascontiguousarray(level[y:y + STRIP_ROWS]), "BC7_UNORM", d, quick))
    return futs


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("raw")
    ap.add_argument("out")
    ap.add_argument("names", nargs="*")
    ap.add_argument("--workers", type=int, default=8)
    ap.add_argument("--quick", action="store_true")
    ap.add_argument("--extra-gain", type=float, default=1.0, help="extra slope gain on D and F layers")
    a = ap.parse_args()
    raw, out = Path(a.raw), Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    for name in a.names or LAYERS:
        t0 = time.time()
        lv = levels_for(raw, name, a.extra_gain)
        with tempfile.TemporaryDirectory(prefix="mc2bake-") as td, ThreadPoolExecutor(a.workers) as pool:
            tmp = Path(td)
            for k, level in enumerate(lv):
                (tmp / f"s{id(level)}").mkdir(exist_ok=True)
            futs = [encode_level(pool, level, a.quick, tmp) for level in lv]
            blocks = [b"".join(f.result() for f in fl) for fl in futs]
        data = texcook.write_ktx2(texcook.VK_BC7_UNORM, lv[0].shape[1], lv[0].shape[0], blocks)
        (out / f"{name}.ktx2").write_bytes(data)
        print(name, lv[0].shape, len(lv), "levels", len(data), hashlib.sha256(data).hexdigest(), "%.0fs" % (time.time() - t0), flush=True)


if __name__ == "__main__":
    main()

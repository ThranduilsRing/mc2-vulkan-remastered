#!/usr/bin/env python3
"""veg_quickload_pixels - does a quickloaded frame show the same forest as a fresh-load frame at the same pose?

WHAT: captures a bookmark file twice with scripts/run_visual_capture.py (same exe): a control, and a run that quicksaves at tick 1000 and
quickloads at 1100; both capture at frame 1500. Per pose it prints the mean absolute difference and the pixel count of the difference
after a 5x5 erosion (area loss counts, dithered-edge speckle does not). Exit 0 if every pose is at most --max-px.
WHY: a quickload used to skip the forest bake, which changes tree shading (flags 8..31 of the recipes).

  py -3 tools/visual_verify/veg_quickload_pixels.py --mission mc2_01 --bookmarks tests/visual/bookmarks/mc2_01_veg.json --exe EXE --out-dir DIR
"""
from __future__ import annotations

import argparse
import glob
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import console_child  # noqa: E402
from quickload_cement_check import diff_px, _open  # noqa: E402


def capture(a, out: str, load: bool) -> int:
    cmd = [sys.executable, os.path.join(ROOT, "scripts", "run_visual_capture.py"), "--mission", a.mission, "--bookmarks", a.bookmarks,
           "--out-dir", out, "--trigger-frame", "1500", "--duration", "150", "--no-kill", "--env-declare", "MC2_SAVE_DIR=" + os.path.abspath(os.path.join(out, "savegame"))]
    if a.exe:
        cmd += ["--exe", a.exe]
    for kv in a.env:
        cmd += ["--env-declare", kv]
    if load:
        cmd += ["--env-declare", "MC2_BOOT_QUICKSAVE_AT=1000", "--env-declare", "MC2_BOOT_QUICKLOAD_AT=1100"]
    return subprocess.run(cmd, cwd=ROOT, **console_child.child_kwargs()).returncode  # background-launch: allow runs run_visual_capture.py, which launches the game through the harness


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--mission", required=True)
    ap.add_argument("--bookmarks", required=True)
    ap.add_argument("--exe", default="")
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--env", action="append", default=[], metavar="K=V", help="extra env for both captures (e.g. MC2_SMOKE_FREEZE_ANIM=1 holds tree sway)")
    ap.add_argument("--max-px", type=int, default=2000)
    a = ap.parse_args()
    dirs = {name: os.path.join(a.out_dir, name) for name in ("control", "quickload")}
    for name, load in (("control", False), ("quickload", True)):
        rc = capture(a, dirs[name], load)
        print(f"{name} capture rc={rc}")
    from PIL import ImageChops
    ctl = {os.path.basename(p): p for p in glob.glob(os.path.join(dirs["control"], "**", "*.png"), recursive=True)}
    ok = bool(ctl)
    for base, p in sorted(ctl.items()):
        q = glob.glob(os.path.join(dirs["quickload"], "**", base), recursive=True)
        if not q:
            print(f"{base}: MISSING in quickload run")
            ok = False
            continue
        d = ImageChops.difference(_open(p), _open(q[0])).convert("L")
        mad = sum(d.getdata()) / (d.width * d.height)
        px = diff_px(p, q[0])
        print(f"{base}: mad={mad:.4f} eroded_px={px} {'ok' if px <= a.max_px else 'FAIL'}")
        ok = ok and px <= a.max_px
    print("veg_quickload_pixels:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

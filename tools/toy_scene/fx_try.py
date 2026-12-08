#!/usr/bin/env python3
"""fx_try.py -- time one toy look try: shader edit -> first frame that shows it, with the scene kept running.

    py -3 tools/toy_scene/fx_try.py --exe <mc2_toy_scene> --cwd <install-like dir> --src <copy of shaders/vulkan> --out <dir> \
        --edit "vfx_particle.frag:vec3(0.0, 1.0, 0.0),      // 02=>vec3(1.0, 0.2, 1.0),      // 02" [--gpu 2070]

WHAT: starts the toy (headless, offscreen) on the FX scene with --watch-src pointing at a scratch copy of the shader sources and a frame
sequence, applies the edit to that copy once the scene runs, and reports the wall time from the file write to the first frame whose pixels
changed (frame files are timestamped by the OS), plus the compile time the toy itself prints. The repo shaders are never touched.
WHY: the brief's "one toy try" number (docs/toy-fx-loop.md): save to new pixels, no restart.
"""
import argparse
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
try:
    import console_child  # noqa: E402
except Exception:
    class console_child:  # noqa: N801
        @staticmethod
        def child_kwargs(**_):
            return {}


def metric(path):
    """Mean colour of a frame as (r, g, b): scene noise moves it by a hair, a shader change moves it a lot."""
    from PIL import Image, ImageStat
    im = Image.open(path).convert("RGB")
    w, h = im.size   # the tune panels (watch mode) sit left and right of the viewport: read its middle only
    return ImageStat.Stat(im.crop((int(w * 0.28), int(h * 0.40), int(w * 0.72), int(h * 0.80)))).mean


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True)
    ap.add_argument("--cwd", required=True)
    ap.add_argument("--src", required=True, help="scratch copy of shaders/vulkan (its ../include is watched too)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--edit", required=True, help="FILE:OLD=>NEW text patch applied to --src/FILE")
    ap.add_argument("--fx", default="pulse")
    ap.add_argument("--preset", default="night")
    ap.add_argument("--camera", default="45,24,220")
    ap.add_argument("--scene-args", default="--bare --patch 49 --crop 2560")
    ap.add_argument("--res", default="1280x720")
    ap.add_argument("--frames", type=int, default=240)
    ap.add_argument("--gpu", default="")
    ap.add_argument("--timeout", type=int, default=300)
    a = ap.parse_args()
    out = Path(a.out)
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    name, _, patch = a.edit.partition(":")
    old, _, new = patch.partition("=>")
    target = Path(a.src) / name
    text = target.read_text()
    if old not in text:
        print(f"[fx_try] '{old}' not found in {target}", file=sys.stderr)
        return 2
    base = out / "f.png"
    cmd = [str(a.exe), "--headless", "--no-ui", "--scene", "patch", "--fx", a.fx, "--preset", a.preset, "--camera", a.camera, "--res", a.res,
           "--time", "0.05", "--seq-dt", "0.0", "--capture", str(base), "--capture-at", "20", "--sequence", str(a.frames), "--watch-src", str(a.src)] + a.scene_args.split()
    env = dict(os.environ)
    if a.gpu:
        env["MC2_VK_DEVICE"] = {"xtx": "7900", "2070": "2070"}.get(a.gpu, a.gpu)
    log = open(out / "toy.log", "w")
    proc = subprocess.Popen(cmd, cwd=a.cwd, env=env, stdout=log, stderr=subprocess.STDOUT, **console_child.child_kwargs(redirected=True))
    edited_at = None
    deadline = time.time() + a.timeout
    try:
        while time.time() < deadline and proc.poll() is None:
            frames = sorted(out.glob("f_*.png"))
            if edited_at is None and len(frames) >= 40:
                time.sleep(0.5)   # let the watcher prime on the unedited sources
                target.write_text(text.replace(old, new, 1))
                edited_at = time.time()
                print(f"[fx_try] edit written after frame {len(frames)}")
            time.sleep(0.05)
    finally:
        if proc.poll() is None:
            proc.kill()
        log.close()
    frames = sorted(out.glob("f_*.png"))
    if edited_at is None or len(frames) < 41:
        print("[fx_try] the run produced too few frames", file=sys.stderr)
        return 1
    before = [metric(f) for f in frames if f.stat().st_mtime <= edited_at]
    base = [sum(m[c] for m in before) / len(before) for c in range(3)]
    final = metric(frames[-1])
    swing = max(abs(final[c] - base[c]) for c in range(3))
    first = None
    if swing > 0.2:   # the edit moved the mean colour: the first frame past half the swing is the first one that shows it
        for f in frames:
            m = metric(f)
            if f.stat().st_mtime > edited_at and max(abs(m[c] - base[c]) for c in range(3)) > 0.5 * swing:
                first = f
                break
    target.write_text(text)   # leave the scratch copy as found
    comp = [l for l in (out / "toy.log").read_text(errors="replace").splitlines() if "compile_done_ms" in l or "change_detected" in l]
    for l in comp:
        print("[fx_try]", l.strip())
    if first is None:
        print("[fx_try] no frame changed after the edit", file=sys.stderr)
        return 1
    secs = first.stat().st_mtime - edited_at
    print(f"[fx_try] edit -> first changed frame ({first.name}): {secs:.2f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main())

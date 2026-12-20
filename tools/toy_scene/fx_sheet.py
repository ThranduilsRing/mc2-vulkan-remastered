#!/usr/bin/env python3
"""fx_sheet.py -- one command renders the toy FX look sheets: a fixed shot set, a motion strip and an A/B sheet.

    py -3 tools/toy_scene/fx_sheet.py --exe build64-ninja/tools/toy_scene/mc2_toy_scene.exe --cwd F:/mc2-tmp/toyfx-run --out E:/mc2-live/proofs/toy-fx-1/sheet
    ... --fx laser,pulse --presets day,night --res 1920x1080,4096x2160 --strip 8
    ... --ab "base=" "wide=--env MC2_FOO=1" --ab-spv "base=" "new=G:/path/to/spv_dir"      (A/B: one column per variant)

WHAT: the toy draws the stock beam weapons (data/objects/object2.pak) through the game's own beam path (see docs/toy-fx-loop.md); this script runs
that scene once per (preset x camera x resolution) with every requested effect fired side by side, saves one PNG per shot, and tiles them
into contact.png (rows = preset+camera, columns = resolution scaled to --cell wide). --strip N also renders N consecutive frames
(--seq-dt apart) of the first shot into strip_<shot>.png so the beam's motion can be judged. An A/B sheet puts each variant of a shot
side by side with its label; a variant is extra toy args and/or a shader directory (MC2_VULKAN_SPV_DIR).
GPU: one toy process at a time, headless and offscreen; the caller picks the GPU (--gpu 2070 on the PC, the box row picks its own).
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
except Exception:  # the box has no console_child
    class console_child:  # noqa: N801
        @staticmethod
        def child_kwargs(**_):
            return {}

# game = the mc2_01 combat bookmark (rot 45, proj 24, alt 220: low-oblique, the view a firefight is judged from); low = the toy bookmark, pulled further back;
# close = a close-up on the beams.
CAMERAS = {"game": "45,24,220", "low": "low", "close": "20,10,150"}
# The scene a sheet draws on: the mission's own 48 x 48 vertex ground (colormap crop at native texel density, detail normals) with no mech, props or
# lamp rig, so an effect is judged on what a mission shows. (A 9 x 9 patch with the toy's synthetic 64-texel colormap was the toy-fx-1 default.)
SCENE_ARGS = "--bare --patch 49 --crop 2560"


def run_toy(a, name, preset, camera, res, out, extra, spv=None, seq=0):
    cmd = [str(a.exe), "--headless", "--no-ui", "--scene", "patch", "--fx", a.fx, "--preset", preset, "--camera", CAMERAS.get(camera, camera),
           "--res", res, "--capture", str(out), "--time", str(a.time), "--capture-at", "20"]
    if seq:
        cmd += ["--sequence", str(seq), "--seq-dt", str(a.seq_dt)]
    cmd += a.scene_args.split() + extra
    env = dict(os.environ)
    if a.gpu:
        env["MC2_VK_DEVICE"] = {"xtx": "7900", "2070": "2070"}.get(a.gpu, a.gpu)
    if spv:
        env["MC2_VULKAN_SPV_DIR"] = spv
    t0 = time.time()
    r = subprocess.run(cmd, cwd=a.cwd, env=env, capture_output=True, text=True, errors="replace", timeout=a.timeout, **console_child.child_kwargs(redirected=True))
    secs = time.time() - t0
    (Path(a.out) / f"{name}.log").write_text(r.stdout + r.stderr, errors="replace")
    if r.returncode != 0:
        print(f"[fx_sheet] {name} rc={r.returncode} ({secs:.1f}s)", file=sys.stderr)
        return None
    print(f"[fx_sheet] {name} ok ({secs:.1f}s)")
    return secs


def label(img, text):
    from PIL import ImageDraw  # sheets need Pillow; the per-shot PNGs do not
    d = ImageDraw.Draw(img)
    d.rectangle((0, 0, img.width, 22), fill=(0, 0, 0))
    d.text((6, 4), text, fill=(255, 255, 255))
    return img


def tile(paths, labels, cell, cols):
    from PIL import Image
    ims = []
    for p, t in zip(paths, labels):
        im = Image.open(p).convert("RGB")
        im = im.resize((cell, max(1, round(im.height * cell / im.width))), Image.LANCZOS)
        ims.append(label(im, t))
    rows = (len(ims) + cols - 1) // cols
    h = max(i.height for i in ims)
    sheet = Image.new("RGB", (cols * cell, rows * h), (20, 20, 20))
    for n, im in enumerate(ims):
        sheet.paste(im, ((n % cols) * cell, (n // cols) * h))
    return sheet


def parse_variants(items):
    out = []
    for it in items or []:
        name, _, val = it.partition("=")
        out.append((name, val))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True)
    ap.add_argument("--cwd", required=True, help="install-like directory (archives, data/, shaders/vulkan)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--fx", default="all", help="mlaser,laser,mpulse,pulse,blue | all")
    ap.add_argument("--presets", default="day,night")
    ap.add_argument("--cameras", default="game;close", help="';'-separated: game | low | close | yaw,elev,dist")
    ap.add_argument("--scene-args", default=SCENE_ARGS, help="toy scene arguments appended to every run")
    ap.add_argument("--res", default="1920x1080", help="WxH[,WxH]")
    ap.add_argument("--time", type=float, default=0.1, help="scene seconds of the still (the beam is on early in its period)")
    ap.add_argument("--strip", type=int, default=0, help="also save N consecutive frames of the first shot")
    ap.add_argument("--seq-dt", type=float, default=0.03)
    ap.add_argument("--cell", type=int, default=960, help="contact-sheet cell width in pixels")
    ap.add_argument("--ab", nargs="*", help="NAME=extra toy args (one variant each); renders an A/B sheet")
    ap.add_argument("--ab-spv", nargs="*", help="NAME=shader spv dir (one variant each); combined with --ab by position")
    ap.add_argument("--gpu", default="")
    ap.add_argument("--timeout", type=int, default=240)
    a = ap.parse_args(argv)
    out = Path(a.out)
    try:
        import PIL  # noqa: F401
    except ImportError:
        print("[fx_sheet] Pillow missing: per-shot PNGs only, no sheets", file=sys.stderr)
        a.nosheet = True
    out.mkdir(parents=True, exist_ok=True)
    presets = a.presets.split(",")
    cameras = a.cameras.split(";")
    resolutions = a.res.split(",")
    variants = parse_variants(a.ab)
    spvs = parse_variants(a.ab_spv)
    if len(spvs) > len(variants):
        variants += [(n, "") for n, _ in spvs[len(variants):]]
    times = {}
    failed = []   # every requested capture that failed or left no output; any entry makes the command exit nonzero
    shots = []
    for res in resolutions:
        for preset in presets:
            for cam in cameras:
                tag = f"{preset}_{cam.replace(',', '_')}_{res}"
                if variants:
                    paths, labels = [], []
                    for i, (vname, vargs) in enumerate(variants):
                        p = out / f"{tag}_{vname}.png"
                        spv = spvs[i][1] if i < len(spvs) and spvs[i][1] else None
                        if run_toy(a, f"{tag}_{vname}", preset, cam, res, p, vargs.split(), spv) is not None and p.is_file():
                            paths.append(p); labels.append(f"{vname}  {tag}")
                        else:
                            failed.append(f"{tag}_{vname}")
                    if paths:
                        shots.append((tile(paths, labels, a.cell, len(paths)), tag))
                else:
                    p = out / f"{tag}.png"
                    secs = run_toy(a, tag, preset, cam, res, p, [])
                    if secs is not None and p.is_file():
                        times[tag] = secs
                        shots.append((p, tag))
                    else:
                        failed.append(tag)
    if getattr(a, "nosheet", False):
        return 0 if shots and not failed else 1
    if variants:
        sheets = [im for im, _ in shots]
        if sheets:
            from PIL import Image
            h = sum(s.height for s in sheets)
            ab = Image.new("RGB", (max(s.width for s in sheets), h))
            y = 0
            for s in sheets:
                ab.paste(s, (0, y)); y += s.height
            ab.save(out / "ab.png")
            print(f"[fx_sheet] wrote {out / 'ab.png'}")
        return 1 if failed or not sheets else 0
    if shots:
        cols = max(1, len(resolutions) * len(cameras))
        sheet = tile([p for p, _ in shots], [t for _, t in shots], a.cell, min(cols, 4))
        sheet.save(out / "contact.png")
        print(f"[fx_sheet] wrote {out / 'contact.png'} ({len(shots)} shots)")
    if a.strip and shots:
        res, preset, cam = resolutions[0], presets[0], cameras[0]
        # a fresh per-run directory: frames left by an earlier run (a longer strip, other effects or timing) must not be picked up
        sdir = out / "strip_run"
        shutil.rmtree(sdir, ignore_errors=True)
        sdir.mkdir(parents=True)
        base = sdir / f"strip_{preset}_{cam.replace(',', '_')}_{res}.png"
        frames = [sdir / f"{base.stem}_{k:04d}.png" for k in range(a.strip)]
        if run_toy(a, "strip", preset, cam, res, base, [], seq=a.strip) is not None and all(f.is_file() for f in frames):
            tile(frames, [f"t+{i * a.seq_dt:.2f}s" for i in range(len(frames))], a.cell // 2, min(4, len(frames))).save(out / "strip.png")
            print(f"[fx_sheet] wrote {out / 'strip.png'} ({len(frames)} frames)")
        else:
            print(f"[fx_sheet] strip failed: {a.strip} frames requested", file=sys.stderr)
            failed.append("strip")
    if failed:
        print(f"[fx_sheet] FAILED captures: {', '.join(failed)}", file=sys.stderr)
    return 0 if shots and not failed else 1


if __name__ == "__main__":
    sys.exit(main())

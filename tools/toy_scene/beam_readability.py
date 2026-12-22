#!/usr/bin/env python3
"""beam_readability.py -- LOOK-TGT-A measurement (look-neutral): beam width, endpoint flash size and their hierarchy, from fire / no-fire pairs.

    py -3 tools/toy_scene/beam_readability.py measure --fire FIRE.png --bg BG.png [BG2.png ...] [--thr 12] [--json OUT]
    py -3 tools/toy_scene/beam_readability.py table M1.json [M2.json ...] [--sha SHA --log LOG]
    py -3 tools/toy_scene/beam_readability.py batch DIR [--sha SHA --log LOG]      (every <shot>_fire.png with its <shot>_bg.png in DIR)
    py -3 tools/toy_scene/beam_readability.py refs

Captures: `tools/pc_run.py -- toybeam:<fx>[:<presets>[:<WxH,..>[:<cameras>]]]` runs
`tools/toy_scene/fx_sheet.py ... --ab "fire=" "bg=--fx none"`, which renders every shot with the beams and without them (the toy ignores an
unknown --fx name and the last --fx wins), same camera, preset, resolution and scene time. A game capture pair works the same way.
The effect is isolated as in fx_parity.py: delta = fire - median(bg), minus pixels that already differ between bg frames; the brightening
(positive delta, luma) is split into 8-connected components, one per beam with its flashes and ground glow.

Per component, along its intensity-weighted principal axis (end 0 = the left end in the image, end 1 = the right end):
  beam_px    median full width at half maximum across the axis over the middle 40% of the length (outermost half-max crossings)
  flash_px   per end: the widest width across the axis, at half the end's brightest residual, in that end's last 20% after subtracting the
             median beam profile, i.e. the flash's own diameter rather than the beam's spike through it; None when no flash stands out
             (residual peak under max(thr, beam peak / 4))
  hierarchy  max(flash_px) / beam_px (reference 13: impact 32 px / beam 3 px = 10.7x; reference 02: muzzle orb 13 / beam 3 = 4.3x)
  *_frac_h   size / image height: the number to compare across resolutions and with the references
References: A:/Games/mc2-ops/reviews/look-target-images-astra-1212.md section 4.1 (FWHM from channel cross-sections of the reference JPEGs).
Reads PNGs only: no engine, shader or default change.
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import numpy as np
from scipy import ndimage

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fx_parity  # noqa: E402

# Review section 4.1 [c22d05e06d, MEASURED on the reference JPEGs]; width/height from the file names.
REFERENCES = (
    {"ref": "13", "what": "red beam / white impact", "width": 1536, "height": 864, "beam_px": 3.0, "flash_px": 32.0},
    {"ref": "02", "what": "green beam / muzzle orb", "width": 624, "height": 351, "beam_px": 3.0, "flash_px": 13.0},
    {"ref": "04", "what": "green beam", "width": 1536, "height": 865, "beam_px": 2.8, "flash_px": None},
    {"ref": "10", "what": "thin pink beam", "width": 1536, "height": 960, "beam_px": 1.8, "flash_px": None},
)
STEP = 0.25   # profile sample spacing across the axis, px


def fwhm(profile: np.ndarray, floor: float = 0.0, level=None):
    """Width between the OUTERMOST crossings of `level` (default: half the profile's own peak; a dip in the middle does not split it).
    None if the peak is under floor or the level is not crossed inside the sampled span."""
    peak = float(profile.max()) if profile.size else 0.0
    if peak <= floor or peak <= 0:
        return None
    half = peak / 2 if level is None else level
    above = np.nonzero(profile >= half)[0]
    if above.size == 0:
        return None
    lo, hi = int(above[0]), int(above[-1])
    if lo == 0 or hi == len(profile) - 1:
        return None

    def cross(a, b):   # linear crossing between samples a (below) and b (above)
        pa, pb = profile[a], profile[b]
        return a + (half - pa) / (pb - pa) * (b - a)
    return (cross(hi + 1, hi) - cross(lo - 1, lo)) * STEP


def measure_component(light: np.ndarray, comp: np.ndarray, thr: float, height: int) -> dict:
    ys, xs = np.nonzero(comp)
    w = light[ys, xs] + 1e-6
    cx, cy = float(np.average(xs, weights=w)), float(np.average(ys, weights=w))
    pts = np.stack([xs - cx, ys - cy], 1)
    cov = (pts * w[:, None]).T @ pts / w.sum()
    u = np.linalg.eigh(cov)[1][:, 1]
    if u[0] < 0 or (u[0] == 0 and u[1] < 0):
        u = -u
    n = np.array([-u[1], u[0]])
    t, s = pts @ u, pts @ n
    tmin, tmax = float(t.min()), float(t.max())
    length = tmax - tmin
    radius = float(np.abs(s).max()) + 3.0
    offs = np.arange(-radius, radius + STEP, STEP)
    lit = np.where(fx_parity.dilate(comp, 2), light, 0.0)

    def profile(tt):
        px, py = cx + tt * u[0] + offs * n[0], cy + tt * u[1] + offs * n[1]
        return ndimage.map_coordinates(lit, [py, px], order=1, mode="constant", cval=0.0)

    mids = [profile(tt) for tt in np.linspace(tmin + 0.3 * length, tmax - 0.3 * length, 15)]
    widths = [x for x in (fwhm(p, thr) for p in mids) if x is not None]
    beam_px = float(np.median(widths)) if widths else None
    model = np.median(np.stack(mids), axis=0)
    beam_peak = float(np.median([p.max() for p in mids]))
    flashes, ends = [], []
    for sign, end in ((1, tmin), (-1, tmax)):
        zone = np.arange(end, end + sign * 0.2 * length, sign * max(1.0, 0.2 * length / 200))
        residuals = [np.clip(profile(tt) - model, 0, None) for tt in zone]
        peaks = np.array([r.max() for r in residuals]) if residuals else np.zeros(0)
        best = float(peaks.max()) if peaks.size else 0.0
        found = None
        if best >= max(thr, beam_peak / 4):
            # One level for the whole end (half the brightest residual): past the beam's end the subtracted beam profile digs a hole in the
            # flash, which would lower a per-station half level and widen the width; at a fixed level such stations only read narrower.
            sizes = [fwhm(r, level=best / 2) for r in residuals]
            sizes = [x for x in sizes if x is not None]
            found = round(max(sizes), 2) if sizes else None
        flashes.append(found)
        ends.append([round(cx + end * u[0], 1), round(cy + end * u[1], 1)])
    big = max((f for f in flashes if f is not None), default=None)
    return {
        "length_px": round(length, 1), "ends_xy": ends, "beam_px": round(beam_px, 2) if beam_px else None, "beam_peak": round(beam_peak, 1),
        "flash_px": flashes, "hierarchy": round(big / beam_px, 2) if big and beam_px else None,
        "beam_frac_h": round(beam_px / height, 5) if beam_px else None, "flash_frac_h": round(big / height, 5) if big else None,
    }


def measure(fire: str, bgs: "list[str]", thr: float = 12, min_px: int = 40) -> dict:
    img = fx_parity.load(fire)
    delta, mask = fx_parity.effect(img, [fx_parity.load(p) for p in bgs], int(thr))
    pos = np.clip(delta, 0, None).astype(np.float64)
    light = pos[..., 0] * 0.2126 + pos[..., 1] * 0.7152 + pos[..., 2] * 0.0722
    mask = mask & (pos.max(axis=2) > thr)   # brightening only: a darkened region is not a beam
    labels, count = ndimage.label(mask, structure=np.ones((3, 3), bool))
    sizes = ndimage.sum(mask, labels, range(1, count + 1)) if count else []
    h, w = mask.shape
    beams = [measure_component(light, labels == i + 1, thr, h) for i, size in enumerate(sizes)
             if size >= min_px and light[labels == i + 1].sum() > 0]
    beams.sort(key=lambda b: -b["length_px"])
    return {"fire": fire, "bg": list(bgs), "size": [w, h], "thr": thr, "beams": beams}


def _tag(value: str, sha, log) -> str:
    return f"{value} [{sha}, {log}, MEASURED]" if sha else value


def table(docs: "list[dict]", sha=None, log=None, top: int = 1) -> str:
    """One row per shot: the longest component is the beam; the rest (impact glow, ground light, debris) stay in the .beam.json and are counted."""
    rows = ["| source | size | beam px (% of height) | flash px (% of height) | flash / beam |", "|---|---|---|---|---|"]
    for doc in docs:
        w, h = doc["size"] or ("?", "?")
        if doc.get("error") or not doc["beams"]:
            rows.append(f"| {Path(doc['fire']).name} | {w}x{h} | {doc.get('error') or 'NO MEASUREMENT'} | - | - |")
            continue
        extra = max(0, len(doc["beams"]) - top)
        for i, b in enumerate(doc["beams"][:top]):
            big = max((f for f in b["flash_px"] if f is not None), default=None)
            beam = f"{b['beam_px']:.2f} ({100 * b['beam_px'] / h:.2f}%)" if b["beam_px"] else "n/a"
            flash = f"{big:.1f} ({100 * big / h:.2f}%)" if big else "none"
            ratio = f"{b['hierarchy']:.1f}x" if b["hierarchy"] else "n/a"
            rows.append(f"| {Path(doc['fire']).name}{f' (+{extra} minor)' if extra else ''} | {w}x{h} | {_tag(beam, sha, log)} | {_tag(flash, sha, log)} | {_tag(ratio, sha, log)} |")
    for r in REFERENCES:
        flash = f"{r['flash_px']:.0f} ({100 * r['flash_px'] / r['height']:.2f}%)" if r["flash_px"] else "-"
        ratio = f"{r['flash_px'] / r['beam_px']:.1f}x" if r["flash_px"] else "-"
        rows.append(f"| ref {r['ref']} {r['what']} | {r['width']}x{r['height']} | {r['beam_px']} ({100 * r['beam_px'] / r['height']:.2f}%) | {flash} | {ratio} |")
    return "\n".join(rows) + "\n"


def batch(folder: str, thr: float = 12, sha=None, log=None):
    """Measure every <shot>_fire.png / <shot>_bg.png pair in folder: <shot>.beam.json each, beam_table.md for all. None if no _fire.png.
    Every shot gets a row; a missing background (doc["error"]) or an empty measurement (no beams) is marked and counts as a failure."""
    root = Path(folder)
    docs = []
    for fire in sorted(root.glob("*_fire.png")):
        bg = fire.with_name(fire.name[: -len("_fire.png")] + "_bg.png")
        if bg.exists():
            doc = measure(str(fire), [str(bg)], thr)
            fire.with_name(fire.name[: -len("_fire.png")] + ".beam.json").write_text(json.dumps(doc, indent=1), encoding="utf-8")
        else:
            doc = {"fire": str(fire), "bg": [], "size": None, "thr": thr, "beams": [], "error": "MISSING BACKGROUND"}
        docs.append(doc)
    if not docs:
        return None
    text = table(docs, sha, log)
    (root / "beam_table.md").write_text(text, encoding="utf-8")
    return docs, text


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    m = sub.add_parser("measure")
    m.add_argument("--fire", required=True)
    m.add_argument("--bg", nargs="+", required=True)
    m.add_argument("--thr", type=float, default=12)
    m.add_argument("--min-px", type=int, default=40)
    m.add_argument("--json")
    t = sub.add_parser("table")
    t.add_argument("json", nargs="+")
    t.add_argument("--sha")
    t.add_argument("--log")
    b = sub.add_parser("batch")
    b.add_argument("dir")
    b.add_argument("--thr", type=float, default=12)
    b.add_argument("--sha")
    b.add_argument("--log")
    sub.add_parser("refs")
    a = ap.parse_args(argv)
    if a.cmd == "measure":
        doc = measure(a.fire, a.bg, a.thr, a.min_px)
        text = json.dumps(doc, indent=1)
        if a.json:
            Path(a.json).write_text(text, encoding="utf-8")
        print(text)
        if not doc["beams"]:
            print("beam_readability: no effect component above --thr/--min-px", file=sys.stderr)
            return 1
        return 0
    if a.cmd == "batch":
        got = batch(a.dir, a.thr, a.sha, a.log)
        if not got:
            print(f"beam_readability: no <shot>_fire.png in {a.dir}", file=sys.stderr)
            return 1
        docs, text = got
        print(text, end="")
        bad = [Path(d["fire"]).name for d in docs if d.get("error") or not d["beams"]]
        if bad:
            print(f"beam_readability: no measurement for {len(bad)} of {len(docs)} shot(s): {', '.join(bad)}", file=sys.stderr)
        return 1 if bad else 0
    if a.cmd == "table":
        print(table([json.loads(Path(p).read_text(encoding="utf-8")) for p in a.json], a.sha, a.log), end="")
        return 0
    print(table([]), end="")
    return 0


if __name__ == "__main__":
    sys.exit(main())

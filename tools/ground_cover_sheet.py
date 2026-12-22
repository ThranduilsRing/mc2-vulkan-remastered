#!/usr/bin/env python3
"""ground_cover_sheet.py -- LOOK-TGT-B look-neutral tooling: the ground-cover preset sheet for the owner, same lighting, same poses, with counts.

  census [--presets-dir data/vegetation/presets]           every preset's knobs as one markdown table (no game)
  rows [--presets a,b,..] [--missions mc2_01,..] [--res WxH] tools/pc_run.py gpu: rows, one game launch each: the stock look (no preset) and one
                                                             per preset, all at a long settle with MC2_DIAG_TAGS=VEG_GPU (population counts),
                                                             same exe, same bookmarks (the terrain04_1_sheet.py capture form)
  assemble RUN_DIR [RUN_DIR ...] OUT --sha SHA [--presets ..] [--missions ..]
                                                             per pose: sheet_<mission>_<pose>.png (stock | preset | ...), plus ms_table.md/.json

Default presets: the look-target review's Batch B step 1 ("evaluate the existing meadow and dry-grass presets with the same lighting",
reviews/look-target-images-astra-1212.md section 8) and the owner's noted grass direction (12-08: "Knee meadow is pretty close to the view
i want for grass"): meadow-mixed, savanna-dry, boulders-slopes, knee-field. Poses: the A/B bookmarks (mc2_01_ab_obl = 12 deg, 25 deg and
pulled back at 12 deg; the owner's angles).
Look-neutral: no engine, shader, data or default change. MC2_GROUND_COVER stays empty by default, so the shipped look is untouched
("grass stays exactly as today until the owner says go"); the preset runs exist only in the capture rows.
Numbers: instances from the run's last `[VEG_GPU] population identity` line; GPU ms (VKIsl.Vegetation + VKIsl.VegCull, and the frame span)
from that pose's full [VK_GPU_PASSES v1] windows of the same launch (settle 400 = 3+ windows a pose). Fewer than 2 full windows = NOT MEASURED.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PRESETS_DIR = ROOT / "data" / "vegetation" / "presets"
DEFAULT_PRESETS = ("meadow-mixed", "savanna-dry", "boulders-slopes", "knee-field")
ALL_PRESETS = tuple(f"{b}{s}" for b in DEFAULT_PRESETS for s in ("", "-b", "-c"))   # the 12 presets
MISSIONS = {"mc2_01": "mc2_01_ab_obl", "mc2_13": "mc2_13_ab_lowoblique", "mc2_24": "mc2_24_ab_lowoblique"}
# --set close: the 860 close-up bookmarks (low angle + from above), terrain forced to LOD0 under the camera, 2 panels per row
CLOSE_MISSIONS = {"mc2_01": "mc2_01_gc_close"}
CLOSE_ENV = "MC2_TERRAIN_LOD_CHUNK_FORCE_LOD=0"
DIAG = "MC2_DIAG_TAGS=VEG_GPU"
THUMB_W = 1024
CAPTION_H = 96
SETTLE = 400      # frames per bookmark: >= 3 full 120-frame GPU windows per pose at 4K (terrain04_1_sheet.py)
DURATION = 850    # engine wall budget per launch

WINDOW = re.compile(rb"\[VK_GPU_PASSES v1\] frame=(\d+) n=(\d+) span_ms=([\d.]+) .*?pose=(\S+) .*?\|(.*)")
# not after ":": the engine also lists "gap:<pass>" rows, and "gap:VKIsl.Vegetation=0.000" must not overwrite the pass itself
SCOPE = re.compile(rb"(?<![A-Za-z0-9_.:])([A-Za-z0-9_.]+)=([\d.]+)\(x")
POPULATION = re.compile(rb"\[VEG_GPU\] population identity: .*?instances=(\d+)")
VEG_SCOPES = ("VKIsl.Vegetation", "VKIsl.VegCull")


def _cell(value) -> str:
    return "-" if value is None else str(value)


def census(presets_dir=PRESETS_DIR) -> str:
    rows = ["| preset | field spacing / height / keep / flowers | clumps keep / woody | rocks per100 / min-max / cluster / boulder | "
            "look wind / dry / variation | plain |", "|---|---|---|---|---|---|"]
    for path in sorted(Path(presets_dir).glob("*.json")):
        p = json.loads(path.read_text(encoding="utf-8"))
        f, c, r, k = p.get("field", {}), p.get("clumps", {}), p.get("rocks", {}), p.get("look", {})
        rows.append(f"| {p.get('name', path.stem)} | {_cell(f.get('spacing'))} / {_cell(f.get('height'))} / {_cell(f.get('keep'))} / "
                    f"{_cell(f.get('flowers'))} | {_cell(c.get('keep'))} / {_cell(c.get('woody_keep'))} | {_cell(r.get('per100'))} / "
                    f"{_cell(r.get('min'))}-{_cell(r.get('max'))} / {_cell(r.get('cluster'))} / {_cell(r.get('boulder_chance'))} | "
                    f"{_cell(k.get('wind'))} / {_cell(k.get('dry'))} / {_cell(k.get('variation'))} | {p.get('plain', '')} |")
    return "\n".join(rows) + "\n"


def _set(close):
    return ("gcc", CLOSE_MISSIONS, [CLOSE_ENV]) if close else ("gc", MISSIONS, [])


def launch_row(mission, variant, res, close=False) -> str:
    """One launch: the bookmark capture at a long settle, so the PNGs and the pose-tagged GPU windows come from the same frames."""
    prefix, books, extra = _set(close)
    env = ([f"MC2_GROUND_COVER={variant}"] if variant != "stock" else []) + [DIAG, *extra]
    w, h = res.split("x")
    declare = " ".join(f"--env-declare {e}" for e in [f"MC2_WIDTH={w}", f"MC2_HEIGHT={h}", *env])
    return (f"gpu:{' '.join(env)} python3 scripts/run_visual_capture.py --mission {mission} --bookmarks tests/visual/bookmarks/{books[mission]}.json "
            f"--exe $I/mc2.exe --classic-assets --settle {SETTLE} --duration {DURATION} {declare} --out-dir $OUT/{prefix}_{mission}_{variant}")


def build_rows(presets, missions, res, close=False) -> "list[str]":
    """Per mission: stock first, then one launch per preset (interleaved per mission: same exe, same GPU state)."""
    return [launch_row(m, v, res, close) for m in missions for v in ["stock", *presets]]


def poses(mission, close=False) -> "list[str]":
    marks = json.loads((ROOT / "tests" / "visual" / "bookmarks" / f"{_set(close)[1][mission]}.json").read_text(encoding="utf-8"))["bookmarks"]
    return [re.sub(r"[/\\:.]", "_", b["name"]) for b in marks]


def pose_windows(log: bytes, settle: int = SETTLE) -> dict:
    """{pose: [window]}: the engine tags only the flush at a pose change; a pose owns the windows after the previous pose's flush up to its own."""
    wins, tagged = [], []
    for line in log.splitlines():
        m = WINDOW.search(line)
        if not m:
            continue
        w = {"frame": int(m.group(1)), "n": int(m.group(2)), "span": float(m.group(3)),
             "scopes": {k.decode(): float(v) for k, v in SCOPE.findall(m.group(5))}}
        wins.append(w)
        if m.group(4) != b"-":
            tagged.append((m.group(4).decode(), w["frame"]))
    out, prev = {}, None
    for name, frame in tagged:
        lo = prev if prev is not None else frame - settle - 130
        out[name] = [w for w in wins if lo < w["frame"] <= frame]
        prev = frame
    return out


def _median(xs):
    xs = sorted(xs)
    return xs[len(xs) // 2] if len(xs) % 2 else (xs[len(xs) // 2 - 1] + xs[len(xs) // 2]) / 2


def pose_ms(windows, min_n=100) -> dict:
    """Median over the pose's full windows, the first (camera-jump hitch) dropped when 3+ exist; None below 2 usable windows."""
    full = [w for w in windows if w["n"] >= min_n]
    if len(full) >= 3:
        full = full[1:]
    if len(full) < 2:
        return {"veg_ms": None, "span_ms": None, "windows": len(full)}
    # the window line lists only the top scopes: a missing VKIsl.Vegetation or VKIsl.VegCull is not 0 ms, so only windows that list both
    # count, and fewer than 2 of them is NOT MEASURED (the span still is)
    veg = [sum(w["scopes"][s] for s in VEG_SCOPES) for w in full if all(s in w["scopes"] for s in VEG_SCOPES)]
    return {"veg_ms": round(_median(veg), 3) if len(veg) >= 2 else None, "span_ms": round(_median([w["span"] for w in full]), 3),
            "windows": len(full)}


def tag(value, sha, log) -> str:
    return f"{value:.2f} ms [{sha}, {log}, MEASURED]" if value is not None else f"NOT MEASURED [{sha}, {log}, NOT RUN]"


def variant_dirs(run_dirs, mission, close=False) -> dict:
    """{variant: dir} from gc_<mission>_<variant>; several run dirs (a retried launch): the most complete capture wins, later dirs on ties."""
    found = {}
    for run in run_dirs:
        pre = f"{_set(close)[0]}_{mission}_"
        for d in sorted(Path(run).glob(f"{pre}*")):
            name = d.name[len(pre):]
            if name not in found or len(list(d.glob("*.png"))) >= len(list(found[name].glob("*.png"))):
                found[name] = d
    return found


def collect(run_dirs, sha, presets, missions, close=False) -> dict:
    table = {}
    for m in missions:
        dirs = variant_dirs(run_dirs, m, close)
        for v in ["stock", *presets]:
            d = dirs.get(v)
            log = sorted(d.glob("*_capture.log"))[0] if d and list(d.glob("*_capture.log")) else None
            data = log.read_bytes() if log else b""
            counts = POPULATION.findall(data)
            wins = pose_windows(data)
            for p in poses(m, close):
                png = d / f"{m}_{p}.png" if d else None
                cell = {"png": str(png) if png and png.exists() else None, "instances": int(counts[-1]) if counts else None,
                        "log": f"{d.name}/{log.name}" if log else "no-log", "sha": sha, **pose_ms(wins.get(p, []))}
                table.setdefault(f"{m}/{p}", {})[v] = cell
    return table


def table_md(table, sha) -> str:
    lines = ["| mission/pose | variant | instances | vegetation GPU (Vegetation + VegCull) | frame GPU span | windows |", "|---|---|---|---|---|---|"]
    for key, cols in table.items():
        for v, c in cols.items():
            lines.append(f"| {key} | {v} | {_cell(c['instances'])} | {tag(c['veg_ms'], sha, c['log'])} | {tag(c['span_ms'], sha, c['log'])} | {c['windows']} |")
    return "\n".join(lines) + "\n"


def _plain(variant) -> str:
    if variant == "stock":
        return "stock look as shipped (MC2_GROUND_COVER empty)"
    path = PRESETS_DIR / f"{variant}.json"
    return json.loads(path.read_text(encoding="utf-8")).get("plain", "") if path.exists() else ""


def assemble(run_dirs, out, sha, presets=DEFAULT_PRESETS, missions=("mc2_01",), close=False, cols_per_row=0) -> "list[Path]":
    from PIL import Image, ImageDraw   # lazy: census/rows need no Pillow
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    table = collect(run_dirs, sha, list(presets), list(missions), close)
    (out / "ms_table.md").write_text(table_md(table, sha), encoding="utf-8")
    (out / "ms_table.json").write_text(json.dumps(table, indent=1), encoding="utf-8")
    sheets = []
    for key, cols in table.items():
        imgs = {v: Image.open(c["png"]).convert("RGB") for v, c in cols.items() if c["png"]}
        if not imgs:
            continue
        first = next(iter(imgs.values()))
        thumb_h = round(THUMB_W * first.height / first.width)
        per_row = cols_per_row or len(cols)
        n_rows = -(-len(cols) // per_row)
        cell_h = CAPTION_H + thumb_h
        sheet = Image.new("RGB", (THUMB_W * per_row, cell_h * n_rows), (18, 18, 18))
        draw = ImageDraw.Draw(sheet)
        for i, (v, c) in enumerate(cols.items()):
            x0, y0 = (i % per_row) * THUMB_W, (i // per_row) * cell_h
            plain = _plain(v)
            text = [f"{key}  {v}", plain[:120], plain[120:240], f"instances {_cell(c['instances'])}",
                    "vegetation GPU " + tag(c["veg_ms"], sha, c["log"])]
            for j, t in enumerate(text):
                draw.text((x0 + 6, y0 + 4 + j * 17), t, fill=(235, 235, 235))
            if v in imgs:
                sheet.paste(imgs[v].resize((THUMB_W, thumb_h), Image.LANCZOS), (x0, y0 + CAPTION_H))
            else:
                draw.text((x0 + 20, y0 + CAPTION_H + thumb_h // 2), "NOT RUN", fill=(200, 80, 80))
        path = out / f"sheet_{key.replace('/', '_')}.png"
        sheet.save(path)
        sheets.append(path)
    return sheets


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("census")
    c.add_argument("--presets-dir", default=str(PRESETS_DIR))
    r = sub.add_parser("rows")
    r.add_argument("--presets", default="", help="default: the 4 base presets; all 12 with --set close")
    r.add_argument("--missions", default="mc2_01")
    r.add_argument("--res", default="4096x2160")
    r.add_argument("--set", default="ab", choices=("ab", "close"))
    a = sub.add_parser("assemble")
    a.add_argument("run_dir", nargs="+")
    a.add_argument("out")
    a.add_argument("--sha", required=True)
    a.add_argument("--presets", default="", help="default: the 4 base presets; all 12 with --set close")
    a.add_argument("--missions", default="mc2_01")
    a.add_argument("--set", default="ab", choices=("ab", "close"))
    a.add_argument("--cols", type=int, default=None, help="panels per row (default: 2 for --set close, else all in one row)")
    args = ap.parse_args(argv)
    if args.cmd != "census":
        args.presets = args.presets or ",".join(ALL_PRESETS if args.set == "close" else DEFAULT_PRESETS)
    if args.cmd == "census":
        print(census(args.presets_dir), end="")
    elif args.cmd == "rows":
        for row in build_rows(args.presets.split(","), args.missions.split(","), args.res, args.set == "close"):
            print(row)
    else:
        sheets = assemble(args.run_dir, args.out, args.sha, args.presets.split(","), args.missions.split(","), args.set == "close",
                          args.cols if args.cols is not None else (2 if args.set == "close" else 0))
        for p in sheets:
            print(p)
        return 0 if sheets else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

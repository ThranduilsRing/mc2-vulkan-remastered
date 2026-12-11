#!/usr/bin/env python3
"""TERRAIN-04.1 sheet driver: config-only A/B/C sweep (no engine edit, no default change).

Variants are MC2_OPTIONS_OVERRIDE strings on the SAME exe (A = shipped defaults, B = Low-preset terrain cliff,
C = B plus the shadow keep bit). NOTE B/C are NOT terrain-only: BaseQuality<2 is lowCost() (shadows, vegetation, fog,
water quality, wide HDR formats, cubic upscale; see plans/TERRAIN-04.1-astra-1210b.md section 2). The sheet captions say so.

  rows                     print the tools/box_run.py rows (one capture launch per mission x variant; PNGs + pose-tagged GPU windows)
  assemble RUN_DIR OUT     read a finished box run dir, write sheets (PNG), ms_table.json, ms_table.md
  evidence LOG IDENTITY    one VK_GPU_PASSES log -> tools/terrain_perf_report.py evidence JSON (identity-checked)

Every ms number carries [sha, log, MEASURED]; a pose without enough VK_GPU_PASSES windows reads NOT MEASURED, never a guess.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

RES = "4096x2160"
VARIANTS = {   # letter -> (MC2_OPTIONS_OVERRIDE, caption)
    "A": ("", "A default (BaseQuality=2, TerrainLowKeep=0): full scene"),
    "B": ("BaseQuality=1,TerrainLowKeep=67",
          "B cheap (BaseQuality=1, keep=67): ALSO off: shadow maps, vegetation, native fog, wide HDR formats, ground AO, "
          "cliff parallax; water lowQuality; cubic->bilinear upscale"),
    "C": ("BaseQuality=1,TerrainLowKeep=323",
          "C = B + shadow keep bit 256: shadows back; still off: vegetation, fog, wide formats, ground AO, cliff parallax"),
}
# mission -> (bookmark stem, [(pose label, x, y, rot, proj, alt)]); poses mirror the bookmark files (proj = pitch deg)
MISSIONS = {
    "mc2_01": ("mc2_01_ab_obl", [("ab_oblique12", 2453.333, -1984.0001, 3.25, 12.0, 2000.0),
                                 ("ab_oblique25", 2453.333, -1984.0001, 3.25, 25.0, 2000.0),
                                 ("ab_pulled12", 2453.333, -1984.0001, 3.25, 12.0, 3800.0)]),
    "mc2_13": ("mc2_13_ab_lowoblique", [("ab_oblique12", 0.0, 0.0, 60.0, 12.0, 1500.0),
                                        ("ab_oblique25", 0.0, 0.0, 60.0, 25.0, 1500.0),
                                        ("ab_pulled12", 0.0, 0.0, 60.0, 12.0, 3500.0)]),
    "mc2_24": ("mc2_24_ab_lowoblique", [("ab_oblique12", -400.0, 1200.0, 20.0, 12.0, 1500.0),
                                        ("ab_oblique25", -400.0, 1200.0, 20.0, 25.0, 1500.0),
                                        ("ab_pulled12", -400.0, 1200.0, 20.0, 12.0, 3500.0)]),
}
SETTLE = 400      # frames per bookmark: >= 3 full 120-frame GPU windows per pose at 4K
DURATION = 850    # engine wall budget per launch (default_duration gave 665 s, too short for mc2_24 at 4K on the box)


def capture_row(mission, variant):
    """One game launch per (mission, variant): the bookmark capture itself at a long settle, so the PNGs and the pose-tagged
    [VK_GPU_PASSES v1] windows of the SAME run come from the same frames. (box_gpu_passes cannot do 4K on the box: its runs are
    capped at 30 s, under one 120-frame window.)"""
    stem, _ = MISSIONS[mission]
    ov = VARIANTS[variant][0]
    envd = f"--env-declare MC2_OPTIONS_OVERRIDE={ov} " if ov else ""
    env = f"MC2_OPTIONS_OVERRIDE={ov} " if ov else ""
    w, h = RES.split("x")
    return (f"gpu:{env}python3 scripts/run_visual_capture.py --mission {mission} --bookmarks tests/visual/bookmarks/{stem}.json "
            f"--exe $I/mc2 --classic-assets --settle {SETTLE} --duration {DURATION} --env-declare MC2_WIDTH={w} --env-declare MC2_HEIGHT={h} {envd}"
            f"--out-dir $OUT/cap_{mission}_{variant}")


def build_rows(missions=None, variants="ABC"):
    return [capture_row(m, v) for m in (missions or MISSIONS) for v in variants]   # interleaved A/B/C, same exe, same GPU per run


WINDOW_RE = re.compile(rb"\[VK_GPU_PASSES v1\] frame=(\d+) n=(\d+) span_ms=([\d.]+) .*?dropped=(\d+) overflow=(\d+) pose=(\S+) .*?\|(.*)")


def parse_pose_windows(log_bytes, settle=None):
    """{pose: [{'n','span','sum','terrain','dropped'}]} from the capture game log.
    The engine tags only the FLUSH at a pose change (pose=<name>, n = frames since the last full window); the full 120-frame windows
    of that pose carry pose=-. So a pose owns every window ending after the previous pose's flush (the first pose: within SETTLE+130
    frames) up to and including its own tagged flush."""
    settle = SETTLE if settle is None else settle
    wins, tagged = [], []
    for line in log_bytes.splitlines():
        m = WINDOW_RE.search(line)
        if not m:
            continue
        terr = re.search(rb"VKIsl\.Terrain=([\d.]+)\(", m.group(7))
        sm = re.search(rb"sum_ms=([\d.]+)", line)
        w = {"frame": int(m.group(1)), "n": int(m.group(2)), "span": float(m.group(3)), "sum": float(sm.group(1)) if sm else None,
             "dropped": int(m.group(4)), "terrain": float(terr.group(1)) if terr else None}
        wins.append(w)
        if m.group(6) != b"-":
            tagged.append((m.group(6).decode(), w["frame"]))
    out, prev = {}, None
    for name, frame in tagged:
        lo = prev if prev is not None else frame - settle - 130
        out[name] = [w for w in wins if lo < w["frame"] <= frame]
        prev = frame
    return out


def pose_ms(windows, min_n=100):
    """Median over the FULL windows (n >= min_n) of a pose, dropping the first full window (the camera-jump hitch) when 3+ exist.
    None when fewer than 2 usable windows: NOT MEASURED."""
    full = [w for w in windows if w["n"] >= min_n]
    if len(full) >= 3:
        full = full[1:]
    if len(full) < 2:
        return {"span": None, "sum": None, "terrain": None, "windows": len(full)}
    med = lambda xs: sorted(xs)[len(xs) // 2] if len(xs) % 2 else sum(sorted(xs)[len(xs) // 2 - 1:len(xs) // 2 + 1]) / 2
    terr = [w["terrain"] for w in full if w["terrain"] is not None]
    return {"span": med([w["span"] for w in full]), "sum": med([w["sum"] for w in full if w["sum"] is not None]),
            "terrain": med(terr) if terr else None, "windows": len(full),
            "span_range": (min(w["span"] for w in full), max(w["span"] for w in full)),
            "terrain_range": (min(terr), max(terr)) if terr else None}


def tag(value, sha, log):
    return f"{value:.2f} ms [{sha}, {log}, MEASURED]" if value is not None else f"NOT MEASURED [{sha}, {log}, NOT RUN]"


def collect(run_dir, sha, missions=None):
    """{(mission, pose): {variant: {'png', 'span', 'terrain', 'log', 'sha'}}} from a finished box run dir."""
    table = {}
    for m in (missions or MISSIONS):
        _, poses = MISSIONS[m]
        for v in VARIANTS:
            # run_dir may be several box run dirs (a lost/retried row): the most complete capture of this cell wins, later dirs on ties
            dirs = [x for r in ([run_dir] if isinstance(run_dir, (str, Path)) else run_dir) for x in sorted(Path(r).glob(f"cap_{m}_{v}*"))]
            dirs.sort(key=lambda x: len(list(x.glob("*.png"))))
            d = dirs[-1] if dirs else None
            logs = sorted(d.glob("*_capture.log")) if d else []
            wins = parse_pose_windows(logs[0].read_bytes()) if logs else {}
            for lab, *_ in poses:
                png = next(iter(sorted(d.glob(f"*{lab}.png"))), None) if d else None
                ms = pose_ms(wins.get(lab, []))
                table.setdefault((m, lab), {})[v] = {"png": png, "span": ms["span"], "sum": ms["sum"], "terrain": ms["terrain"], "span_range": ms.get("span_range"),
                                                     "terrain_range": ms.get("terrain_range"), "windows": ms["windows"],
                                                     "log": f"{d.name}/{logs[0].name}" if logs else "no-log", "sha": sha}
    return table


def rng(r):
    return "n/a" if not r else f"{r[0]:.1f}-{r[1]:.1f} ms"


def table_md(table, sha):
    lines = ["| mission | pose | variant | whole-frame GPU span median | VKIsl.Terrain median | windows |", "|---|---|---|---|---|---|"]
    for (m, lab), cols in table.items():
        for v, c in cols.items():
            lines.append(f"| {m} | {lab} | {v} | {tag(c['span'], sha, c['log'])} range {rng(c.get('span_range'))} | "
                         f"{tag(c['terrain'], sha, c['log'])} range {rng(c.get('terrain_range'))} | {c.get('windows', 0)} |")
    return "\n".join(lines) + "\n"


def assemble(run_dir, out, sha, thumb_w=1024):
    from PIL import Image, ImageDraw   # lazy: rows/evidence need no Pillow
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    table = collect(run_dir, sha)
    (out / "ms_table.md").write_text(table_md(table, sha), encoding="utf-8")
    dump = {f"{m}/{lab}": {v: {k: (str(x) if k == "png" else x) for k, x in c.items()} for v, c in cols.items()}
            for (m, lab), cols in table.items()}
    (out / "ms_table.json").write_text(json.dumps(dump, indent=1), encoding="utf-8")
    sheets = []
    for (m, lab), cols in table.items():
        imgs = {v: Image.open(c["png"]).convert("RGB") for v, c in cols.items() if c["png"]}
        if not imgs:
            continue
        thumb_h = round(thumb_w * 2160 / 4096)
        cap_h = 115
        ch = thumb_h // 2
        sheet = Image.new("RGB", (thumb_w * 3, cap_h + thumb_h + ch + 6), (18, 18, 18))
        d = ImageDraw.Draw(sheet)
        for i, v in enumerate("ABC"):
            x0 = i * thumb_w
            cap = VARIANTS[v][1]
            text = [f"{m} {lab}  variant {v}", cap[:125], cap[125:250],
                    "whole-frame GPU " + tag(cols[v]["span"], sha, cols[v]["log"]) + " " + rng(cols[v].get("span_range")),
                    "terrain GPU " + tag(cols[v]["terrain"], sha, cols[v]["log"]) + " " + rng(cols[v].get("terrain_range")),
                    "box RTX 4060 shared with other lanes: spread is large, not an XTX number"]
            for j, t in enumerate(text):
                d.text((x0 + 6, 4 + j * 15), t, fill=(235, 235, 235))
            im = imgs.get(v)
            if not im:
                continue
            sheet.paste(im.resize((thumb_w, thumb_h), Image.LANCZOS), (x0, cap_h))
            w, h = im.size   # 2x crop row: native pixels (centre-lower), nearest-neighbour 2x
            cx, cy = w // 2 - thumb_w // 4, int(h * 0.62) - ch // 4
            crop = im.crop((cx, cy, cx + thumb_w // 2, cy + ch // 2)).resize((thumb_w, ch), Image.NEAREST)
            sheet.paste(crop, (x0, cap_h + thumb_h + 3))
        p = out / f"sheet_{m}_{lab}.png"
        sheet.save(p)
        sheets.append(p)
    return sheets


def evidence(log_path, identity_path, after_frame=0):
    import terrain_perf_report as tpr
    return tpr.from_log(Path(log_path).read_text(encoding="utf-8"), json.loads(Path(identity_path).read_text(encoding="utf-8")), after_frame)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("rows")
    r.add_argument("--missions", nargs="*")
    r.add_argument("--variants", default="ABC")
    a = sub.add_parser("assemble")
    a.add_argument("run_dir", nargs="+")
    a.add_argument("out")
    a.add_argument("--sha", required=True)
    e = sub.add_parser("evidence")
    e.add_argument("log")
    e.add_argument("identity")
    e.add_argument("--after-frame", type=int, default=0)
    args = ap.parse_args(argv)
    if args.cmd == "rows":
        for row in build_rows(args.missions, args.variants):
            print(row)
    elif args.cmd == "assemble":
        for p in assemble(args.run_dir, args.out, args.sha):
            print(p)
    else:
        print(json.dumps(evidence(args.log, args.identity, args.after_frame), indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

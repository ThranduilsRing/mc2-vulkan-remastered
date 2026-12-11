#!/usr/bin/env python3
"""TERRAIN-04.1 sheet driver: config-only A/B/C sweep (no engine edit, no default change).

Variants are MC2_OPTIONS_OVERRIDE strings on the SAME exe (A = shipped defaults, B = Low-preset terrain cliff,
C = B plus the shadow keep bit). NOTE B/C are NOT terrain-only: BaseQuality<2 is lowCost() (shadows, vegetation, fog,
water quality, wide HDR formats, cubic upscale; see plans/TERRAIN-04.1-astra-1210b.md section 2). The sheet captions say so.

  rows                     print the tools/box_run.py rows (captures + GPU-ms pose runs), interleaved A/B/C per mission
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
PARK_FRAME = 100
GPU_DURATION = 60
GPU_SKIP = 1      # warm-up windows dropped (box_gpu_passes SKIP_WINDOWS is 2; a 4K run has few windows)
GPU_SETTLE = 60


def box_name(row):
    """The row's output dir name in tools/box_run.py (`tr -c 'A-Za-z0-9._-' _`)."""
    return re.sub(r"[^A-Za-z0-9._-]", "_", row)


def capture_row(mission, variant):
    stem, _ = MISSIONS[mission]
    ov = VARIANTS[variant][0]
    return f"capture:{mission}:{stem}" + (f":MC2_OPTIONS_OVERRIDE={ov}" if ov else "") + f"@{RES}"


def gpu_row(mission, variant):
    _, poses = MISSIONS[mission]
    ov = VARIANTS[variant][0]
    env = f"MC2_OPTIONS_OVERRIDE={ov} " if ov else ""
    pose_args = " ".join(f"--pose {mission}={lab}={x},{y},{rot},{proj},{alt}@{PARK_FRAME}" for lab, x, y, rot, proj, alt in poses)
    return (f"gpu:{env}PF_RES={RES} PF_SETTLE={GPU_SETTLE} PF_SKIP={GPU_SKIP} python3 tools/box_gpu_passes.py run --install $I "
            f"--out $OUT/gp_{mission}_{variant} --name gp --duration {GPU_DURATION} {pose_args}")


def build_rows(missions=None, variants="ABC", kinds=("capture", "gpu")):
    rows = []
    for m in (missions or MISSIONS):
        for kind in kinds:   # interleaved A/B/C within each kind, same exe
            for v in variants:
                rows.append(capture_row(m, v) if kind == "capture" else gpu_row(m, v))
    return rows


def gpu_stats(gp_json):
    """{pose label: {'span_p50', 'terrain_p50', 'n'}} from a box_gpu_passes gp.json; None where NOT MEASURED."""
    out = {}
    for p in gp_json.get("poses", []):
        sc = p.get("scopes", {})

        def p50(name):
            s = sc.get(name)
            return s["p50"] if s and s.get("measured") else None
        out[p["label"]] = {"span_p50": p50("Frame.span"), "terrain_p50": p50("VKIsl.Terrain"),
                           "n": sc.get("Frame.span", {}).get("n", 0), "rc": p.get("rc")}
    return out


def tag(value, sha, log):
    return f"{value:.2f} ms [{sha}, {log}, MEASURED]" if value is not None else f"NOT MEASURED [{sha}, {log}, NOT RUN]"


def find_row_dir(run_dir, row):
    d = Path(run_dir) / box_name(row)
    return d if d.is_dir() else None


def collect(run_dir, sha, missions=None):
    """{(mission, pose): {variant: {'png', 'span', 'terrain', 'log', 'sha'}}} from a finished box run dir."""
    table = {}
    for m in (missions or MISSIONS):
        _, poses = MISSIONS[m]
        for v in VARIANTS:
            cap = find_row_dir(run_dir, capture_row(m, v))
            hits = sorted(Path(run_dir).rglob(f"gp_{m}_{v}/gp.json"))
            gp = hits[0] if hits else None
            stats = gpu_stats(json.loads(gp.read_text(encoding="utf-8"))) if gp else {}
            for lab, *_ in poses:
                png = None
                if cap:
                    c = sorted(cap.rglob(f"*{lab}*.png"))
                    png = c[0] if c else None
                st = stats.get(lab, {})
                table.setdefault((m, lab), {})[v] = {"png": png, "span": st.get("span_p50"), "terrain": st.get("terrain_p50"),
                                                     "log": f"gp_{m}_{v}/gp.json" if gp else "no-log", "sha": sha}
    return table


def table_md(table, sha):
    lines = ["| mission | pose | variant | whole-frame GPU p50 | VKIsl.Terrain p50 |", "|---|---|---|---|---|"]
    for (m, lab), cols in table.items():
        for v, c in cols.items():
            lines.append(f"| {m} | {lab} | {v} | {tag(c['span'], sha, c['log'])} | {tag(c['terrain'], sha, c['log'])} |")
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
        cap_h = 100
        ch = thumb_h // 2
        sheet = Image.new("RGB", (thumb_w * 3, cap_h + thumb_h + ch + 6), (18, 18, 18))
        d = ImageDraw.Draw(sheet)
        for i, v in enumerate("ABC"):
            x0 = i * thumb_w
            cap = VARIANTS[v][1]
            text = [f"{m} {lab}  variant {v}", cap[:125], cap[125:250],
                    "whole-frame GPU " + tag(cols[v]["span"], sha, cols[v]["log"]),
                    "terrain GPU " + tag(cols[v]["terrain"], sha, cols[v]["log"])]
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
    r.add_argument("--kinds", nargs="*", default=["capture", "gpu"])
    a = sub.add_parser("assemble")
    a.add_argument("run_dir")
    a.add_argument("out")
    a.add_argument("--sha", required=True)
    e = sub.add_parser("evidence")
    e.add_argument("log")
    e.add_argument("identity")
    e.add_argument("--after-frame", type=int, default=0)
    args = ap.parse_args(argv)
    if args.cmd == "rows":
        for row in build_rows(args.missions, args.variants, tuple(args.kinds)):
            print(row)
    elif args.cmd == "assemble":
        for p in assemble(args.run_dir, args.out, args.sha):
            print(p)
    else:
        print(json.dumps(evidence(args.log, args.identity, args.after_frame), indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

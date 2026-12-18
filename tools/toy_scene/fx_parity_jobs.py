#!/usr/bin/env python3
"""fx_parity_jobs.py -- the toy side of the per-effect parity sweep (MECHS-FX-08): toy jobs from a game fire capture, then one table.

    fx_parity_jobs.py jobs   --game-dir DIR --effect ppc --tag low12 --camera 90,12,520 --cam-target 0,181.3,0 \
                             --fx-line mx,my,mh,tx,ty,th [--max-age 3] [--frames seq_0007,seq_0010] --out JOBS.json --manifest MANIFEST.json
    fx_toy_batch.py JOBS.json --exe <mc2_toy_scene> --cwd <install-like dir> --out TOYDIR          (existing runner, one GPU hold)
    fx_parity_jobs.py report --manifest MANIFEST.json --game-dir DIR --toy-dir TOYDIR --out OUTDIR [--game-bg-dir NO_FIRE_DIR] [--game-bg seq_0001.png ...]

WHAT: `jobs` reads the game capture's per-frame age since the last forced volley (fx_ages.py: MC2_FX_FORCE_SPAWN + MC2_LOG=1 run of
scripts/run_frame_sequence.py) and writes, per frame, a toy fire job and a toy no-fire background job at the same --time (water and
the scene clock animate with time), plus a manifest that pairs each game frame with its toy pair. `report` runs fx_parity.compare on
every pair and writes OUTDIR/parity.csv, OUTDIR/parity.md (one row per frame, one summary row per effect: median px_diff, IoU and
length ratio) and the pick sheets. With --game-bg-dir, capture the same paused tick and fixed camera with forced fire
disabled. The report pairs matching PNG names by default and checks the game sidecars before measuring.
WHY: toy-fx-8 hand-built the laser/SRM jobs (parity_jobs/mc2_01_laser_srm*.json); MECHS-FX-08 needs the same for mlaser, pulse, PPC,
explosion and smoke, and a summary the owner can read per effect. The camera and the fx line come from the game run (FX_FORCE_SPAWN log
lines give muzzle and hit points; the toy yaw is the game rot), never guessed here.
"""
from __future__ import annotations

import argparse
import csv
import importlib.util
import json
import statistics
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
# effect name -> the toy's --fx value (tools/toy_scene/toy_fx.cpp kPresets / kStaticPresets)
EFFECTS = {"mlaser": "mlaser", "laser": "laser", "pulse": "pulse", "mpulse": "mpulse", "ppc": "ppc", "missile": "missile",
           "explosion": "explosion", "smoke": "smoke"}
SCENE = "--headless --no-ui --scene patch --bare --patch 49 --crop 2560 --preset mc2_01 --res {res} --capture-at 20"
# Provisional bars (not owner-set): parity "match" needs every frame of the effect within them; report them, never tune them to pass.
PX_DIFF_MAX = 25.0
IOU_MIN = 0.5
LEN_RATIO_TOL = 0.2
# Validity guards (not look bars): an effect mask is a bolt or a puff, never a large part of the frame. A bigger mask means the
# no-fire frame is not the same scene (moved mechs, camera, HUD) and the numbers are about clutter, not the effect.
MASK_FRAC_MAX = 0.02
BG_QUIET = 3.0   # s: a no-fire frame must have no volley this recent (effect lifetime) and must precede the fire frame
AGE_TOL = 0.02   # s: toy --time vs the game frame's age since its volley


def _load(name):
    spec = importlib.util.spec_from_file_location(name, HERE / f"{name}.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def camera_from_pose(pose: dict, mech_pos: "tuple[float, float]") -> "tuple[str, str]":
    """Game camera pose record (pose.json bookmark: pos x,y, rot, proj, alt) + the firing mech's world x,y -> toy (--camera, --cam-target).

    The game Camera fields are the toy's: rot = cameraRotation, proj = projectionAngle (elevation), alt = cameraAltitude (orbit distance),
    pos = the orbit target. The toy yaw is the game rot (the +180 of toy-fx-8 put the glow on the wrong side of the screen: 12-18 sheet) and the target is mech-relative (fx lines are), height 0 above ground.
    """
    x, y = pose["pos"][0], pose["pos"][1]
    yaw = pose["rot"] % 360.0
    cam = f"{yaw:g},{pose['proj']:g},{pose['alt']:g}"
    return cam, f"{x - mech_pos[0]:.1f},{y - mech_pos[1]:.1f},0"


def build_jobs(effect: str, tag: str, frames: "list[tuple[str, float]]", camera: str, cam_target: str, fx_line: str,
               res: str = "1920x1080") -> "tuple[list[dict], list[dict]]":
    """frames = [(game png name, age s)]. Returns (toy jobs, manifest rows)."""
    if effect not in EFFECTS:
        raise ValueError(f"unknown effect {effect!r}; known: {sorted(EFFECTS)}")
    view = f"{SCENE.format(res=res)} --camera {camera} --cam-target {cam_target}"
    jobs, manifest = [], []
    for name, age in frames:
        stem = Path(name).stem
        fire, bg = f"toy_{effect}_{tag}_{stem}.png", f"toybg_{effect}_{tag}_{stem}.png"
        line = f" --fx-line {fx_line}" if fx_line else ""
        jobs.append({"out": bg, "args": f"{view} --time {age:g}"})
        jobs.append({"out": fire, "args": f"{view} --fx {EFFECTS[effect]}{line} --time {age:g}"})
        manifest.append({"effect": effect, "tag": tag, "game": name, "age": age, "toy": fire, "toy_bg": [bg]})
    return jobs, manifest


def check_isolation(game_dir: Path, m: dict, game_bg: list[str], bg_dir: Path | None = None) -> str:
    """Check fire age and the provenance of the corresponding game backgrounds."""
    ages = _load("fx_ages")
    fire_meta = ages.metadata(game_dir, m["game"])
    t = fire_meta.get("sim_identity", {}).get("scenario_time")
    fires = ages.fire_times(game_dir)
    if t is None or not fires:
        return "WRONG AGE: no scenario_time/volley log for the game frame"
    past = [f for f in fires if f <= t + 1e-6]
    if not past or abs((t - max(past)) - m["age"]) > AGE_TOL:
        return f"WRONG AGE: game frame age {t - max(past) if past else None} s vs manifest {m['age']} s"
    if bg_dir is not None:
        if bg_dir.resolve() == game_dir.resolve():
            return "BACKGROUND ARM: expected a separate no-fire directory"
        if not any(bg_dir.glob("*sequence.log")):
            return "BACKGROUND ARM: missing no-fire sequence log"
        if ages.fire_times(bg_dir):
            return "BACKGROUND ARM: forced fire recorded in the no-fire sequence"
        for b in game_bg:
            background = ages.metadata(Path(b).parent, Path(b).name)
            sim = background.get("sim_identity", {})
            fire_frame = fire_meta.get("sim_identity", {}).get("sim_frame")
            if fire_frame is None or sim.get("sim_frame") != fire_frame or sim.get("scenario_time") != t:
                return f"BACKGROUND TICK: {Path(b).name} differs from game tick {fire_frame} at {t} s"
            keys = ("mission", "cap_pos", "cap_rot", "cap_proj", "cap_alt")
            if any(fire_meta.get(key) is None or background.get(key) != fire_meta[key] for key in keys):
                return f"BACKGROUND POSE: {Path(b).name} differs from the fire mission or rendered camera"
        return ""
    for b in game_bg:
        bt = ages.scenario_time(game_dir, Path(b).name)
        recent = [bt - f for f in fires if bt is not None and 0 <= bt - f < BG_QUIET]
        if bt is None or recent or bt > t:
            return (f"BACKGROUND IS NOT PRE-VOLLEY: {Path(b).name} (scenario_time {bt}; a volley {min(recent):.2f} s earlier is still in flight)"
                    if recent else f"BACKGROUND IS NOT PRE-VOLLEY: {Path(b).name} (scenario_time {bt} is missing or after the fire frame {t})")
    return ""


def summarize(rows: "list[dict]") -> "list[dict]":
    """One row per effect+tag: medians over its frames, and a provisional verdict (every frame inside the bars)."""
    out = []
    keys = sorted({(r["effect"], r["tag"]) for r in rows})
    for eff, tag in keys:
        rs = [r for r in rows if r["effect"] == eff and r["tag"] == tag]
        err = next((r["error"] for r in rs if r.get("error")), None)
        if err:
            out.append({"effect": eff, "tag": tag, "frames": len(rs), "verdict": "INVALID: " + err.split(":")[0]})
            continue
        ok_rows = [r for r in rs if r.get("px_diff_pct") is not None]
        cluttered = [r for r in ok_rows if max(r.get("game_px", 0), r.get("toy_px", 0)) > MASK_FRAC_MAX * r.get("frame_px", 1920 * 1080)]
        if cluttered:
            out.append({"effect": eff, "tag": tag, "frames": len(rs), "verdict": f"INVALID: MASK COVERS > {MASK_FRAC_MAX:.0%} OF FRAME "
                        f"(background is not the same scene; {len(cluttered)}/{len(rs)} frames)"})
            continue
        if not ok_rows:
            out.append({"effect": eff, "tag": tag, "frames": len(rs), "verdict": "NO EFFECT PIXELS"})
            continue
        def ratio(r):
            return r["toy_len_px"] / r["game_len_px"] if r["game_len_px"] else float("nan")
        frame_ok = [r["px_diff_pct"] <= PX_DIFF_MAX and r["iou"] >= IOU_MIN and abs(ratio(r) - 1.0) <= LEN_RATIO_TOL for r in ok_rows]
        out.append({"effect": eff, "tag": tag, "frames": len(rs),
                    "px_diff_pct": round(statistics.median(r["px_diff_pct"] for r in ok_rows), 2),
                    "iou": round(statistics.median(r["iou"] for r in ok_rows), 4),
                    "len_ratio": round(statistics.median(ratio(r) for r in ok_rows), 3),
                    "verdict": "match" if all(frame_ok) and len(ok_rows) == len(rs) else "MISMATCH"})
    return out


def write_report(rows: "list[dict]", summary: "list[dict]", out: Path) -> None:
    cols = ["effect", "tag", "game", "age", "toy", "game_px", "toy_px", "iou", "px_diff_pct", "px_over_8_pct", "game_len_px", "toy_len_px", "error"]
    with open(out / "parity.csv", "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=cols, extrasaction="ignore")
        w.writeheader()
        w.writerows(rows)
    md = ["# Toy vs game effect parity (MECHS-FX-08)", "",
          f"Provisional bars: px_diff <= {PX_DIFF_MAX:g}%, IoU >= {IOU_MIN:g}, length ratio within {LEN_RATIO_TOL:.0%} on every frame.", "",
          "| effect | view | frames | px_diff % (median) | IoU (median) | toy/game length | verdict |", "| --- | --- | --- | --- | --- | --- | --- |"]
    for s in summary:
        md.append(f"| {s['effect']} | {s['tag']} | {s['frames']} | {s.get('px_diff_pct', '-')} | {s.get('iou', '-')} | {s.get('len_ratio', '-')} | {s['verdict']} |")
    md += ["", "| effect | view | game frame | age s | px_diff % | IoU | game len | toy len | pick |", "| --- | --- | --- | --- | --- | --- | --- | --- | --- |"]
    for r in rows:
        md.append(f"| {r['effect']} | {r['tag']} | {r['game']} | {r['age']} | {r.get('px_diff_pct', '-')} | {r.get('iou', '-')} | "
                  f"{r.get('game_len_px', '-')} | {r.get('toy_len_px', '-')} | {r.get('pick', r.get('error', '-'))} |")
    (out / "parity.md").write_text("\n".join(md) + "\n")


def not_run(effect: str, tag: str, reason: str) -> dict:
    """A family with no valid pair is a row in the matrix, never an omission."""
    return {"effect": effect, "tag": tag, "frames": 0, "verdict": "NOT RUN: " + reason}


def cmd_jobs(a) -> int:
    if a.pose:
        marks = json.loads(a.pose.read_text())["bookmarks"]
        mark = next((m for m in marks if not a.bookmark or m["name"] == a.bookmark), None)
        if mark is None or not a.mech_pos:
            print("[fx_parity_jobs] --pose needs a matching bookmark and --mech-pos x,y", file=sys.stderr)
            return 1
        a.camera, a.cam_target = camera_from_pose(mark, tuple(float(v) for v in a.mech_pos.split(",")[:2]))
    if not a.camera or not a.cam_target:
        print("[fx_parity_jobs] need --camera and --cam-target, or --pose", file=sys.stderr)
        return 1
    ages = _load("fx_ages").ages(a.game_dir, a.max_age)
    want = {f if f.endswith(".png") else f + ".png" for f in a.frames.split(",") if f} if a.frames else None
    frames = [(n, age) for n, age, _t in ages if want is None or n in want]
    if not frames:
        print(f"[fx_parity_jobs] no fire frames with age <= {a.max_age} s in {a.game_dir}", file=sys.stderr)
        return 1
    jobs, manifest = build_jobs(a.effect, a.tag, frames, a.camera, a.cam_target, a.fx_line, a.res)
    old = json.loads(a.manifest.read_text()) if a.manifest.exists() else []
    old = [m for m in old if (m["effect"], m["tag"]) != (a.effect, a.tag)]   # re-running one effect replaces its rows only
    a.out.write_text(json.dumps(jobs, indent=1))
    a.manifest.write_text(json.dumps(old + manifest, indent=1))
    print(f"[fx_parity_jobs] {a.effect}/{a.tag}: {len(frames)} frames -> {len(jobs)} toy jobs ({a.out}), manifest {a.manifest}")
    return 0


def cmd_report(a) -> int:
    fxp = _load("fx_parity")
    a.out.mkdir(parents=True, exist_ok=True)
    rows = []
    for m in json.loads(a.manifest.read_text()):
        row = {k: m[k] for k in ("effect", "tag", "game", "age", "toy")}
        bg_names = m.get("game_bg") or a.game_bg
        if a.game_bg_dir is not None and not bg_names:
            bg_names = [m["game"]]
        game_bg = [str((a.game_bg_dir or a.game_dir) / b) for b in bg_names]
        paths = [a.game_dir / m["game"], a.toy_dir / m["toy"]] + [a.toy_dir / b for b in m["toy_bg"]] + [Path(p) for p in game_bg]
        missing = [str(p) for p in paths if not p.exists()]
        if not game_bg or missing:
            row["error"] = "missing " + (", ".join(missing) if missing else "game background (--game-bg)")
            rows.append(row)
            continue
        bad = check_isolation(a.game_dir, m, game_bg, a.game_bg_dir)
        if bad:
            row["error"] = bad
            rows.append(row)
            continue
        r = fxp.compare(str(a.game_dir / m["game"]), game_bg, str(a.toy_dir / m["toy"]), [str(a.toy_dir / b) for b in m["toy_bg"]], a.thr)
        name = f"{m['effect']}_{m['tag']}_{Path(m['game']).stem}"
        fxp.sheet(str(a.game_dir / m["game"]), str(a.toy_dir / m["toy"]), r, a.out / f"{name}_pick.png")
        row.update({k: v for k, v in r.items() if not k.startswith("_")}, pick=f"{name}_pick.png")
        rows.append(row)
    summary = summarize(rows) + [not_run(*n.split(":", 2)) for n in a.not_run]
    write_report(rows, summary, a.out)
    print((a.out / "parity.md").read_text())
    return 0 if summary and all(s["verdict"] == "match" for s in summary) else 1


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    j = sub.add_parser("jobs")
    j.add_argument("--game-dir", type=Path, required=True)
    j.add_argument("--effect", required=True, choices=sorted(EFFECTS))
    j.add_argument("--tag", required=True, help="view name, e.g. low12 / obl25")
    j.add_argument("--camera", default="", help="toy yaw,elev,dist (toy yaw = game rot); or use --pose")
    j.add_argument("--cam-target", default="")
    j.add_argument("--pose", type=Path, help="pose.json from the sweep; with --mech-pos derives --camera and --cam-target")
    j.add_argument("--bookmark", default="", help="bookmark name in --pose (default: first)")
    j.add_argument("--mech-pos", default="", help="firing mech world x,y (FX_FORCE_SPAWN bank mech=)")
    j.add_argument("--fx-line", default="", help="mx,my,mh,tx,ty,th from the game's FX_FORCE_SPAWN lines")
    j.add_argument("--frames", default="", help="comma list of game frames to keep (default: every frame with a volley behind it)")
    j.add_argument("--max-age", type=float, default=3.0)
    j.add_argument("--res", default="1920x1080")
    j.add_argument("--out", type=Path, required=True)
    j.add_argument("--manifest", type=Path, required=True)
    r = sub.add_parser("report")
    r.add_argument("--manifest", type=Path, required=True)
    r.add_argument("--game-dir", type=Path, required=True)
    r.add_argument("--toy-dir", type=Path, required=True)
    r.add_argument("--out", type=Path, required=True)
    r.add_argument("--game-bg-dir", type=Path, help="separate paused no-fire sequence at the same tick and camera")
    r.add_argument("--game-bg", nargs="*", default=[], help="background PNG names; with --game-bg-dir the default is each fire PNG's name")
    r.add_argument("--not-run", nargs="*", default=[], metavar="EFFECT:TAG:REASON", help="families with no valid pair: listed as NOT RUN rows")
    r.add_argument("--thr", type=int, default=12)
    a = ap.parse_args(argv)
    return cmd_jobs(a) if a.cmd == "jobs" else cmd_report(a)


if __name__ == "__main__":
    sys.exit(main())

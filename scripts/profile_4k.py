#!/usr/bin/env python3
"""4K per-frame CPU+GPU profile of the standing benchmark scenes, with a ranked hitch list.

PERF-03.1/.2: battle_bench_v1 day+night plus a live camera sweep on mc2_01 / mc2_10 / mc2_24. Every scene is one game run
launched through the run_battle_bench harness (frames.jsonl: per-frame cpu rows with phase/wait breakdown, gpu rows with
every pass). Output: <out>/profile-4k.json (per-frame lists kept), profile-4k.md, HITCHES.md.

    py -3 scripts/profile_4k.py run --exe <install>/mc2.exe --out G:/mc2-proofs/<lane> [--scenes battle-day,mc2_01,...]
    py -3 scripts/profile_4k.py analyze --out <dir>        # re-derive the reports from the kept frames.jsonl files
"""
from __future__ import annotations

import argparse
import json
import math
import os
import statistics
import sys
import threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_battle_bench as rbb  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
BOOKMARKS = ROOT / "tests/visual/bookmarks"
# Play-condition camera set per mission: mid oblique, the owner's pulled-back wolfman, two low cinematic angles.
CAMERA_SET = ("oblique_default", "wolfman", "low_horizon_0", "sun_facing_low")
STOCK_SCENES = ("mc2_01", "mc2_10", "mc2_24")
ALL_SCENES = ("battle-day", "battle-night") + STOCK_SCENES
HITCH_FLOOR_MS = 16.7
SKIP_S = 5.0               # seconds of CPU frame time after the clock row dropped: mission start streaming is hitch-5's (mission-start-hitch-4)
CPU_PARTS = {"wait_sealed_ms": ("wait_sealed_ms",), "wait_sim_ms": ("wait_sim_ms",), "wait_gpu_main_ms": ("wait_gpu_main_ms",),
             "walk.pres_ms": ("walk", "pres_ms"), "walk.extract_ms": ("walk", "extract_ms"), "walk.render_ms": ("walk", "render_ms"),
             "walk.draw_record_ms": ("walk", "draw_record_ms"), "tick_total_ms": ("tick_total_ms",)}
for _k in ("acquire_ms", "tail_ms", "hud_ms", "imgui_ms", "blit_ms", "submit_ms", "collect_ms", "boundary_ms", "composite_wait_ms", "queue_present_ms"):
    CPU_PARTS["pres." + _k] = ("pres", _k)


def camera_poses(mission):
    data = json.loads((BOOKMARKS / f"{mission}_camera.json").read_text(encoding="utf-8"))
    by = {b["name"]: b for b in data["bookmarks"]}
    return [by[n] | {"name": n} for n in CAMERA_SET]


def stock_scene(exe, directory, mission, size, dwell_s):
    """Live mission (native lighting, sim running), camera cycling the CAMERA_SET, 4K."""
    poses = camera_poses(mission)
    directory.mkdir(parents=True, exist_ok=True)
    channel = directory / "commands.txt"
    channel.write_text(f"bench_output {directory / 'frames.jsonl'}\n{rbb.view_command(poses[0])}\n", encoding="utf-8")
    declared = rbb.environment(channel, *size)
    declared = {k: v for k, v in declared.items() if k not in {
        "MC2_SIM_OVERLAP", "MC2_SIM_OVERLAP_AUDIT", "MC2_VULKAN_VALIDATION", "MC2_FORCE_DYNAMIC_BUILDINGS"}}
    env, record = rbb.capture.build_capture_env(rbb.SCENARIO, directory, 0, 30, False, declared)
    for key in ("MC2_VISUAL_BOOKMARK_CAPTURE", "MC2_VISUAL_CAPTURE_DIR", "MC2_VISUAL_CAPTURE_FRAME", "MC2_VISUAL_SETTLE"):
        env.pop(key, None)
    duration = int(dwell_s * len(poses)) + 4
    scenario = {"bookmarks": poses}
    done, errors = threading.Event(), []
    ack = channel.with_suffix(channel.suffix + ".ack")

    def drive():
        while not done.wait(0.1):
            if ack.exists() and "bench_view" in ack.read_text(encoding="utf-8", errors="replace") and "-> ok" in ack.read_text(encoding="utf-8", errors="replace"):
                break
        for mark in poses[1:]:
            if done.wait(dwell_s):
                return
            try:
                channel.write_text(rbb.view_command(mark) + "\n", encoding="utf-8")
            except Exception as exc:  # noqa: BLE001
                errors.append(str(exc))
                return
    thread = threading.Thread(target=drive, daemon=True)
    thread.start()
    try:
        result = rbb.runner.run_one(rbb.runner.RunConfig(exe=[str(exe)], profile="stock", stem=mission, duration=duration,
            heartbeat_timeout_load_s=180, heartbeat_timeout_play_s=15, grace_s=240, env_extra=env, show_window=True))
    finally:
        done.set()
        thread.join(timeout=2)
    (directory / "engine.log").write_text(result.stdout_text, encoding="utf-8")
    (directory / "environment.json").write_text(json.dumps(record, indent=2), encoding="utf-8")
    if result.exit_code or result.killed_by_timeout or not result.verdict.passed or errors:
        raise RuntimeError(f"{mission} run failed: exit={result.exit_code} verdict={result.verdict} {errors}")
    return scenario


def dist(values):
    d = rbb.distribution(values)
    return {k: (round(v, 4) if isinstance(v, float) else v) for k, v in d.items()} if d else None


def dig(row, path):
    for p in path:
        row = row.get(p, {}) if isinstance(row, dict) else {}
    return row if isinstance(row, (int, float)) else 0.0


def load_scene(directory):
    rows = rbb.read_frames(directory)
    clock = next((r["frame"] for r in rows if r["type"] == "clock"), None)
    first = clock if clock is not None else rows[0].get("frame", 0)
    cpu, elapsed = {}, 0.0
    for r in rows:
        if r["type"] == "cpu" and r["frame"] >= first:
            elapsed += r["ms"]
            if elapsed >= SKIP_S * 1000:
                cpu[r["frame"]] = r
    start = min(cpu) if cpu else 0
    gpu = {r["frame"]: r for r in rows if r["type"] == "gpu" and r["frame"] >= start and r.get("recorded") == r.get("valid")}
    views = [r for r in rows if r["type"] == "view"]
    return cpu, gpu, views


def attribute_cpu(row, med):
    best = max(((dig(row, p) - med[k], k) for k, p in CPU_PARTS.items()), default=(0, "unattributed"))
    return best[1] if best[0] > 0.25 else "unattributed(main-thread work not in a phase counter)", round(best[0], 3)


def attribute_gpu(row, med):
    best = max(((v - med.get(k, 0), k) for k, v in row["passes"].items() if k not in rbb.NESTED_GPU_SCOPES), default=(0, "unattributed"))
    return best[1], round(best[0], 3)


def analyze_scene(name, directory, meta):
    cpu, gpu, views = load_scene(directory)
    frames = sorted(cpu)
    cpu_ms = [cpu[f]["ms"] for f in frames]
    gpu_frames = sorted(gpu)
    gpu_ms = [gpu[f]["ms"] for f in gpu_frames]
    cpu_med = statistics.median(cpu_ms)
    gpu_med = statistics.median(gpu_ms)
    scopes = sorted({k for f in gpu_frames for k in gpu[f]["passes"]})
    pass_med = {k: statistics.median([gpu[f]["passes"].get(k, 0) for f in gpu_frames]) for k in scopes}
    part_med = {k: statistics.median([dig(cpu[f], p) for f in frames]) for k, p in CPU_PARTS.items()}
    top = [k for k in scopes if k not in rbb.NESTED_GPU_SCOPES]
    pass_tbl = {k: dist([gpu[f]["passes"].get(k, 0) for f in gpu_frames]) for k in top}
    hitches = []
    pose_of = lambda fr: next((v for v in reversed(views) if v["frame"] <= fr), None)  # noqa: E731
    for f in frames:
        c = cpu[f]["ms"]
        g = gpu[f]["ms"] if f in gpu else None
        c_hit = c > max(2 * cpu_med, HITCH_FLOOR_MS)
        g_hit = g is not None and g > max(2 * gpu_med, HITCH_FLOOR_MS)
        if c_hit:
            zone, ex = attribute_cpu(cpu[f], part_med)
            hitches.append({"scene": name, "frame": f, "kind": "cpu", "ms": c, "median_ms": cpu_med, "excess_ms": c - cpu_med, "zone": zone, "zone_excess_ms": ex,
                            "ticks": cpu[f].get("ticks"), "pose": (lambda v: None if not v else [v["pos"], v["yaw"], v["alt"], v["pitch"], f - v["frame"]])(pose_of(f))})
        if g_hit:
            zone, ex = attribute_gpu(gpu[f], pass_med)
            hitches.append({"scene": name, "frame": f, "kind": "gpu", "ms": g, "median_ms": gpu_med, "excess_ms": g - gpu_med, "zone": zone, "zone_excess_ms": ex,
                            "pose": (lambda v: None if not v else [v["pos"], v["yaw"], v["alt"], v["pitch"], f - v["frame"]])(pose_of(f))})
    return {"scene": name, "meta": meta, "frames": len(frames), "cpu_frame": dist(cpu_ms), "gpu_frame": dist(gpu_ms), "passes": pass_tbl,
            "cpu_over_16_7": sum(v > 16.7 for v in cpu_ms), "gpu_over_16_7": sum(v > 16.7 for v in gpu_ms),
            "per_frame": {"frame": frames, "cpu_ms": [round(v, 4) for v in cpu_ms],
                          "gpu_ms": [round(gpu[f]["ms"], 4) if f in gpu else None for f in frames]},
            "hitches": hitches}


def rank_hitches(scenes):
    groups = {}
    for s in scenes:
        for h in s["hitches"]:
            g = groups.setdefault((h["kind"], h["zone"]), {"kind": h["kind"], "zone": h["zone"], "count": 0, "excess": 0.0, "max_ms": 0.0, "scenes": {}, "repro": None})
            g["count"] += 1
            g["excess"] += h["excess_ms"]
            if h["ms"] > g["max_ms"]:
                g["max_ms"], g["repro"] = h["ms"], f"{h['scene']} frame {h['frame']} pose {h['pose']}"
            g["scenes"][h["scene"]] = g["scenes"].get(h["scene"], 0) + 1
    return sorted(groups.values(), key=lambda g: g["excess"], reverse=True)


def write_reports(out, sha, scenes, note):
    ranked = rank_hitches(scenes)
    (out / "profile-4k.json").write_text(json.dumps({"schema": "profile-4k/1", "sha": sha, "note": note, "scenes": scenes, "ranked_hitches": ranked}, indent=1), encoding="utf-8")
    md = [f"# 4K profile (main {sha})", "", note, "",
          "| Scene | frames | CPU p50 | CPU p99 | CPU max | GPU p50 | GPU p99 | GPU max | cpu >16.7 | gpu >16.7 |", "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
    for s in scenes:
        c, g = s["cpu_frame"], s["gpu_frame"]
        md.append(f"| {s['scene']} | {s['frames']} | {c['median_ms']:.2f} | {c['p99_ms']:.2f} | {c['max_ms']:.2f} | {g['median_ms']:.2f} | {g['p99_ms']:.2f} | {g['max_ms']:.2f} | {s['cpu_over_16_7']} | {s['gpu_over_16_7']} |")
    md += ["", "## GPU passes per scene (top-level scopes, p50 / p99 / max ms)", ""]
    for s in scenes:
        md += [f"### {s['scene']}", "", "| pass | p50 | p99 | max |", "|---|---:|---:|---:|"]
        rows = sorted(s["passes"].items(), key=lambda kv: kv[1]["median_ms"], reverse=True)[:14]
        md += [f"| {k} | {v['median_ms']:.3f} | {v['p99_ms']:.3f} | {v['max_ms']:.3f} |" for k, v in rows] + [""]
    md += ["Per-frame lists: profile-4k.json (`per_frame`); raw rows: <scene>/frames.jsonl."]
    (out / "profile-4k.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    hl = ["# Ranked hitch list", "", "Frames above max(2x scene median, 16.7 ms), CPU and GPU separately, attributed to the phase/pass with the largest excess over its own median; ranked by summed excess ms (= count x excess).",
          "", "| rank | kind | zone | count | summed excess ms | worst ms | per scene | repro (worst frame) |", "|---:|---|---|---:|---:|---:|---|---|"]
    for i, g in enumerate(ranked, 1):
        hl.append(f"| {i} | {g['kind']} | {g['zone']} | {g['count']} | {g['excess']:.1f} | {g['max_ms']:.1f} | {g['scenes']} | {g['repro']} |")
    (out / "HITCHES.md").write_text("\n".join(hl) + "\n", encoding="utf-8")
    return ranked


def run(args):
    os.environ.setdefault("MC2_HARNESS_GPU", args.gpu)   # the XTX timing owner: RX 7900 XTX, engine not core-pinned
    os.environ.setdefault("MC2_NO_CPU_PIN", "1")
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    exe = args.exe.resolve()
    scenario = json.loads(rbb.SCENARIO.read_text(encoding="utf-8"))
    size = (args.width, args.height)
    names = args.scenes.split(",")
    results = []
    for name in names:
        d = out / name
        if (d / "frames.jsonl").exists():
            print(f"[profile-4k] {name}: kept", flush=True)
            continue
        print(f"[profile-4k] {name} {size}", flush=True)
        with rbb.host_lease.shared_window():
            rbb.host_lease.acquire("profile-4k")
            with rbb.hold_install(exe.parent):
                if name.startswith("battle-"):
                    rbb.verify_runtime = lambda log, sha: None   # exe sha is recorded, not forced to HEAD
                    rbb.perf_run(exe, d, scenario, name.split("-")[1], size, args.duration, "0" * 40)
                else:
                    stock_scene(exe, d, name, size, args.dwell)
    return analyze(args)


def analyze(args):
    out = args.out.resolve()
    sha = args.sha or "unknown"
    scenes = []
    for name in args.scenes.split(","):
        d = out / name
        if (d / "frames.jsonl").exists():
            scenes.append(analyze_scene(name, d, {"width": args.width, "height": args.height, "dwell_s": args.dwell}))
    note = (f"{args.width}x{args.height} windowed off-screen on the lane GPU (render cost identical to fullscreen, present excluded from GPU span); first {SKIP_S:.0f} s "
            f"after the mission clock dropped. CPU = frame work before the FPS cap (cap disabled, vsync off).")
    ranked = write_reports(out, sha, scenes, note)
    for g in ranked[:6]:
        print(f"[profile-4k] hitch {g['kind']} {g['zone']}: n={g['count']} excess={g['excess']:.1f}ms worst={g['max_ms']:.1f}")
    return 0


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="cmd", required=True)
    for n in ("run", "analyze"):
        s = sub.add_parser(n)
        s.add_argument("--exe", type=Path)
        s.add_argument("--out", type=Path, required=True)
        s.add_argument("--scenes", default=",".join(ALL_SCENES))
        s.add_argument("--width", type=int, default=3840)
        s.add_argument("--height", type=int, default=2160)
        s.add_argument("--dwell", type=float, default=8.0, help="seconds per camera pose on the stock scenes")
        s.add_argument("--duration", type=int, default=30, help="battle scenes: seconds (the bench cycles its 4 views over it)")
        s.add_argument("--gpu", default="xtx", choices=("xtx", "2070"))
        s.add_argument("--sha", help="main sha the exe was built from, recorded in the report")
    args = p.parse_args()
    return run(args) if args.cmd == "run" else analyze(args)


if __name__ == "__main__":
    raise SystemExit(main())

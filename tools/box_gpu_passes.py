#!/usr/bin/env python3
"""GPU pass table for the box: the `gpu-passes` row of tools/box_run.py.

    box_gpu_passes.py run --install DIR --out DIR [--name gpu_passes]   # fixed poses, off-screen, own fresh log dir
    box_gpu_passes.py compare BASE.json TIP.json                         # per-pass ratios; under-sampled passes are NOT MEASURED
    box_gpu_passes.py run --install DIR --out DIR --poses owner4k [--baseline BASELINE.json]
                                                                        # PC/XTX advisory GPU-ms row: owner_100933 + wolfman, 4K, parked

Source is the engine's `[VK_GPU_PASSES v1]` line (one window mean per 120 frames). A sample is one window mean after the
first --skip-windows warm-up windows. Ratios only: the box is not a ms source (lane rules).
Only this run's own logs count: the run wipes its dir first and a log older than the run start is ignored.
owner4k (docs/merge-queue-v2.md "GPU profiling"): two parked 4K poses through tools/tracy_capture_compare.py; --baseline compares
with the stored baseline of this machine and prints WARN when Frame.span p50 grew more than WARN_SPAN_PCT (advisory: exit 0). A
missing baseline is stored from this run.
"""
import argparse
import json
import math
import os
import platform
import re
import shutil
import sqlite3
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.append(str(ROOT / "scripts"))
import console_child  # noqa: E402  (windowless console children without a conhost each)

POSES = (("mc2_01", "day"), ("mc2_10", "night"), ("mc2_24", "battle"))
NV_BOOKMARKS = {"mc2_01": "mc2_01_saved_074832", "mc2_10": "mc2_10_saved_204523",
                "mc2_24": "mc2_24_camera"}
# The owner's parked 4K poses, camera parked at frame 30000 like the perf studies so the scene is dense and settled.
OWNER_POSES = (("mc2_01", "owner_100933", "3604.4360,648.5728,-174.5,20.375,1729.8385@30000"),
               ("mc2_10", "wolfman", "-2880,2752,0,60,6000@30000"))
PARK_SETTLE = 200    # frames after the park before a window counts
WARN_SPAN_PCT = 10   # advisory: tip/baseline Frame.span p50 above +10% prints WARN
DURATION = 20
SKIP_WINDOWS = 2     # warm-up windows (240 frames) dropped
FLOOR = 6            # fewer samples than this: NOT MEASURED, no number
TAG = "[VK_GPU_PASSES v1] frame="


def parse_log(text, skip_windows=SKIP_WINDOWS, min_frame=0):
    """{scope: [window mean ms]}; header span/sum become Frame.span/Frame.sum. Windows with dropped/overflow timestamps are skipped,
    and so (parked poses) are windows before min_frame."""
    scopes, windows = {}, 0
    for line in text.splitlines():
        if TAG not in line:
            continue
        head, sep, tail = line.partition("|")
        f = dict(re.findall(r"(\w+)=([\d.]+)", head))
        if not sep or "n" not in f or "span_ms" not in f:
            continue
        windows += 1
        if windows <= skip_windows or int(f.get("frame", 0)) < min_frame or int(f.get("dropped", 0)) or int(f.get("overflow", 0)):
            continue
        scopes.setdefault("Frame.span", []).append(float(f["span_ms"]))
        scopes.setdefault("Frame.sum", []).append(float(f["sum_ms"]))
        scopes.setdefault("Frame.unattributed", []).append(float(f.get("unattributed_ms", 0)))
        for name, val in re.findall(r"(\S+?)=([\d.]+)\(x[\d.]+\)", tail):
            if name.startswith("VKIsl."):
                scopes.setdefault(name, []).append(float(val))
    return scopes


def collect_logs(root, since):
    """Text of every *.log under root written at or after `since` (epoch s); older files are stale and ignored."""
    out = []
    for p in sorted(Path(root).rglob("*.log")):
        if p.stat().st_mtime >= since:
            out.append(p.read_text(encoding="utf-8", errors="replace"))
    return "\n".join(out)


def pct(sorted_vals, q):
    return sorted_vals[max(0, math.ceil(q / 100 * len(sorted_vals)) - 1)]


def stats(values, floor=FLOOR):
    n = len(values)
    if n < floor:
        return {"n": n, "measured": False}
    s = sorted(values)
    return {"n": n, "measured": True, "mean": sum(s) / n, "p50": pct(s, 50), "p95": pct(s, 95)}


def table(result):
    lines = []
    for pose in result["poses"]:
        lines.append(f"[gpu-passes] pose={pose['mission']} ({pose['label']}) rc={pose['rc']} floor={result['floor']} (ms, window means; box is not a ms source)")
        if not pose["scopes"]:
            lines.append("  NOT MEASURED: no [VK_GPU_PASSES v1] windows in this run's own log")
            continue
        lines.append(f"  {'pass':<28}{'mean':>9}{'p50':>9}{'p95':>9}{'n':>5}")
        for name, st in sorted(pose["scopes"].items()):
            if st["measured"]:
                lines.append(f"  {name:<28}{st['mean']:>9.3f}{st['p50']:>9.3f}{st['p95']:>9.3f}{st['n']:>5}")
            else:
                lines.append(f"  {name:<28}{'NOT MEASURED':>27}{st['n']:>5}")
    return "\n".join(lines)


def run_pose(install, out, mission, duration, skip=SKIP_WINDOWS, ref_commit=None, *, pose=None, prefix=()):
    """One game run through run_smoke into a fresh dir under out; returns (rc, scopes values)."""
    d = Path(out) / mission
    if not prefix:
        shutil.rmtree(d, ignore_errors=True)   # the run's own log dir: nothing from an earlier run may be counted
    d.mkdir(parents=True)
    t0 = time.time() - 1
    env = dict(os.environ, MC2_SMOKE_ARTIFACT_ROOT=str(d))
    if pose:
        env.update(MC2_CAMERA_PARK=pose, MC2_DIAG_TAGS="VK_GPU_TRIS,CONFIG,DEVICE,PERF_COUNTERS")
        if os.name == "nt":
            env["MC2_VK_DEVICE"] = "2070"
        else:
            env.setdefault("MC2_VK_DEVICE", "NVIDIA")
    cmd = [*prefix, sys.executable, str(ROOT / "scripts" / "run_smoke.py"), "--mission", mission, "--duration", str(duration),
           "--keep-logs", "--exe", str(Path(install) / ("mc2.exe" if os.name == "nt" else "mc2"))]
    if pose and os.name == "nt":
        cmd += ["--gpu", "2070"]
    if os.environ.get("PF_RES"):   # WxH: the smoke default is 854x480
        env["MC2_WIDTH"], _, env["MC2_HEIGHT"] = os.environ["PF_RES"].partition("x")
    if ref_commit:   # the exe under test is not worktree HEAD (the before arm of an A/B)
        cmd += ["--ref-commit", ref_commit]
    p = subprocess.run(cmd, env=env, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
                       **console_child.child_kwargs(redirected=True))
    (d / "run_smoke.out").write_text(p.stdout, encoding="utf-8")
    (d / "run_smoke_tail.tsv").write_text(chr(10).join(p.stdout.splitlines()[-60:]) + chr(10), encoding="utf-8")
    if prefix and p.returncode:
        print("\n".join(p.stdout.splitlines()[-25:]), file=sys.stderr)
    log = collect_logs(d, t0)
    (d / "gpu_lines.tsv").write_text(chr(10).join(l for l in log.splitlines() if "[VK_GPU_PASSES" in l or "[VK_GPU_TRIS" in l or "[VK_DEVICE]" in l or "[CAMERA_PARK" in l or "[PERF_COUNTERS" in l or "[PERF v1]" in l or "[RESOLUTION" in l) + chr(10), encoding="utf-8")
    if pose:
        _, _, gpu_uuid = env["MC2_VK_DEVICE"].partition("@")
        if gpu_uuid and not re.search(rf"\[VK_DEVICE\] .*\buuid={re.escape(gpu_uuid)}\s", log, re.IGNORECASE):
            print(f"[nvprof] Vulkan did not confirm locked GPU {gpu_uuid}", file=sys.stderr)
            return 1, {}
        park = re.search(r"\[CAMERA_PARK v1\] frame=(\d+)", log)
        if not park:
            return 1, {}
        # PF_SETTLE / PF_SKIP: at 1080p+ the box runs ~10 fps and the harness caps a run at 30 s, so the default 200-frame settle and
        # 2 warm-up windows leave no window; a perf run may shorten both (every window's frame number stays in gpu_lines.tsv).
        settle = int(os.environ.get("PF_SETTLE", PARK_SETTLE))
        skip = int(os.environ.get("PF_SKIP", skip))
        return p.returncode, parse_log(log, skip, int(park[1]) + settle)
    return p.returncode, parse_log(log, skip)


def do_nvprof(a):
    install = Path(a.install).resolve()
    bookmark = a.bookmark or NV_BOOKMARKS.get(a.mission, a.mission)
    paths = (install / "saved_bookmarks", ROOT / "tests" / "visual" / "bookmarks")
    path = next((d / f"{bookmark}.json" for d in paths if (d / f"{bookmark}.json").is_file()), None)
    if path is not None:
        doc = json.loads(path.read_text(encoding="utf-8"))
        if doc["mission"] != a.mission:
            raise SystemExit(f"[nvprof] {path} belongs to {doc['mission']}, wanted {a.mission}")
        mark = doc["bookmarks"][0]
        pose = ",".join(str(v) for v in (*mark["pos"][:2], mark["rot"], mark["proj"], mark["alt"]))
    elif (a.mission, bookmark) == ("mc2_01", NV_BOOKMARKS["mc2_01"]):
        # Owner's saved bookmark 074832, used for timing rather than visual coverage.
        pose = "3670.9221,826.3621,86.5000,23.7500,869.2508"
    else:
        raise SystemExit(f"[nvprof] bookmark {bookmark!r} missing from {paths}")
    pose += "@120"
    nsys = shutil.which("nsys") or "/workspace/toolchains/nsight-systems/bin/nsys"
    out = Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=False)
    trace = out / "vulkan.nsys-rep"
    db = trace.with_suffix(".sqlite")
    prefix = [nsys, "profile", "--trace=vulkan,nvtx", "--vulkan-gpu-workload=batch", "--sample=none",
              "--cpuctxsw=none", "--export=sqlite", "-o", str(trace.with_suffix(""))]
    if a.gpu_index is not None:
        probe = subprocess.run([nsys, "profile", "--gpu-metrics-devices=help"], stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, **console_child.child_kwargs(redirected=True))
        if probe.returncode or "None of the installed GPUs are supported" in probe.stdout:
            print("[nvprof] device counters unavailable:\n" + probe.stdout)
        else:
            prefix += [f"--gpu-metrics-devices={a.gpu_index}"]
    # Nsight instrumentation can slow a scene enough to lose timing windows.
    rc, samples = run_pose(install, out / "timing", a.mission, a.duration, pose=pose)
    trace_rc, _ = run_pose(install, out, a.mission, a.duration, pose=pose, prefix=prefix)
    scopes = {name: stats(values) for name, values in samples.items()}
    result = {"floor": FLOOR, "duration_s": a.duration, "poses": [{"mission": a.mission, "label": bookmark,
              "pose": pose, "rc": rc, "scopes": scopes, "samples": samples}]}
    (out / "gpu_passes.json").write_text(json.dumps(result, indent=1), encoding="utf-8")
    report = table(result)
    (out / "gpu_passes.txt").write_text(report + "\n", encoding="utf-8")
    print(report)
    metrics = {}
    workloads = 0
    if db.is_file():
        with sqlite3.connect(f"{db.as_uri()}?mode=ro", uri=True) as con:
            tables = {name for name, in con.execute("SELECT name FROM sqlite_master WHERE type='table'")}
            if "VULKAN_WORKLOAD" in tables:
                workloads, = con.execute("SELECT COUNT(*) FROM VULKAN_WORKLOAD").fetchone()
            if {"GPU_METRICS", "TARGET_INFO_GPU_METRICS"} <= tables:
                metrics = dict(con.execute("SELECT metricName, avg(value) FROM GPU_METRICS "
                                           "JOIN TARGET_INFO_GPU_METRICS USING (typeId, metricId) GROUP BY metricName"))
    (out / "gpu_metrics.json").write_text(json.dumps({"scope": "whole capture, device-wide", "means": metrics}, indent=1),
                                         encoding="utf-8")
    print(f"[nvprof] trace={trace} Vulkan workloads={workloads} device metric series={len(metrics)}")
    return int(rc != 0 or trace_rc != 0 or not trace.is_file() or not workloads or not scopes.get("Frame.span", {}).get("measured"))


def run_parked(install, out, mission, label, pose, duration, skip=SKIP_WINDOWS):
    """One parked 4K pose through tools/tracy_capture_compare.py (it waits for the acknowledged park); returns (rc, scope values)."""
    d = Path(out) / label
    shutil.rmtree(d, ignore_errors=True)   # the run's own dir: nothing from an earlier run may be counted
    d.mkdir(parents=True)
    cmd = [sys.executable, str(ROOT / "tools" / "tracy_capture_compare.py"), "capture", "--install", install, "--arm", "vk",
           "--mission", mission, "--capture-arms", "visible0", "--seconds", str(duration), "--pose", pose, "-o", str(d / "capture.tracy"),
           "--env", "MC2_WIDTH=3840", "--env", "MC2_HEIGHT=2160", "--env", "MC2_FRAME_JOBS_WORKERS=1"]
    p = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
                       **console_child.child_kwargs(redirected=True))
    (d / "capture.out").write_text(p.stdout, encoding="utf-8")
    (d / "capture.tracy").unlink(missing_ok=True)   # the pass table comes from the game log; traces are never kept
    log = d / "capture.game.log"
    park = int(pose.rsplit("@", 1)[1]) if "@" in pose else 0
    return p.returncode, parse_log(log.read_text(encoding="utf-8", errors="replace") if log.exists() else "", skip, park + PARK_SETTLE)


def against_baseline(path, tip_path, tip):
    """Lines comparing with the stored baseline at `path`; none exists yet: store this run as the baseline (first owner4k run here)."""
    path = Path(path)
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(tip_path, path)
        return [f"[gpu-passes] baseline stored: {path} (refresh it only after the owner accepts a cost)"]
    return compare(json.loads(path.read_text(encoding="utf-8")), tip)


def do_run(a):
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    owner = a.poses == "owner4k"
    result = {"version": 1, "floor": a.floor, "skip_windows": a.skip_windows, "duration_s": a.duration, "parked": owner, "poses": []}
    custom = [(m, l, p) for m, _, rest in (x.partition("=") for x in a.pose) for l, _, p in [rest.partition("=")]] if a.pose else []
    for mission, label, *pose in (OWNER_POSES if owner else POSES):
        if custom:
            break
        context = None
        if owner:
            rc, scopes = run_parked(a.install, out / a.name, mission, label, pose[0], a.duration, a.skip_windows)
            d = out / a.name / label
            options = d / "capture.options.json"
            log = d / "capture.game.log"
            device = re.search(r'\[VK_DEVICE\] ([^\n]+)', log.read_text(encoding="utf-8", errors="replace") if log.exists() else "")
            context = {"machine": platform.node(), "device": device.group(1).strip() if device else None,
                       "options": json.loads(options.read_text(encoding="utf-8")).get("values") if options.exists() else None,
                       "resolution": [3840, 2160], "pose": pose[0]}
        else:
            rc, scopes = run_pose(a.install, out / a.name, mission, a.duration, a.skip_windows, a.ref_commit)
        result["poses"].append({"mission": mission, "label": label, "rc": rc,
                                "context": context,
                                "scopes": {k: stats(v, a.floor) for k, v in scopes.items()},
                                "samples": scopes})
    for mission, label, park in custom:   # --pose mission=label=x,y,rot,proj,alt@frame (1080p, 4 GPU-TRIS tags on)
        rc, scopes = run_pose(a.install, out / a.name / label, mission, a.duration, a.skip_windows, a.ref_commit, pose=park)
        result["poses"].append({"mission": mission, "label": label, "rc": rc, "context": None,
                                "scopes": {k: stats(v, a.floor) for k, v in scopes.items()}, "samples": scopes})
    (out / f"{a.name}.json").write_text(json.dumps(result, indent=1), encoding="utf-8")
    text = table(result)
    if a.baseline:
        text += "\n" + "\n".join(against_baseline(a.baseline, out / f"{a.name}.json", result))
    (out / f"{a.name}.txt").write_text(text + "\n", encoding="utf-8")
    print(text)
    measured = any(s["measured"] for p in result["poses"] for s in p["scopes"].values())
    if measured:
        return 0
    if a.not_measured_ok and all(p["rc"] == 0 for p in result["poses"]):
        print("[gpu-passes] NOT MEASURED (every pose ran clean; this host is not a ms source): not a failure under --not-measured-ok")
        return 0
    return 1


def compare(base, tip):
    """Lines of per-pass tip/base ratios; a pass with too few samples on either side prints NOT MEASURED."""
    lines = []
    tips = {p["mission"]: p for p in tip["poses"]}
    for bp in base["poses"]:
        tp = tips.get(bp["mission"])
        lines.append(f"[gpu-passes] A/B pose={bp['mission']} ({bp['label']}): tip/base ratio, <1 = tip faster")
        if not tp:
            lines.append("  NOT MEASURED: pose missing in tip")
            continue
        if base.get("parked") or tip.get("parked"):
            context = bp.get("context") or {}
            if (not base.get("parked") or not tip.get("parked") or bp["rc"] or tp["rc"]
                    or not context.get("device") or not context.get("options")
                    or context != tp.get("context")):
                lines.append("  NOT MEASURED: missing or mismatched machine/device/options/pose, or failed capture")
                continue
        lines.append(f"  {'pass':<28}{'mean x':>9}{'p50 x':>9}{'n base/tip':>12}")
        for name in sorted(set(bp["scopes"]) | set(tp["scopes"])):
            b, t = bp["scopes"].get(name), tp["scopes"].get(name)
            ns = f"{b['n'] if b else 0}/{t['n'] if t else 0}"
            if not (b and t and b["measured"] and t["measured"]):
                lines.append(f"  {name:<28}{'NOT MEASURED':>18}{ns:>12}")
                continue
            note = ""
            if bp["samples"].get(name) == tp["samples"].get(name):
                note = "  IDENTICAL SAMPLE LISTS (same exe or stale log?)"
            lines.append(f"  {name:<28}{t['mean'] / b['mean']:>9.3f}{t['p50'] / b['p50']:>9.3f}{ns:>12}{note}" if b["mean"] > 0 and b["p50"] > 0
                         else f"  {name:<28}{'base 0':>18}{ns:>12}")
        if base.get("parked"):   # the advisory GPU-ms row: parked poses only, the box A/B keeps its ratios-only output
            b, t = bp["scopes"].get("Frame.span"), tp["scopes"].get("Frame.span")
            if b and t and b["measured"] and t["measured"] and b["p50"] > 0:
                pct = (t["p50"] / b["p50"] - 1) * 100
                flag = f"WARN +{pct:.1f}% span (advisory, non-blocking)" if round(pct, 1) > WARN_SPAN_PCT else f"OK {pct:+.1f}% span"
                lines.append(f"  span p50 {b['p50']:.3f} -> {t['p50']:.3f} ms: {flag}")
    return lines


def do_compare(a):
    base = json.loads(Path(a.base).read_text(encoding="utf-8"))
    tip = json.loads(Path(a.tip).read_text(encoding="utf-8"))
    text = "\n".join(compare(base, tip))
    print(text)
    if a.out:
        Path(a.out).write_text(text + "\n", encoding="utf-8")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--install", required=True)
    r.add_argument("--out", required=True)
    r.add_argument("--name", default="gpu_passes")
    r.add_argument("--duration", type=int, default=DURATION)
    r.add_argument("--floor", type=int, default=FLOOR)
    r.add_argument("--ref-commit", help="commit the exe was built from when it is not worktree HEAD")
    r.add_argument("--skip-windows", type=int, default=SKIP_WINDOWS)
    r.add_argument("--pose", action="append", help="custom parked pose mission=label=x,y,rot,proj,alt@frame (repeatable; replaces the fixed poses)")
    r.add_argument("--not-measured-ok", action="store_true", help="A/B rows: every pass NOT MEASURED is reported, not failed; a pose that exits non-zero still fails")
    r.add_argument("--poses", choices=("box", "owner4k"), default="box", help="owner4k = the owner's parked 4K poses (PC/XTX)")
    r.add_argument("--baseline", help="owner4k: stored baseline json of this machine; WARN above +10%% span, a missing one is stored")
    n = sub.add_parser("nvprof", help="fixed-pose NVIDIA Vulkan capture with Nsight Systems")
    n.add_argument("--install", required=True)
    n.add_argument("--out", required=True)
    n.add_argument("--mission", required=True)
    n.add_argument("--bookmark", help="bookmark file stem (first camera in the file)")
    n.add_argument("--gpu-index", type=int, help="Nsight device index for device-wide counters")
    n.add_argument("--duration", type=int, default=30)
    n.set_defaults(fn=do_nvprof)
    r.set_defaults(fn=do_run)
    c = sub.add_parser("compare")
    c.add_argument("base")
    c.add_argument("tip")
    c.add_argument("--out")
    c.set_defaults(fn=do_compare)
    a = ap.parse_args(argv)
    return a.fn(a)


if __name__ == "__main__":
    sys.exit(main())

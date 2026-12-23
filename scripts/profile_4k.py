#!/usr/bin/env python3
"""4K per-frame CPU+GPU profile of the standing benchmark scenes, with a ranked hitch list.

PERF-03.1/.2: battle_bench_v1 day+night plus a live camera sweep on mc2_01 / mc2_10 / mc2_24. Every scene is one game run
launched through the run_battle_bench harness (frames.jsonl: per-frame cpu rows with phase/wait breakdown, gpu rows with
every pass). Output: <out>/profile-4k.json (per-frame lists kept), profile-4k.md, HITCHES.md.

    py -3 scripts/profile_4k.py run --exe <install>/mc2.exe --out E:/mc2-live/proofs/<lane> [--scenes battle-day,mc2_01,...]
    py -3 scripts/profile_4k.py analyze --out <dir>        # re-derive the reports from the kept frames.jsonl files
"""
from __future__ import annotations

import argparse
import collections
import contextlib
import json
import math
import os
import re
import shutil
import statistics
import subprocess
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import console_child  # noqa: E402
import run_battle_bench as rbb  # noqa: E402
from smoke_lib import build_freeze, gpu_contention, launch_queue, quiet_lease, render_options_pin  # noqa: E402
from smoke_lib.paths import onscreen_lock  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
BOOKMARKS = ROOT / "tests/visual/bookmarks"
# Play-condition camera set per mission: mid oblique, the owner's pulled-back wolfman, two low cinematic angles.
CAMERA_SET = ("oblique_default", "wolfman", "low_horizon_0", "sun_facing_low")
STOCK_SCENES = ("mc2_01", "mc2_10", "mc2_24")
# The owner's parked 4K poses (tools/box_gpu_passes.py OWNER_POSES): scene -> (mission, (x, y, yaw, pitch, altitude), park frame).
# The stock path settles through SKIP_S instead of parking the camera at the frame, so the park frame is recorded, not replayed.
OWNER_SCENES = {"owner_100933": ("mc2_01", (3604.4360, 648.5728, -174.5, 20.375, 1729.8385), 30000),
                "owner_wolfman": ("mc2_10", (-2880.0, 2752.0, 0.0, 60.0, 6000.0), 30000)}
STOCK_MISSIONS = tuple(f"mc2_{n:02d}" for n in range(1, 25))   # any of them is a scene; STOCK_SCENES are the ones a run without --scenes takes
ALL_SCENES = ("battle-day", "battle-night") + STOCK_SCENES + tuple(OWNER_SCENES)
# PERF-03.10 acceptance set (owner 12-12 17:24: 3 ms GPU at native 4096x2160 per required mission+pose, battles reported separately toward the
# same target). One pose per launch, so no first-pose carry-over; mc2_10 is the night pose of every earlier table.
ACCEPT_TARGET_MS = 3.0
ACCEPT_SCENES = ("mc2_01@p12", "mc2_01@p25", "mc2_10@p12+night", "mc2_10@p25+night", "mc2_24@p12", "mc2_24@p25", "battle-day", "battle-night")
PRESETS = {"accept-3ms": ACCEPT_SCENES}


def scene_names(text):
    """--scenes: comma list; a preset name expands in place (accept-3ms)."""
    return [s for part in text.split(",") for s in PRESETS.get(part, (part,))]


def acceptance_pinned(scenes_text):
    """True when the request is an acceptance run: an explicit preset, or a pose scene (name has @) from the set. Plain battle-day/battle-night
    are ordinary profiling scenes and keep the default 3840x2160."""
    parts = scenes_text.split(",")
    return any(p in PRESETS for p in parts) or any("@" in n and n in ACCEPT_SCENES for n in scene_names(scenes_text))


def accept_rows(scenes):
    """Acceptance table rows: (scene, GPU p50, GPU p95-or-p99, verdict vs ACCEPT_TARGET_MS, top three passes). Battles are reported, never PASS/FAIL."""
    rows = []
    for s in scenes:
        g = s["gpu_frame"]
        tail = g.get("p95_ms", g.get("p99_ms"))
        battle = s["scene"].startswith("battle")
        verdict = "REPORTED" if battle else ("PASS" if g["p50_ms"] <= ACCEPT_TARGET_MS else f"FAIL (+{g['p50_ms'] - ACCEPT_TARGET_MS:.2f})")
        if (s.get("meta") or {}).get("gpu_contention"):
            verdict = "REPORTED (GPU contended)" if battle else f"WARN (GPU contended, unqualified; p50 would be {verdict})"
        top = sorted(s["passes"].items(), key=lambda kv: kv[1]["p50_ms"], reverse=True)[:3]
        rows.append((s["scene"], g["p50_ms"], tail, verdict, ", ".join(f"{k} {v['p50_ms']:.2f}" for k, v in top)))
    return rows
MIN_SAMPLES = 1000         # valid frames per scene and metric below which a scene is rejected (PERF-03.1 plan thresholds)
MAX_MISSING_GPU = 0.01     # share of CPU frames without a complete GPU row
HITCH_FLOOR_MS = 16.7
SKIP_S = 5.0               # seconds of CPU frame time after the clock row dropped: mission start streaming is hitch-5's (mission-start-hitch-4)
CPU_PARTS = {"wait_sealed_ms": ("wait_sealed_ms",), "wait_sim_ms": ("wait_sim_ms",), "wait_gpu_main_ms": ("wait_gpu_main_ms",),
             "walk.pres_ms": ("walk", "pres_ms"), "walk.extract_ms": ("walk", "extract_ms"), "walk.render_ms": ("walk", "render_ms"),
             "walk.draw_record_ms": ("walk", "draw_record_ms"), "tick_total_ms": ("tick_total_ms",)}
for _k in ("acquire_ms", "tail_ms", "hud_ms", "imgui_ms", "blit_ms", "submit_ms", "collect_ms", "boundary_ms", "composite_wait_ms", "queue_present_ms"):
    CPU_PARTS["pres." + _k] = ("pres", _k)


def owner_pose(scene):
    mission, (x, y, rot, proj, alt), park = OWNER_SCENES[scene]
    return mission, {"name": scene, "pos": [x, y, 0], "rot": rot, "proj": proj, "alt": alt, "park_frame": park}


ELEVATION_POSES = {"p12": ("low_horizon_0", {"proj": 12}), "p25": ("oblique_default", {"proj": 25, "alt": 500}),
                   "p35": ("oblique_default", {}), "p60": ("wolfman", {})}   # PERF-03.10: one pose per scene, same position


def known_scene(name):
    """A scene of ALL_SCENES, or a stock mission, plain, as "<mission>-sweep" or at a pose (elevation_scene)."""
    mission, at, rest = name.partition("@")
    if at:
        poses, _, phase = rest.partition("+")
        return mission in STOCK_MISSIONS and phase in ("", "night") and all(k in ELEVATION_POSES for k in poses.split("_"))
    return name in ALL_SCENES or name.removesuffix("-soak") in ("battle-day", "battle-night") or name.removesuffix("-sweep") in STOCK_MISSIONS


def elevation_scene(name, install=None):
    """'<mission>@p12|p25|p35|p60[+night]' -> (mission, pose, night); '@p12_p25_p60' (PERF-54) -> a pose list in that order, one launch."""
    mission, _, rest = name.partition("@")
    keys, _, phase = rest.partition("+")
    poses = [next(p for p in camera_poses(mission, install) if p["name"] == ELEVATION_POSES[k][0]) | ELEVATION_POSES[k][1] | {"name": k}
             for k in keys.split("_")]
    return mission, poses if len(poses) > 1 else poses[0], phase == "night"


def camera_poses(mission, install=None):
    """The mission's own set, or for a mission without one the same angles over the place where the player's first unit starts (`install`/mission.fst)."""
    own = BOOKMARKS / f"{mission}_camera.json"
    by = {b["name"]: b for b in json.loads(own.read_text(encoding="utf-8"))["bookmarks"]} if own.is_file() else {}
    if not set(CAMERA_SET) <= set(by):
        if install is None:
            raise ValueError(f"{mission} has no camera set in {BOOKMARKS}; its start place comes from the install's mission.fst")
        x, y = player_start(Path(install) / "mission.fst", mission)
        by = {n: {"pos": [x, y, 0], "rot": rot, "proj": proj, "alt": alt} for n, rot, proj, alt in START_POSES}
    return [by[n] | {"name": n} for n in CAMERA_SET]


START_POSES = (("oblique_default", 45, 35, 1200), ("wolfman", 45, 60, 6000), ("low_horizon_0", 0, 10, 150), ("sun_facing_low", 45, 12, 150))   # as mc2_24's set


def player_start(archive, mission):
    sys.path.insert(0, str(ROOT / "tools" / "mc2data"))
    import stock_missions
    data, members = stock_missions.fst_members(Path(archive))
    member = next((row for row in members if row[0].lower() == f"data/missions/{mission}.fit"), None)
    text = (stock_missions.fst_blob(data, *member[1:]) or b"").decode("latin-1") if member else ""
    for part in re.findall(r"(?ms)^\[Part\d+\](.*?)(?=^\[|\Z)", text):
        at = [re.search(rf"(?m)^f Position{axis}\s*=\s*(\S+)", part) for axis in "XY"]
        if re.search(r"(?mi)^b PlayerPart\s*=\s*(?:TRUE|1)\b", part) and all(at):
            return float(at[0][1]), float(at[1][1])
    raise ValueError(f"no player unit for {mission} in {archive}")


SWEEP_LEAD_FRAMES = 600
SWEEP_FRAMES = 400
# PERF-54 (plans/PERF-54-first-pose-intro-camera-fix-1217.md): stock missions open in a scripted intro whose camera overrides bench_view.
# skip_intro at +30 (after the script's setMovieMode, which clears a same-frame skip), first pose after the skip's own camera move settles.
INTRO_SKIP_AT = 30
FIRST_POSE_AT = 300
POSE_SETTLE_FRAMES = 30          # frames after a pose command before its drawn camera must match
CAMERA_TOL = {"pos": 2.0, "pitch": 0.5, "yaw": 0.5, "alt": 1.0}


def _pose_windows(rows):
    """-> views, cams, [(i, view, lo, hi)]: a pose is judged (and timed) from POSE_SETTLE_FRAMES after its view and from the first frame after
    it that left movie mode (the script ends the skipped intro's letterbox on its own clock: lane 172 mc2_01 view +41..+58), until the next
    view; lo is None when movie mode never ended."""
    views = sorted((r for r in rows if r["type"] == "view"), key=lambda r: r["frame"])
    cams = [r for r in rows if r["type"] == "camera"]
    out = []
    for i, v in enumerate(views):
        hi = views[i + 1]["frame"] if i + 1 < len(views) else float("inf")
        still = next((c["frame"] for c in cams if v["frame"] <= c["frame"] < hi and not c.get("movie")), None)
        out.append((i, v, None if still is None else max(v["frame"] + POSE_SETTLE_FRAMES, still), hi))
    return views, cams, out


def camera_problems(rows):
    """Drawn camera rows vs the commanded view rows: [] when every pose drew its commanded camera from its settled frame on until the next
    pose; else one line per pose naming the first mismatch. No camera rows at all is itself a problem (an exe without the row)."""
    views, cams, windows = _pose_windows(rows)
    if views and not cams:
        return ["no camera rows: the exe does not record the drawn camera (build at or after the PERF-54 camera row)"]
    out = []
    for i, v, lo, hi in windows:
        if lo is None:
            out.append(f"pose {i} (view frame {v['frame']}): movie mode never ended")
            continue
        for c in (c for c in cams if lo <= c["frame"] < hi):
            diff = {"pos": max(abs(c["pos"][0] - v["pos"][0]), abs(c["pos"][1] - v["pos"][1])),
                    "pitch": abs(c["pitch"] - v["pitch"]), "yaw": abs((c["yaw"] - v["yaw"] + 180.0) % 360.0 - 180.0),
                    "alt": abs(c["alt"] - v["alt"])}
            bad = {k: round(d, 3) for k, d in diff.items() if d > CAMERA_TOL[k]}
            if bad or c.get("movie"):
                out.append(f"pose {i} (view frame {v['frame']}): drawn camera off the commanded one at frame {c['frame']}: "
                           f"{bad or ''}{' movie=1' if c.get('movie') else ''}")
                break
    return out


def sweep_pose(base, u):
    """Translate 800 world units while sweeping all four cardinal headings at 12 degrees."""
    return base | {"rot": 360.0 * u, "proj": 12, "alt": 150,
                   "pos": [base["pos"][0], base["pos"][1] + 800.0 * u, 0]}


def stock_scene(exe, directory, mission, size, dwell_s, sweep=False, sha=None, gpu=None, arm_env=None, pose=None, night=False):
    """Live mission (native lighting, sim running), camera cycling the CAMERA_SET, 4K; sweep=True: one continuous moving-camera sweep instead."""
    poses = pose if isinstance(pose, list) else [pose] if pose else camera_poses(mission, Path(exe).parent)
    if sweep:
        base = next(p for p in poses if p["name"] == "low_horizon_0")
        poses = [sweep_pose(base, i / SWEEP_FRAMES) for i in range(SWEEP_FRAMES)]
    directory.mkdir(parents=True, exist_ok=True)
    channel = directory / "commands.txt"
    intro_skip = not sweep   # PERF-54: a timed pose must be the commanded pose, not the mission intro's scripted camera
    first = [f"at +{INTRO_SKIP_AT} skip_intro", f"at +{FIRST_POSE_AT} {rbb.view_command(poses[0])}"] if intro_skip else [rbb.view_command(poses[0])]
    commands = [f"bench_output {directory / 'frames.jsonl'}"] + (["set_light night"] if night else []) + first
    if sweep:
        commands.extend(f"at +{i} {rbb.view_command(pose)}"
                        for i, pose in enumerate(poses, SWEEP_LEAD_FRAMES))
    channel.write_text("\n".join(commands) + "\n", encoding="utf-8")
    declared = rbb.environment(channel, *size)
    declared = {k: v for k, v in declared.items() if k not in {
        "MC2_SIM_OVERLAP", "MC2_SIM_OVERLAP_AUDIT", "MC2_VULKAN_VALIDATION", "MC2_FORCE_DYNAMIC_BUILDINGS"}}
    for key in ("MC2_VK_SUN_CACHE_PX", "MC2_DIAG_TAGS"):   # MC2_DIAG_TAGS=SUN_BAKE / TERRAIN_STATE: PERF-54 sun cache readiness and per-frame terrain pipeline/LOD rows
        if key in os.environ:
            declared[key] = os.environ[key]
    declared.update(arm_env or {})   # PERF-41: the arm's overrides, on top of the same clean base for every arm
    env, record = rbb.capture.build_capture_env(rbb.SCENARIO, directory, 0, 30, False, declared)
    for key in ("MC2_VISUAL_BOOKMARK_CAPTURE", "MC2_VISUAL_CAPTURE_DIR", "MC2_VISUAL_CAPTURE_FRAME", "MC2_VISUAL_SETTLE"):
        env.pop(key, None)
    duration = 24 if sweep else max(int(dwell_s * len(poses)) + 4, 24 if pose else 0)   # a parked owner pose needs >= 1000 frames after the skip
    scenario = {"bookmarks": poses}
    done, errors = threading.Event(), []
    ack = channel.with_suffix(channel.suffix + ".ack")

    def drive():
        while not done.wait(0.1):
            if ack.exists() and f"{rbb.view_command(poses[0])} -> ok" in ack.read_text(encoding="utf-8", errors="replace"):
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
    if not sweep:
        thread.start()
    try:
        result = rbb.runner.run_one(rbb.runner.RunConfig(exe=[str(exe)], profile="stock", stem=mission, duration=duration,
            heartbeat_timeout_load_s=180, heartbeat_timeout_play_s=15, grace_s=240, env_extra=env, show_window=True,
            timing_intro_skipped=intro_skip))
    finally:
        done.set()
        if not sweep:
            thread.join(timeout=2)
    (directory / "engine.log").write_text(result.stdout_text, encoding="utf-8")
    (directory / "environment.json").write_text(json.dumps(record, indent=2), encoding="utf-8")
    if result.exit_code or result.killed_by_timeout or not result.verdict.passed or errors:
        raise RuntimeError(f"{mission} run failed: exit={result.exit_code} verdict={result.verdict} {errors}")
    if sha:
        rbb.verify_runtime(result.stdout_text, sha)
    if gpu == "xtx" and 'device_name="AMD Radeon RX 7900 XTX"' not in result.stdout_text:
        raise RuntimeError(f"{mission}: RX 7900 XTX selection not confirmed")
    extent = f"{size[0]}x{size[1]}"
    if not any("[VK_SHARED_SCENE_COLOR] color(MRT0)" in line and extent in line
               for line in result.stdout_text.splitlines()):
        raise RuntimeError(f"{mission}: {extent} render target not confirmed")
    replies = ack.read_text(encoding="utf-8")
    if "-> blocked" in replies or replies.count(" -> ok") < len(poses) + 1 + int(sweep) + int(intro_skip):
        raise RuntimeError(f"{ack}: blocked or missing acknowledgements")
    return scenario


def nearest_rank(values, p):
    """Nearest-rank percentile (ceil(p/100*n)-th smallest): the one definition both reports and the soak table use."""
    ordered = sorted(values)
    if not ordered or not 0 < p <= 100:
        raise ValueError(f"nearest_rank: need values and 0 < p <= 100 (got n={len(ordered)}, p={p})")
    return ordered[math.ceil(p / 100 * len(ordered)) - 1]


def dist(values):
    d = rbb.distribution(values)
    if not d:
        return None
    d = {k: (round(v, 4) if isinstance(v, float) else v) for k, v in d.items()}
    d["p50_ms"] = round(nearest_rank(values, 50), 4)   # reports print this; median_ms (interpolated) stays for the hitch rule
    return d


def dig(row, path):
    for p in path:
        row = row.get(p, {}) if isinstance(row, dict) else {}
    return row if isinstance(row, (int, float)) else 0.0


def load_scene(directory, sweep=False):
    return load_scene_full(directory, sweep)[:3]


def load_scene_full(directory, sweep=False):
    """-> cpu, gpu, views, counts; counts names every frame dropped on the way (incomplete GPU rows are rejected here, never silent)."""
    rows = rbb.read_frames(directory)
    dup = collections.Counter(r["frame"] for r in rows if r["type"] == "cpu")
    if any(n > 1 for n in dup.values()):
        raise ValueError(f"{directory}: duplicate cpu frame ids {sorted(f for f, n in dup.items() if n > 1)[:5]} (mixed or appended frames.jsonl)")
    views = [r for r in rows if r["type"] == "view"]
    if sweep:
        views = views[1:]  # initial static pose and warmup precede the scheduled sweep
        view_frames = {r["frame"]: (r["pos"], r["yaw"], r["alt"], r["pitch"]) for r in views}
        if len(views) < SWEEP_FRAMES or not {0, 90, 180, 270} <= {v["yaw"] for v in views if v["pitch"] == 12}:
            raise ValueError(f"{directory}: need {SWEEP_FRAMES} view rows and all four cardinal headings at 12 degrees")
        ordered = sorted(view_frames)
        lo, hi = ordered[0], ordered[-1]
        cpu = {r["frame"]: r for r in rows if r["type"] == "cpu" and lo <= r["frame"] <= hi}
        gpu = {r["frame"]: r for r in rows if r["type"] == "gpu" and r["frame"] in cpu and r.get("recorded") == r.get("valid")}
        moving = sum(f in cpu and view_frames[f] != view_frames[previous]
                     for previous, f in zip(ordered, ordered[1:]))
        coverage = moving / (hi - lo + 1)
        print(f"[profile-4k] {directory.name}: {len(views)} view rows, {coverage:.1%} moving", flush=True)
        if coverage < 0.90:
            raise ValueError(f"{directory}: {moving}/{hi - lo + 1} moving frames, need 90%")
        return cpu, gpu, views, reject_counts(cpu, [r for r in rows if r["type"] == "gpu"], gpu)
    problems = camera_problems(rows)
    if problems:   # PERF-54: an overridden or drifting pose is an invalid capture, never a slow state
        raise ValueError(f"{directory}: " + "; ".join(problems))
    clock = next((r["frame"] for r in rows if r["type"] == "clock"), None)
    first = clock if clock is not None else rows[0].get("frame", 0)
    cpu, elapsed = {}, 0.0
    for r in rows:
        if r["type"] == "cpu" and r["frame"] >= first:
            elapsed += r["ms"]
            if elapsed >= SKIP_S * 1000:
                cpu[r["frame"]] = r
    if views:   # PERF-54: nothing before the first commanded pose has settled (the intro camera, the skip's own move, the letterbox) is timed
        settled = _pose_windows(rows)[2][0][2]   # camera_problems passed: not None
        cpu = {f: r for f, r in cpu.items() if f >= settled}
    start = min(cpu) if cpu else 0
    gpu = {r["frame"]: r for r in rows if r["type"] == "gpu" and r["frame"] >= start and r.get("recorded") == r.get("valid")}
    return cpu, gpu, views, reject_counts(cpu, [r for r in rows if r["type"] == "gpu" and r["frame"] >= start], gpu)


def reject_counts(cpu, gpu_rows, gpu):
    frames = [r["frame"] for r in gpu_rows if r["frame"] in cpu]
    return {"cpu_frames": len(cpu), "gpu_rows_in_range": len(frames), "gpu_rejected_incomplete": len(frames) - len(gpu),
            "cpu_frames_without_gpu": len(cpu) - len(gpu)}


def check_scene(name, cpu_ms, gpu_ms, counts, min_samples=MIN_SAMPLES):
    """Coverage and sanity: enough valid samples, finite values, bounded GPU gaps. Raises ValueError naming the scene."""
    for metric, vals in (("cpu", cpu_ms), ("gpu", gpu_ms)):
        if len(vals) < min_samples:
            raise ValueError(f"{name}: {len(vals)} valid {metric} samples, need {min_samples}")
        if not all(math.isfinite(v) and v >= 0 for v in vals):
            raise ValueError(f"{name}: nonfinite or negative {metric} frame time")
    missing = counts["cpu_frames_without_gpu"] / max(1, counts["cpu_frames"])
    if missing > MAX_MISSING_GPU:
        raise ValueError(f"{name}: {missing:.2%} of CPU frames lack a complete GPU row, limit {MAX_MISSING_GPU:.0%}")


def attribute_cpu(row, med):
    best = min(((-(dig(row, p) - med[k]), k) for k, p in CPU_PARTS.items()), default=(0, "unattributed"))
    best = (-best[0], best[1])
    return best[1] if best[0] > 0.25 else "unattributed(main-thread work not in a phase counter)", round(best[0], 3)


def attribute_gpu(row, med):
    best = min(((-(v - med.get(k, 0)), k) for k, v in row["passes"].items() if k not in rbb.NESTED_GPU_SCOPES), default=(0, "unattributed"))
    best = (-best[0], best[1])
    return best[1], round(best[0], 3)


def analyze_scene(name, directory, meta, min_samples=0):
    cpu, gpu, views, counts = load_scene_full(directory, sweep=name.endswith("-sweep"))
    frames = sorted(cpu)
    cpu_ms = [cpu[f]["ms"] for f in frames]
    gpu_frames = sorted(gpu)
    gpu_ms = [gpu[f]["ms"] for f in gpu_frames]
    if min_samples:
        check_scene(name, cpu_ms, gpu_ms, counts, min_samples)
    busy = [cpu[f]["ms"] - dig(cpu[f], ("wait_sealed_ms",)) - dig(cpu[f], ("wait_gpu_main_ms",)) for f in frames]
    cpu_med = statistics.median(cpu_ms)
    gpu_med = statistics.median(gpu_ms)
    scopes = sorted({k for f in gpu_frames for k in gpu[f]["passes"]})
    pass_med = {k: statistics.median([gpu[f]["passes"].get(k, 0) for f in gpu_frames]) for k in scopes}
    part_med = {k: statistics.median([dig(cpu[f], p) for f in frames]) for k, p in CPU_PARTS.items()}
    # Top-level passes only; nested children (Water.Absorb, Terrain.DepthPrepass, Post.FroxelComposite, ...) and gap: idle rows keep
    # their own tables so they stay visible without being read as extra pass work.
    top = [k for k in scopes if k not in rbb.NESTED_GPU_SCOPES and not k.startswith(rbb.GPU_GAP_PREFIX)]
    pass_tbl = {k: dist([gpu[f]["passes"].get(k, 0) for f in gpu_frames]) for k in top}
    nested_tbl = {k: dist([gpu[f]["passes"].get(k, 0) for f in gpu_frames]) for k in scopes if k in rbb.NESTED_GPU_SCOPES}
    gap_sum = dist([rbb.gpu_gap_sum(gpu[f]["passes"]) for f in gpu_frames])
    cpu_thr = min(2 * cpu_med, HITCH_FLOOR_MS)   # "above 2x median OR above 16.7 ms" = above the smaller of the two
    gpu_thr = min(2 * gpu_med, HITCH_FLOOR_MS)
    hitches = []
    pose_of = lambda fr: next((v for v in reversed(views) if v["frame"] <= fr), None)  # noqa: E731
    for f in frames:
        c = cpu[f]["ms"]
        g = gpu[f]["ms"] if f in gpu else None
        c_hit = c > cpu_thr
        g_hit = g is not None and g > gpu_thr
        if c_hit:
            zone, ex = attribute_cpu(cpu[f], part_med)
            hitches.append({"scene": name, "frame": f, "kind": "cpu", "ms": c, "median_ms": cpu_med, "threshold_ms": cpu_thr, "excess_ms": c - cpu_med, "zone": zone, "zone_excess_ms": ex,
                            "ticks": cpu[f].get("ticks"), "pose": (lambda v: None if not v else [v["pos"], v["yaw"], v["alt"], v["pitch"], f - v["frame"]])(pose_of(f))})
        if g_hit:
            zone, ex = attribute_gpu(gpu[f], pass_med)
            hitches.append({"scene": name, "frame": f, "kind": "gpu", "ms": g, "median_ms": gpu_med, "threshold_ms": gpu_thr, "excess_ms": g - gpu_med, "zone": zone, "zone_excess_ms": ex,
                            "pose": (lambda v: None if not v else [v["pos"], v["yaw"], v["alt"], v["pitch"], f - v["frame"]])(pose_of(f))})
    return {"scene": name, "meta": meta, "counts": counts, "frames": len(frames), "cpu_frame": dist(cpu_ms), "cpu_busy": dist(busy),
            "gpu_frame": dist(gpu_ms), "passes": pass_tbl, "nested_passes": nested_tbl, "gpu_gap_sum": gap_sum, "hitch_threshold_ms": {"cpu": cpu_thr, "gpu": gpu_thr},
            "cpu_over_16_7": sum(v > 16.7 for v in cpu_ms), "gpu_over_16_7": sum(v > 16.7 for v in gpu_ms),
            "per_frame": {"frame": frames, "cpu_ms": [round(v, 4) for v in cpu_ms],
                          "gpu_ms": [round(gpu[f]["ms"], 4) if f in gpu else None for f in frames]},
            "hitches": hitches}


def rank_hitches(scenes):
    groups = {}
    for s in scenes:
        for h in s["hitches"]:
            g = groups.setdefault((h["kind"], h["zone"], h["scene"]), {"kind": h["kind"], "zone": h["zone"], "scene": h["scene"], "count": 0, "excess": 0.0, "max_ms": 0.0,
                                                                       "threshold_ms": h["threshold_ms"], "scenes": {}, "repro": None, "worst_frame": None, "worst_pose": None})
            g["count"] += 1
            g["excess"] += h["excess_ms"]
            if h["ms"] > g["max_ms"]:
                g["max_ms"], g["worst_frame"], g["worst_pose"] = h["ms"], h["frame"], h["pose"]
                g["repro"] = f"{h['scene']} frame {h['frame']} pose {h['pose']}"
            g["scenes"][h["scene"]] = g["scenes"].get(h["scene"], 0) + 1
    return sorted(groups.values(), key=lambda g: (-g["excess"], g["scene"], g["zone"], g["kind"]))


def suspected_lever(zone):
    """HYPOTHESIS text only: where a fix might live. Never evidence."""
    if zone.startswith("unattributed"):
        return "unknown: time outside every phase counter (HYPOTHESIS: needs a Tracy corroboration capture)"
    if zone.startswith(("wait_", "pres.", "gap:")):
        return "fence/present/GPU-bound wait, not LoD (HYPOTHESIS)"
    if zone.startswith("VKIsl."):
        return "LoD candidate: reduce this pass's work, follow-up fix item (HYPOTHESIS)"
    if zone.startswith("walk.draw_record"):
        return "CPU draw recording, not LoD (HYPOTHESIS)"
    return "needs a per-zone look (HYPOTHESIS)"


def hitch_audit(scenes):
    """Per scene and kind: flagged frames (recounted from per_frame) == frames in attributed groups + unattributed frames."""
    rows = []
    for s in scenes:
        for kind in ("cpu", "gpu"):
            hs = [h for h in s["hitches"] if h["kind"] == kind]
            flagged = sum(1 for v in s["per_frame"][kind + "_ms"] if v is not None and v > s["hitch_threshold_ms"][kind])
            unattr = [h for h in hs if h["zone"].startswith("unattributed")]
            rows.append({"scene": s["scene"], "kind": kind, "flagged": flagged, "grouped": len(hs) - len(unattr), "unattributed": len(unattr),
                         "unattributed_excess_ms": sum(h["excess_ms"] for h in unattr), "ok": flagged == len(hs),
                         "rejected_gpu_rows": s["counts"]["gpu_rejected_incomplete"], "cpu_frames_without_gpu": s["counts"]["cpu_frames_without_gpu"]})
    return rows


SEEDS = (("mc2_m05 p99 89 ms (box-sweep-1)", lambda n: n.startswith("mc2_m05")),
         ("separateOverlappingPlacement 3.4 ms (tree-hitch-1)", lambda n: False),
         ("night-battle spikes", lambda n: n == "battle-night"))


def seed_table(scenes, ranked):
    rows = []
    for label, match in SEEDS:
        if any(match(s["scene"]) for s in scenes):
            top = [g for g in ranked if match(g["scene"])]
            what = f"{sum(g['count'] for g in top)} flagged frames, summed excess {sum(g['excess'] for g in top):.1f} ms" if top else "scene present, no flagged frames"
            rows.append((label, "RECONCILED", what))
        elif "placement" in label:
            rows.append((label, "NOT IN PROFILE SET", "no CPU_PARTS key or GPU pass; if load-phase it is inside the excluded first 5 s"))
        else:
            rows.append((label, "NOT IN PROFILE SET", "scene not captured in this run"))
    return rows


def write_reports(out, sha, scenes, note):
    ranked = rank_hitches(scenes)
    audit = hitch_audit(scenes)
    (out / "profile-4k.json").write_text(json.dumps({"schema": "profile-4k/1", "sha": sha, "note": note, "scenes": scenes, "ranked_hitches": ranked, "hitch_audit": audit}, indent=1), encoding="utf-8")
    md = [f"# 4K profile (main {sha})", "", note, "",
          "| Scene | frames | CPU busy p50 | CPU p50 | CPU p99 | CPU max | GPU p50 | GPU p99 | GPU max | cpu >16.7 | gpu >16.7 |",
          "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
    for s in scenes:
        c, g = s["cpu_frame"], s["gpu_frame"]
        md.append(f"| {s['scene']} | {s['frames']} | {s['cpu_busy']['p50_ms']:.3f} | {c['p50_ms']:.2f} | {c['p99_ms']:.2f} | {c['max_ms']:.2f} | {g['p50_ms']:.2f} | {g['p99_ms']:.2f} | {g['max_ms']:.2f} | {s['cpu_over_16_7']} | {s['gpu_over_16_7']} |")
    md += ["", "## GPU passes per scene (top-level scopes, p50 / p99 / max ms)", ""]
    for s in scenes:
        md += [f"### {s['scene']}", "", "| pass | p50 | p99 | max |", "|---|---:|---:|---:|"]
        rows = sorted(s["passes"].items(), key=lambda kv: kv[1]["p50_ms"], reverse=True)
        md += [f"| {k} | {v['p50_ms']:.3f} | {v['p99_ms']:.3f} | {v['max_ms']:.3f} |" for k, v in rows]
        nested = sorted(s.get("nested_passes", {}).items(), key=lambda kv: kv[1]["p50_ms"], reverse=True)
        md += [f"| (nested) {k} | {v['p50_ms']:.3f} | {v['p99_ms']:.3f} | {v['max_ms']:.3f} |" for k, v in nested]
        if s.get("gpu_gap_sum"):
            v = s["gpu_gap_sum"]
            md.append(f"| (idle) gap: rows summed | {v['p50_ms']:.3f} | {v['p99_ms']:.3f} | {v['max_ms']:.3f} |")
        md += [""]
    if any(s["scene"] in ACCEPT_SCENES for s in scenes):
        md += [f"## 3 ms acceptance (GPU frame p50 at native 4096x2160; target {ACCEPT_TARGET_MS} ms; battles reported separately)", "",
               "| scene | GPU p50 | GPU tail | verdict | top passes p50 |", "|---|---:|---:|---|---|"]
        md += [f"| {a} | {b:.3f} | {c:.3f} | {d} | {e} |" for a, b, c, d, e in accept_rows([s for s in scenes if s["scene"] in ACCEPT_SCENES])] + [""]
        contended = [s for s in scenes if s["scene"] in ACCEPT_SCENES and (s.get("meta") or {}).get("gpu_contention")]
        if contended:
            md += ["GPU contention recorded during capture (these scenes cannot establish an uncontended verdict):", ""]
            md += [f"- {s['scene']}: " + "; ".join(s["meta"]["gpu_contention"]) for s in contended] + [""]
    md += ["Per-frame lists: profile-4k.json (`per_frame`); raw rows: <scene>/frames.jsonl."]
    (out / "profile-4k.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    hl = ["# Ranked hitch list", "", f"Build: main {sha}. Scenes: {', '.join(s['scene'] for s in scenes)}.", "",
          f"- Window: the first {SKIP_S:.0f} s of frame time after the clock row are skipped (mission-start streaming is excluded by design); sweep scenes use the scheduled view frames.",
          "- Median: interpolated median of the scene's valid frame times, per kind (CPU and GPU separately).",
          f"- Threshold: a frame is a hitch when it is above 2x the scene median OR above {HITCH_FLOOR_MS} ms, i.e. above min(2 x median, {HITCH_FLOOR_MS}) ms.",
          "- Excess: frame ms minus the scene median. Rank = summed excess per (kind, zone, scene) = count x mean excess.",
          "- Attribution: CPU = phase counter with the largest excess over its own median, GPU = top-level pass with the largest excess over its own median; ties break by zone name; CPU excess under 0.25 ms is `unattributed`.",
          "", "| rank | kind | zone | scene | threshold ms | count | summed excess ms | worst ms | repro (worst frame) | suspected lever (HYPOTHESIS) |", "|---:|---|---|---|---:|---:|---:|---:|---|---|"]
    for i, g in enumerate(ranked, 1):
        hl.append(f"| {i} | {g['kind']} | {g['zone']} | {g['scene']} | {g['threshold_ms']:.2f} | {g['count']} | {g['excess']:.1f} | {g['max_ms']:.1f} | {g['repro']} | {suspected_lever(g['zone'])} |")
    hl += ["", "## Audit (flagged == grouped + unattributed)", "", "| scene | kind | flagged | grouped | unattributed | unattributed excess ms | gpu rows rejected | cpu frames without gpu | identity |", "|---|---|---:|---:|---:|---:|---:|---:|---|"]
    hl += [f"| {a['scene']} | {a['kind']} | {a['flagged']} | {a['grouped']} | {a['unattributed']} | {a['unattributed_excess_ms']:.1f} | {a['rejected_gpu_rows']} | {a['cpu_frames_without_gpu']} | {'OK' if a['ok'] else 'MISMATCH'} |" for a in audit]
    hl += ["", "## Seed reconciliation", "", "| seed | status | detail |", "|---|---|---|"]
    hl += [f"| {a} | {b} | {c} |" for a, b, c in seed_table(scenes, ranked)]
    (out / "HITCHES.md").write_text("\n".join(hl) + "\n", encoding="utf-8")
    return ranked


ONSCREEN_LOCK = Path(onscreen_lock())   # on-screen runs happen only on the owner PC: one lock for all lanes
WHOSE_MC2 = Path("A:/Games/mc2-ops/whose_mc2.py")  # drive-path: ok owner-state probe lives in the ops folder on A: of the owner PC


def onscreen_setup():
    """Fullscreen on the real monitor (owner 2026-12-09 20:45): lift the runner's windowed/offscreen forcing for this process only."""
    os.environ["MC2_HARNESS_ALLOW_FOREGROUND"] = "1"
    rbb.runner.FORCED_ENV.pop("MC2_WINDOW_OFFSCREEN", None)
    rbb.runner.FORCED_ENV["MC2_WINDOWED"] = "0"
    build = rbb.capture.build_capture_env

    def on_screen_env(*a, **k):   # the capture env pins windowed + parked-offscreen and wins over the runner (it is env_extra)
        env, record = build(*a, **k)
        env["MC2_WINDOWED"] = "0"
        env.pop("MC2_WINDOW_OFFSCREEN", None)
        for section in record.values():
            if isinstance(section, dict):
                if "MC2_WINDOWED" in section:
                    section["MC2_WINDOWED"] = "0"
                section.pop("MC2_WINDOW_OFFSCREEN", None)
        return env, record
    rbb.capture.build_capture_env = on_screen_env


def owner_probe(remaining, *args):
    try:
        return subprocess.run([sys.executable, str(WHOSE_MC2), *args], timeout=remaining(), capture_output=True,
                              text=True, **console_child.child_kwargs(redirected=True))
    except subprocess.TimeoutExpired as exc:
        raise QuietLost("owner check exceeded admission budget") from exc


class OnscreenLock:
    """onscreen.lock: created only if absent, deleted on exit; one on-screen run at a time across lanes."""

    def __init__(self, remaining):
        self.remaining = remaining

    def __enter__(self):
        pause = threading.Event()
        while True:
            rc = owner_probe(self.remaining).returncode
            if rc == 3:
                print("[profile-4k] whose_mc2 exit 3 (owner game): waiting", flush=True)
                pause.wait(min(30, self.remaining()))
                continue
            try:
                fd = os.open(ONSCREEN_LOCK, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
            except FileExistsError:
                print("[profile-4k] onscreen.lock held by another lane: waiting", flush=True)
                pause.wait(min(20, self.remaining()))
                continue
            os.write(fd, f"perf-4k-profile-2 pid={os.getpid()}\n".encode())
            os.close(fd)
            return self

    def __exit__(self, *exc):
        ONSCREEN_LOCK.unlink(missing_ok=True)


def soak_stats(directory):
    """Frame-time drift and memory growth over a long run: 10 s windows of CPU/GPU frame time plus the sampled memory rows."""
    rows = rbb.read_frames(directory)
    clock = next((r["frame"] for r in rows if r["type"] == "clock"), 0)
    cpu = [r for r in rows if r["type"] == "cpu" and r["frame"] >= clock]
    gpu = {r["frame"]: r["ms"] for r in rows if r["type"] == "gpu" and r["frame"] >= clock and r.get("recorded") == r.get("valid")}
    windows, acc, span, elapsed = [], [], 0.0, 0.0
    for r in cpu:
        acc.append(r)
        span += r["ms"]
        if span >= 10000:
            c = sorted(x["ms"] for x in acc)
            g = [gpu[x["frame"]] for x in acc if x["frame"] in gpu]
            windows.append({"t_s": round(elapsed / 1000, 1), "frames": len(acc), "cpu_p50": round(statistics.median(c), 3),
                            "cpu_p99": round(nearest_rank(c, 99), 3), "cpu_max": round(c[-1], 2),
                            "gpu_p50": round(statistics.median(g), 3) if g else None})
            elapsed += span
            acc, span = [], 0.0
    mem = [r for r in rows if r["type"] == "memory" and r["frame"] >= clock]
    out = {"windows": windows, "memory_samples": len(mem)}
    if mem:
        ws = [r["working_set_peak_bytes"] / 2**20 for r in mem]
        vk = [r["gpu"]["vk_allocated_mb"] for r in mem]
        pd = [r["gpu"]["proc_dedicated_mb"] for r in mem]
        out["memory"] = {"working_set_peak_mib_first_last": [round(ws[0]), round(ws[-1])], "vk_allocated_mib_first_last_max": [vk[0], vk[-1], max(vk)],
                         "proc_dedicated_mib_first_last_max": [pd[0], pd[-1], max(pd)]}
    return out


def write_soak(out, name, stats):
    md = [f"# Soak {name}", "", "| window start s | frames | CPU p50 | CPU p99 | CPU max | GPU p50 |", "|---:|---:|---:|---:|---:|---:|"]
    md += [f"| {w['t_s']} | {w['frames']} | {w['cpu_p50']} | {w['cpu_p99']} | {w['cpu_max']} | {w['gpu_p50']} |" for w in stats["windows"]]
    md += ["", f"Memory rows: {stats['memory_samples']}; {json.dumps(stats.get('memory'))}",
           "(working set is the OS lifetime peak, so it only shows growth; vk_allocated / proc_dedicated are live.)"]
    (out / f"soak-{name}.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    (out / f"soak-{name}.json").write_text(json.dumps(stats, indent=1), encoding="utf-8")


BATTLE_ARM_KEYS = frozenset({"MC2_SIM_OVERLAP", "MC2_SIM_OVERLAP_AUDIT", "MC2_VULKAN_VALIDATION", "MC2_FORCE_DYNAMIC_BUILDINGS"})
FORBIDDEN_ARM_PREFIXES = ("MC2_HARNESS", "MC2_VISUAL", "MC2_UI_COMMAND")
NOISE_FLOOR_MS = 0.01      # timestamp-resolution floor of the paired noise estimate
DETECT_SIGMA = 3.0


def parse_arm(text):
    """'A:MC2_X=1,MC2_Y=2,exe=G:/install/mc2.exe' -> (label, {env}, exe or None)."""
    label, sep, rest = text.partition(":")
    if not sep or not label.replace("_", "").replace("-", "").isalnum():
        raise ValueError(f"--arm {text!r}: want LABEL:KEY=VALUE[,KEY=VALUE...] or LABEL:exe=PATH")
    env, exe = {}, None
    for item in filter(None, (i.strip() for i in rest.split(","))):
        key, eq, value = item.partition("=")
        if not eq or not key:
            raise ValueError(f"--arm {text!r}: {item!r} is not KEY=VALUE")
        if key == "exe":
            exe = Path(value)
            continue
        if key in {"MC2_WIDTH", "MC2_HEIGHT", "MC2_RENDER_BACKEND", "MC2_CAPTURE_FRAME"}:
            raise ValueError(f"{key} must be common to both arms")
        if not key.startswith("MC2_") or key.startswith(FORBIDDEN_ARM_PREFIXES):
            raise ValueError(f"--arm {text!r}: {key} is not an overridable MC2_ game gate")
        if key in env:
            raise ValueError(f"--arm {text!r}: {key} given twice")
        env[key] = value
    return label, env, exe


def parse_arms(texts):
    arms = [parse_arm(t) for t in texts]
    if len({a[0] for a in arms}) != len(arms):
        raise ValueError("--arm labels must differ")
    if arms and len(arms) != 2:
        raise ValueError("--arm takes exactly two arms (A and B)")
    return arms


def arm_order(pair, labels):
    """Interleave AB, BA, AB ...: the order alternates so a slow thermal or load drift cancels in the mean."""
    return list(labels) if pair % 2 == 0 else list(reversed(labels))


def paired_stats(a_vals, b_vals):
    """Per-pair deltas d = B - A, their mean and standard error; detected when |mean| > 3 x noise (noise >= the timestamp floor)."""
    d = [b - a for a, b in zip(a_vals, b_vals)]
    n = len(d)
    mean = statistics.fmean(d)
    se = statistics.stdev(d) / n ** 0.5 if n > 1 else float("inf")
    noise = max(se, NOISE_FLOOR_MS)
    return {"n": n, "deltas": [round(v, 4) for v in d], "mean_delta": round(mean, 4), "se": round(se, 4) if n > 1 else None,
            "noise": round(noise, 4), "detected": bool(n > 1 and abs(mean) > DETECT_SIGMA * noise)}


def paired_report(out, scene, labels, pairs):
    """Read the per-arm frames of every complete, quiet pair and write paired-<scene>.json/.md. GPU frame p50 is the primary metric."""
    rows, skipped, contention = [], [], {}
    for k in range(pairs):
        res = {}
        for label in labels:
            d = out / scene / f"pair{k}" / label
            ml = d / "machine-load.json"
            if not ml.exists() or not (d / "frames.jsonl").exists():
                break
            receipt = json.loads(ml.read_text(encoding="utf-8"))
            if not receipt.get("quiet_gate_passed", True):
                break
            if receipt.get("gpu_contention"):   # owner 12-17: a contended pair is a WARN (named below), never an A/B verdict
                contention[str(k)] = receipt["gpu_contention"]
                break
            sc = analyze_scene(scene, d, {})
            res[label] = {"gpu_p50": sc["gpu_frame"]["p50_ms"], "cpu_busy_p50": sc["cpu_busy"]["p50_ms"], "cpu_p50": sc["cpu_frame"]["p50_ms"]}
        (rows if len(res) == len(labels) else skipped).append(res if len(res) == len(labels) else k)
    a, b = labels
    metrics = {m: paired_stats([r[a][m] for r in rows], [r[b][m] for r in rows]) for m in ("gpu_p50", "cpu_busy_p50", "cpu_p50")} if len(rows) > 1 else {}
    report = {"scene": scene, "arms": {"A": a, "B": b}, "complete_pairs": len(rows), "incomplete_or_noisy_pairs": skipped, "primary": "gpu_p50",
              "order": [arm_order(k, labels) for k in range(pairs)], "pairs": rows, "metrics": metrics, "gpu_contention": contention,
              "rule": f"delta = {b} - {a}; detected when |mean delta| > {DETECT_SIGMA:g} x noise, noise = max(SE of paired deltas, {NOISE_FLOOR_MS} ms)"}
    (out / f"paired-{scene}.json").write_text(json.dumps(report, indent=1), encoding="utf-8")
    md = [f"# Paired A/B {scene}: A={a} B={b} ({len(rows)} complete pairs of {pairs})", "", report["rule"], "",
          "| pair | order | GPU p50 A | GPU p50 B | d GPU | CPU busy A | CPU busy B | d CPU busy |", "|---:|---|---:|---:|---:|---:|---:|---:|"]
    done = [k for k in range(pairs) if k not in skipped]
    for k, r in zip(done, rows):
        md.append(f"| {k} | {'/'.join(arm_order(k, labels))} | {r[a]['gpu_p50']} | {r[b]['gpu_p50']} | {r[b]['gpu_p50'] - r[a]['gpu_p50']:+.4f} | "
                  f"{r[a]['cpu_busy_p50']} | {r[b]['cpu_busy_p50']} | {r[b]['cpu_busy_p50'] - r[a]['cpu_busy_p50']:+.4f} |")
    for m, st in metrics.items():
        md.append("")
        md.append(f"{m}: mean d {st['mean_delta']:+.4f} ms, SE {st['se']}, noise {st['noise']}, detected {st['detected']}")
    if skipped:
        md.append("")
        md.append(f"Not counted (missing or not quiet): pairs {skipped}")
    for k, evidence in contention.items():
        md.append(f"WARN: GPU contended in pair {k} (not counted; a warning, not a fail): " + "; ".join(evidence))
    (out / f"paired-{scene}.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    return report


def background_work(since=0.0):
    """What still churns files under the quiet lease: lane builds holding tokens, lane deploys that started before `since`
    (a later one is parked in the lease gate and idle). -> list of short descriptions."""
    import build_tokens
    import psutil
    found = [f"build pid {h['pid']} ({h.get('tree') or h.get('worktree')})" for h in build_tokens.status().get("holders", [])]
    for p in psutil.process_iter(["pid", "name", "cmdline"]):
        try:
            cmd = " ".join(p.info["cmdline"] or [])
            if p.info["pid"] != os.getpid() and p.create_time() < since and "deploy_payload.py" in cmd and (p.info["name"] or "").lower().startswith("python"):
                found.append(f"deploy pid {p.info['pid']}")
        except Exception:  # noqa: BLE001
            pass
    return found


def drain_background(timeout_s, poll_s=5.0, probe=None, since=0.0, sleep=time.sleep, clock=time.monotonic):
    """Under the quiet lease no NEW build or deploy starts; wait for the ones already running to finish (bounded). -> True when drained."""
    probe = probe or (lambda: background_work(since or time.time()))
    t0, last = clock(), None
    while True:
        busy = probe()
        if not busy:
            return True
        if clock() - t0 >= timeout_s:
            print(f"[profile-4k] drain gave up after {timeout_s:.0f}s with: {busy}", flush=True)
            return False
        if busy != last:
            print(f"[profile-4k] draining in-flight lane work before the timing run: {busy}", flush=True)
            last = busy
        sleep(min(poll_s, max(0, timeout_s - (clock() - t0))))


def host_lease_priority_env():
    return rbb.host_lease.TIMING_PRIORITY_ENV


DRAIN_ATTEMPT_S = 45.0   # one lease hold waits at most this long for in-flight lane work; then it lets the queue through and retries
RETRY_PAUSE_S = 20.0
TIMING_LABEL = "profile-4k XTX timing"
TURN_SPARE_S = 15.0      # a turn starts no capture that would end this close to the 180 s cap


HEADLESS_POLL_S = 5.0


def wait_headless(tag, left_s, lease, *, sleep=time.sleep, clock=time.monotonic):
    """Before the request: wait for headless lane games to end. The check under the lease refuses to measure beside one, so asking for the card
    while one runs only stops the line. 12-23: 10 of 37 timing turns held the card under 3 s, several in a row behind one long headless run."""
    t0, said = clock(), False
    while True:
        busy = lease.headless_lane_engines()
        if not busy:
            return
        left = left_s - (clock() - t0)
        names = ", ".join(f"{img} pid {pid}" for pid, img in busy)
        if left <= 0:
            raise lease.HostLeaseBusy(f"{tag}: headless lane games kept running for {left_s:.0f} s: {names}")
        if not said:
            said = True
            print(f"[profile-4k] {tag}: waiting for headless lane games, not in the line yet: {names}", flush=True)
        sleep(min(HEADLESS_POLL_S, left))


def drain_host_lease(tag, total_wait_s, lease, *, sleep=time.sleep, clock=time.monotonic):
    """Take the EXCLUSIVE host lease for a timing turn, in the line like every other run (owner 12-23): nobody is shut out before it is this run's turn;
    at the head of the line nobody behind it is admitted, and the games already running (at most two, 1 to 3 min) finish. Until 12-23 a reservation
    kept all lanes out for up to 285 s per capture. The wait is bounded by `total_wait_s` (--drain-wait-s), not by the quiet lease: that cap covers
    the measured window, taken afterwards. Returns with the exclusive lease held and the reservation posted for as long as it measures."""
    lease.release()
    launch_queue.refuse_timing()          # <ops>/NO_TIMING: at once, not after --drain-wait-s for headless games
    t0 = clock()
    wait_headless(tag, total_wait_s, lease, sleep=sleep, clock=clock)
    left = max(5.0, total_wait_s - (clock() - t0))
    print(f"[profile-4k] {tag}: in the line for the card ({left:.0f} s left)", flush=True)
    try:
        lease.acquire(TIMING_LABEL, exclusive=True, timeout_s=left)
    except lease.HostLeaseBusy as e:
        raise lease.HostLeaseBusy(f"{tag}: the XTX timing window did not come in {total_wait_s:.0f} s (--drain-wait-s): {e}") from e
    lease.reserve_timing(TIMING_LABEL, ttl_s=lease.RESERVE_TTL_S)


@contextlib.contextmanager
def capture_lease(tag, total_wait_s, *, remaining=lambda: 300, attempt_s=DRAIN_ATTEMPT_S, pause_s=RETRY_PAUSE_S, probe=None, sleep=time.sleep, clock=time.monotonic, lease=None,
                  in_line=lambda seconds: None):
    """Owner rule 12-11: nothing holds the GPU/host more than a couple of minutes. For ONE TURN (Turn: as many poses / arms as fit): take
    the exclusive host lease (drain_host_lease, waits up to `total_wait_s`), THEN the quiet lease and the build freeze (the 180 s hold cap starts
    here, not during the drain), and release all of it on exit. In-flight builds the freeze cannot suspend are drained for at most `attempt_s` per
    hold (everything is released and retried); after `total_wait_s` of failed drains the capture proceeds anyway with a warning.
    `in_line`: told how long the wait for the card was; it is not charged to the quiet-gate budget (`remaining`).
    `probe` (tests): skip the host lease and the freeze, drain with this probe."""
    t0 = clock()
    lease = lease or rbb.host_lease
    prio = host_lease_priority_env()
    previous = os.environ.get(prio)
    os.environ[prio] = "ABOVE_NORMAL"   # the timing capture's game (a child) runs above the BELOW_NORMAL builds; lane games unaffected
    freeze, fz_cm, host_held = None, None, False
    try:
        while True:
            if probe is None:
                asked = clock()
                drain_host_lease(tag, max(5.0, total_wait_s - (asked - t0)), lease, sleep=sleep, clock=clock)
                host_held = True
                in_line(clock() - asked)
            quiet_lease.acquire(tag, wait_s=min(600, remaining()))
            # BUILD FREEZE (owner 12-12): suspend lane build trees for this capture (hard cap, record + ClaudeWatch resume); nothing to drain then
            if probe is None:
                fz_cm = build_freeze.build_freeze(tag, cap_s=max(5.0, quiet_lease.remaining_s() - 5.0), wait_s=60.0)
                freeze = fz_cm.__enter__()
                if freeze is not None:
                    print(f"[profile-4k] {tag}: build freeze on, {len(freeze.frozen)} lane build pids suspended", flush=True)
                    break
                fz_cm.__exit__(None, None, None)
                fz_cm = None
            if drain_background(min(attempt_s, remaining()), probe=probe, since=time.time(), sleep=sleep, clock=clock):
                break
            if clock() - t0 >= total_wait_s:
                print(f"[profile-4k] {tag}: in-flight lane work did not drain in {total_wait_s:.0f}s; capturing anyway", flush=True)
                break
            quiet_lease.release()
            if host_held:
                lease.release()
                host_held = False
            sleep(min(pause_s, remaining()))
        yield
    finally:
        if fz_cm is not None:
            fz_cm.__exit__(None, None, None)
        quiet_lease.release()
        if host_held:
            lease.release()
        lease.release_timing_reservation()
        if previous is None:
            os.environ.pop(prio, None)
        else:
            os.environ[prio] = previous


class Turn:
    """The card for several captures of one run: every pose and arm that fits into the 180 s cap goes in one turn, the next turn goes behind those who
    wait by then. Until 12-23 each capture was a turn of its own: 08:17 to 08:39 one lane took eight of 20 to 30 s, and the whole PC waited for each."""

    def __init__(self):
        self.held, self.longest = None, 0.0

    @contextlib.contextmanager
    def capture(self, tag, total_wait_s, **kw):
        """Run one capture under the turn; a failure gives the card back."""
        if self.held and quiet_lease.remaining_s() < self.longest * 1.2 + TURN_SPARE_S:
            self.end()
        try:
            if not self.held:
                held = contextlib.ExitStack()
                held.enter_context(capture_lease(tag, total_wait_s, **kw))
                self.held = held
            started = time.monotonic()
            yield
            self.longest = max(self.longest, time.monotonic() - started)
        except BaseException:
            self.end()
            raise

    def end(self):
        held, self.held = self.held, None
        if held:
            held.close()


def wait_quiet(cores, max_pct, timeout_s):
    """Wait for three consecutive quiet samples on the game CPUs."""
    import psutil
    t0, ok, load = time.monotonic(), 0, None
    while time.monotonic() - t0 + 1 <= timeout_s:
        loads = psutil.cpu_percent(interval=1, percpu=True)
        load = statistics.mean(loads[c] for c in cores)
        ok = ok + 1 if load < max_pct else 0
        if ok >= 3:
            return True
    if load is not None:
        print(f"[profile-4k] last game CPU load {load:.1f}% (need <{max_pct}%)", flush=True)
    return False


@contextlib.contextmanager
def timing_clocks(enabled, directory):
    """Apply the Radeon Developer Panel clock mode for one held launch."""
    if not enabled:
        yield
        return

    def set_mode(mode):
        result = subprocess.run(["RadeonDeveloperPanelCLI.exe", "--mode", "clocks", "--gpu-index", "0", "--clock-mode", mode],
                                capture_output=True, text=True, timeout=15,
                                **console_child.child_kwargs(redirected=True))
        with (directory / "rdp-clocks.log").open("a", encoding="utf-8") as log:
            log.write(result.stdout + result.stderr)
        result.check_returncode()
        return result.stdout

    restore = True
    try:
        output = set_mode("stable")
        restore = "Current clock mode: Stable" not in output
        if "AMD Radeon RX 7900 XTX" not in output or "Clock mode set to: Stable" not in output:
            raise RuntimeError(f"{directory}: RX 7900 XTX stable clock mode not confirmed")
        yield
    finally:
        if restore:
            set_mode("normal")


FROZEN_RECHECK_S = 30.0   # under a build freeze the cores need a few seconds to drain after the suspend
QUIET_RECHECK_S = 10.0   # under the lease three quiet samples must arrive within this, else the lease goes back


class ExecutableChanged(RuntimeError):
    """The install changed while waiting for capture admission."""


class ContendedNotRun(RuntimeError):
    """A run failed while another process was recorded on the GPU (owner 12-17): NOT RUN + WARN, not a red."""


def contended_failure(exc, evidence):
    """The error a failed game run raises: ContendedNotRun (with the evidence) under recorded GPU contention, else the failure itself."""
    if not evidence:
        return exc
    return ContendedNotRun(f"{exc}; WARN: GPU contended during the run (not a product failure): " + "; ".join(evidence))


class QuietLost(RuntimeError):
    """Admission failed before the game started."""


def await_install(install, wait_s):
    """Wait until nobody else has the install folder, with nothing in hand. Until 12-22 this wait (120 s) ran with the graphics card, the timing
    reservation and the build freeze held, so the whole PC stood still for it."""
    try:
        rbb.deploy_lease.wait_free(str(install), wait_s)
    except rbb.deploy_lease.FolderBusy as exc:
        raise QuietLost(f"the install stayed busy: {exc}") from exc


@contextlib.contextmanager
def locked_install(install, lease):
    """The install folder for one game run, taken after the card (host_lease LOCK ORDER). await_install found it free; when somebody took it in between,
    the card goes back after FOLDER_GRACE_S (QuietLost: run_one starts over). A batch's card is not ours to give back, so there it waits longer."""
    with contextlib.ExitStack() as held:
        try:
            held.enter_context(rbb.hold_install(install, wait_s=rbb.FOLDER_GRACE_S if lease.holds_alone() else rbb.INSTALL_WAIT_S))
        except rbb.deploy_lease.FolderBusy as exc:
            raise QuietLost(f"the install was taken while this run waited for the card: {exc}") from exc
        yield


def run_one(args, name, d, exe, arm_env, label, *, exe_hash, out, scenario, size, cores, quiet_pct, timing, stable_clocks, lease, gate):
    """One game run of one scene (and arm): quiet gate, exclusive XTX window, machine-load receipt.
    Owner rule 12-11: the quiet lease is never held while waiting on the quiet gate. gate["turn"] keeps the card for the next run of the same call."""
    tag = f"{name}" + (f" arm {label}" if label else "")
    if (d / "machine-load.json").exists():
        check_receipt(d, exe_hash, args.sha, size, arm_env=arm_env, gpu=args.gpu)   # a kept scene must be the same exe, sha and size, else it is stale input
        print(f"[profile-4k] {tag}: kept", flush=True)
        return
    if (d / "frames.jsonl").exists() or (d / "commands.txt.ack").exists():
        raise RuntimeError(f"{d}: incomplete previous measurement, use a fresh output directory")
    print(f"[profile-4k] {tag} {size}", flush=True)
    deadline = [time.monotonic() + gate.setdefault("remaining", args.quiet_wait_s)]
    turn = gate.setdefault("turn", Turn())

    def remaining():
        left = deadline[0] - time.monotonic()
        if left <= 0:
            raise QuietLost("admission budget exhausted")
        return left

    def in_line(seconds):
        deadline[0] += seconds

    while True:
        pre_s = remaining()
        freezable = bool(quiet_pct and timing and build_freeze.disabled_reason() is None)
        if freezable:
            pre_s = min(pre_s, 15.0)   # builds can be frozen under the lease: do not wait minutes for them to finish first
        quiet = wait_quiet(cores, quiet_pct, min(pre_s, remaining())) if quiet_pct and not turn.held else None    # in a turn capture_one looks
        if quiet is False and freezable:
            print(f"[profile-4k] {tag}: cores busy before the lease; retrying the gate under the build freeze", flush=True)
            quiet = None
        print(f"[profile-4k] {tag} logical CPUs {cores} quiet gate (<{quiet_pct}% CPU): {quiet}", flush=True)
        if quiet is False:
            gate["runs"] += 1
            raise QuietLost(f"{tag}: CPUs {cores} still busy (need <{quiet_pct}%)")
        try:
            if not lease.holds():
                await_install(exe.parent, remaining())
            with (turn.capture(f"profile-4k {out.name} {tag}", args.drain_wait_s, remaining=remaining, in_line=in_line) if timing else contextlib.nullcontext()):
                capture_one(args, name, d, exe, arm_env, label, exe_hash=exe_hash, remaining=remaining, gate=gate, quiet=quiet, scenario=scenario, size=size, cores=cores,
                            quiet_pct=quiet_pct, timing=timing, stable_clocks=stable_clocks, lease=lease)
            if quiet is None and quiet_pct and timing:
                quiet = True   # passed under the lease and freeze (capture_one raises QuietLost otherwise)
            break
        except QuietLost as e:
            if time.monotonic() >= deadline[0]:
                gate["runs"] += 1
                raise
            print(f"[profile-4k] {tag}: {e}; lease released, waiting on the gate again", flush=True)
            time.sleep(min(RETRY_PAUSE_S, remaining()))
    if quiet is not None:
        gate["runs"] += 1
        gate["passed"] += 1


_UNSET = object()


def check_receipt(d, exe_hash, sha, size, need_quiet=True, arm_env=_UNSET, gpu=_UNSET):
    """The machine-load.json of a scene directory must describe this run's exe, sha and size and a passed quiet gate. -> the receipt.
    A capture request (run_one) also passes the arm env overrides and GPU: a kept scene captured under other ones is another experiment."""
    path = d / "machine-load.json"
    if not path.exists():
        raise ValueError(f"{d}: no machine-load.json receipt (incomplete or foreign scene)")
    rec = json.loads(path.read_text(encoding="utf-8"))
    problems = []
    if exe_hash and rec.get("exe_sha256") != exe_hash:
        problems.append(f"exe_sha256 {rec.get('exe_sha256')} != {exe_hash}")
    if sha and rec.get("expected_sha") != sha:
        problems.append(f"expected_sha {rec.get('expected_sha')} != {sha}")
    if size and rec.get("size") != list(size):
        problems.append(f"size {rec.get('size')} != {list(size)}")
    if arm_env is not _UNSET and (rec.get("arm_env") or {}) != (arm_env or {}):
        problems.append(f"arm_env {rec.get('arm_env') or {}} != {arm_env or {}}")
    if gpu is not _UNSET and rec.get("gpu") != gpu:
        problems.append(f"gpu {rec.get('gpu')} != {gpu}")
    if need_quiet and rec.get("quiet_gate_passed") is False:
        problems.append("quiet gate did not pass")
    if problems:
        raise ValueError(f"{d}: stale or mixed input: " + "; ".join(problems))
    return rec


def timing_window_problem(state, own_pid, holds):
    """What stops a whose_mc2 state from being this process's own clean exclusive window (None = fine). Our own holds (an exclusive window is one
    record per GPU, all ours) are never foreign; a lane engine running without any lease record, or another process's hold, is named."""
    if state.get("processes"):
        return "engines running: " + ", ".join(f"{p.get('image')} pid {p.get('pid')} ({p.get('exe')}, {p.get('gpu')})" for p in state["processes"])
    other = [h for h in state.get("lease_holds", []) if h.get("pid") != own_pid]
    if other:
        return "leases held by others: " + ", ".join(f"{h.get('label')} pid {h.get('pid')}" for h in other)
    if not holds:
        return "this process holds no lease"
    return None


def only_headless(state, lease):
    """True when headless lane games are all that stops this window (timing_window_problem)."""
    headless = {pid for pid, _ in lease.headless_lane_engines()}
    return bool(headless) and {p.get("pid") for p in state.get("processes") or []} <= headless and \
        timing_window_problem(dict(state, processes=[]), os.getpid(), lease.holds()) is None


def capture_one(args, name, d, exe, arm_env, label, *, exe_hash, remaining, gate, quiet, scenario, size, cores, quiet_pct, timing, stable_clocks, lease):
    """The game run itself; a timing run is called under the quiet lease."""
    with (OnscreenLock(remaining) if args.onscreen else contextlib.nullcontext()):
        # capture_lease already took the exclusive window after the reservation drain; a bare call (tests, other drivers) takes it here
        window = (contextlib.nullcontext() if lease.holds_xtx_timing() else
                  lease.exclusive_window(TIMING_LABEL, timeout_s=min(remaining(), max(30.0, min(600.0, quiet_lease.remaining_s() - 60.0))))) if timing else lease.shared_window()
        with window:
            if timing:
                probe = owner_probe(remaining, "--json")
                state = json.loads(probe.stdout)
                problem = timing_window_problem(state, os.getpid(), lease.holds())
                if problem and only_headless(state, lease):
                    raise QuietLost(f"a headless lane game started before this run got the card ({problem})")   # give the card back and ask again
                if problem:
                    raise quiet_lease.QuietLeaseBusy(f"XTX timing lease could not be verified: {problem}: {probe.stdout}")
                if quiet_pct:
                    frozen = build_freeze.active_record() is not None
                    if not wait_quiet(cores, quiet_pct, min(FROZEN_RECHECK_S if frozen else QUIET_RECHECK_S, remaining())):
                        try:
                            why = build_freeze.loading_report(cores)
                        except Exception as ex:  # noqa: BLE001 report only
                            why = f"load report failed: {ex}"
                        print(f"[profile-4k] quiet gate failed{' under build freeze' if frozen else ''}: {why}", flush=True)
                        raise QuietLost("game CPU partition is busy after lease acquisition")
                    quiet = True
            else:
                lease.acquire("profile-4k", timeout_s=remaining())
            gate["remaining"] = remaining()  # charge admission only, never the capture itself
            d.mkdir(parents=True, exist_ok=True)
            with locked_install(exe.parent, lease), gpu_contention.Watch() as contention, timing_clocks(stable_clocks, d), \
                    arm_environ(name, arm_env), raise_contended(contention):
                load_before = rbb.machine_load()
                if rbb.ms.exe_block(exe)["sha256"] != exe_hash:
                    raise ExecutableChanged(f"{exe} changed or became unreadable after preflight")
                if name.startswith("battle-"):
                    seconds = args.soak_s if name.endswith("-soak") else args.duration
                    rbb.perf_run(exe, d, scenario, name.split("-")[1], size, seconds, args.sha)
                elif "@" in name:
                    mission, pose, night = elevation_scene(name, exe.parent)
                    stock_scene(exe, d, mission, size, args.dwell, sha=args.sha, gpu=args.gpu, arm_env=arm_env, pose=pose, night=night)
                elif name in OWNER_SCENES:
                    mission, pose = owner_pose(name)
                    stock_scene(exe, d, mission, size, args.dwell, sha=args.sha, gpu=args.gpu, arm_env=arm_env, pose=pose)
                else:
                    stock_scene(exe, d, name.removesuffix("-sweep"), size, args.dwell,
                                sweep=name.endswith("-sweep"), sha=args.sha, gpu=args.gpu, arm_env=arm_env)
            (d / "machine-load.json").write_text(json.dumps({"quiet_gate_passed": quiet, "game_cpus": cores,
                "clock_mode": "stable" if stable_clocks else None, "arm": label, "arm_env": arm_env, "exe": str(exe),
                "exe_sha256": exe_hash, "expected_sha": args.sha, "size": list(size), "gpu": args.gpu,
                "adapters": rbb.host_lease.host_gpu_names() if sys.platform == "win32" else None,
                "before": load_before, "after": rbb.machine_load(), "gpu_contention": contention.evidence}, indent=1), encoding="utf-8")
            if contention.evidence:
                print(f"[profile-4k] {name}: {contention.warn_line()}", flush=True)


@contextlib.contextmanager
def raise_contended(watch):
    """A game run that fails (exit code, timeout, verdict, e.g. VK present init) while the watch recorded contention is ContendedNotRun."""
    try:
        yield
    except RuntimeError as exc:
        if isinstance(exc, (ExecutableChanged, ContendedNotRun)):
            raise
        watch.sample()
        err = contended_failure(exc, watch.evidence)
        if err is exc:
            raise
        raise err from exc


@contextlib.contextmanager
def arm_environ(name, arm_env):
    """Battle scenes read the process environment (rbb.environment forwards four gates): set the arm's, refuse any it would drop silently."""
    if not arm_env or not name.startswith("battle-"):
        yield
        return
    unsupported = sorted(set(arm_env) - BATTLE_ARM_KEYS)
    if unsupported:
        raise RuntimeError(f"{name}: arm env {unsupported} is not forwarded by the battle harness (supported: {sorted(BATTLE_ARM_KEYS)})")
    saved = {k: os.environ.get(k) for k in arm_env}
    os.environ.update(arm_env)
    try:
        yield
    finally:
        for k, v in saved.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v


def preflight(plan, sha, vary=()):
    """Check every distinct executable before spending even the first capture."""
    if sha is not None and not re.fullmatch(r"[0-9a-f]{40}", sha):
        raise ValueError("--sha requires a full 40-digit hexadecimal commit")
    identities, options = {}, {}
    for scene, _, exe, env, label in plan:
        if scene.startswith("battle-") and set(env) - BATTLE_ARM_KEYS:
            raise ValueError(f"{scene}: unsupported arm keys {sorted(set(env) - BATTLE_ARM_KEYS)}")
        if exe not in identities:
            try:
                identity = rbb.stock_identity(exe, sha) if sha else rbb.ms.exe_block(exe)
                if not identity or not identity.get("sha256"):
                    raise ValueError("missing executable")
            except (OSError, ValueError) as exc:
                raise ValueError(f"{exe} (expected {sha}): {exc}") from exc
            identities[exe] = identity["sha256"]
        if label and label not in options:
            options[label] = render_options_pin.record(exe.parent, env)
    if options:
        render_options_pin.require_same(*options.values(), vary=vary)
        roots = {exe.parent for exe in identities}
        if len(roots) > 1:
            assets = (rbb.content_identity(root) for root in roots)
            if len({(a["sha256"], a["shaders_sha256"]) for a in assets}) > 1:
                raise ValueError("A/B install assets differ")
    return identities


def capture_plan(args, plan, identities, gate, *, out, scenario, size, cores, quiet_pct, timing, stable_clocks, lease):
    """Every capture of the plan. -> 0, or 1 when one could not run (it says why)."""
    for name, d, run_exe, arm_env, label in plan:
        try:
            run_one(args, name, d, run_exe, arm_env, label, exe_hash=identities[run_exe], out=out, scenario=scenario, size=size, cores=cores,
                    quiet_pct=quiet_pct, timing=timing, stable_clocks=stable_clocks, lease=lease, gate=gate)
        except ExecutableChanged as exc:
            print(f"[profile-4k] NOT RUN: {exc}", flush=True)
            return 1
        except ContendedNotRun as exc:
            print(f"[profile-4k] NOT RUN + WARN: {d}: {exc}. Timing pending, retry when the GPU is free.", flush=True)
            return 1
        except (QuietLost, quiet_lease.QuietLeaseBusy, rbb.host_lease.HostLeaseBusy) as exc:
            poses = scenario.get("bookmarks") if name.startswith("battle-") else CAMERA_SET
            print(f"[profile-4k] NOT RUN: {d}: {exc}. Timing pending, retry when idle. "
                  f"budget={args.quiet_wait_s}s scenes={args.scenes} poses={poses} size={size} "
                  f"arms={args.arm} pairs={args.pairs} dwell={args.dwell}s duration={args.duration}s exe_sha256={identities}", flush=True)
            return 1
    return 0


def run(args):
    if args.gpu == "xtx" and sys.platform == "win32":
        names = rbb.host_lease.host_gpu_names()
        if names is not None and not any("7900 xtx" in n for n in names):
            raise RuntimeError("profile_4k is a PC/XTX-only tool (the 3 ms target is defined on the RX 7900 XTX); "
                               f"this host has no RX 7900 XTX (adapters: {', '.join(names)}). Use --gpu 2070 for a non-timing run.")
    os.environ["MC2_HARNESS_GPU"] = args.gpu
    timing = sys.platform == "win32" and args.gpu == "xtx"
    if timing and args.quiet_pct is not None and not 0 < args.quiet_pct <= 50:
        print("[profile-4k] NOT RUN: XTX timing requires 0 < --quiet-pct <= 50", flush=True)
        return 1
    stable_clocks = timing and shutil.which("RadeonDeveloperPanelCLI.exe") is not None
    lease = rbb.host_lease
    cores = lease.game_cores()
    quiet_pct = args.quiet_pct if args.quiet_pct is not None else (50 if timing else 0)
    if timing and (lease.redirected() or lease.disabled() or os.environ.get("MC2_NO_CPU_PIN")
                   or os.environ.get("MC2_HOST_LEASE_BATCH")):
        raise RuntimeError("XTX timing needs the shared host lease and CPU_SPLIT affinity")
    if stable_clocks:
        info = subprocess.run(["RadeonDeveloperPanelCLI.exe", "--system-info"], check=True, capture_output=True, text=True,
                              timeout=15, **console_child.child_kwargs(redirected=True)).stdout
        if "GPUs (1):" not in info or "AMD Radeon RX 7900 XTX" not in info:
            raise RuntimeError("stable clock selection needs a single AMD device, the RX 7900 XTX")
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    arms = parse_arms(args.arm or [])
    if arms and args.pairs < 3:
        raise RuntimeError("--arm needs --pairs >= 3 (one pair is not a comparison)")
    if not arms and not args.exe:
        raise RuntimeError("--exe is required")
    exe = args.exe.resolve() if args.exe else None
    scenario = json.loads(rbb.SCENARIO.read_text(encoding="utf-8"))
    size = (args.width, args.height)
    names = scene_names(args.scenes)
    if acceptance_pinned(args.scenes) and (args.width, args.height) != (4096, 2160):
        raise RuntimeError("the 3 ms acceptance poses are defined at native 4096x2160: pass --width 4096 --height 2160")
    if args.onscreen:
        onscreen_setup()
    # plan: (scene, directory, exe, arm env, label). Plain runs: one per scene. Arms: per scene, `pairs` interleaved A/B pairs.
    plan = []
    for name in names:
        if not arms:
            plan.append((name, out / name, exe, {}, None))
            continue
        labels = [a[0] for a in arms]
        spec = {a[0]: a for a in arms}
        for k in range(args.pairs):
            for label in arm_order(k, labels):
                arm_exe = spec[label][2] or exe
                if arm_exe is None:
                    raise RuntimeError(f"arm {label}: no exe (give --exe or {label}:exe=PATH)")
                plan.append((name, out / name / f"pair{k}" / label, arm_exe.resolve(), spec[label][1], label))
    try:
        identities = preflight(plan, args.sha, getattr(args, "vary", None) or ())
    except (ValueError, render_options_pin.OptionsMismatch) as exc:
        print(f"[profile-4k] NOT RUN: preflight: {exc}", flush=True)
        return 1
    gate = {"runs": 0, "passed": 0, "turn": Turn()}
    try:
        rc = capture_plan(args, plan, identities, gate, out=out, scenario=scenario, size=size, cores=cores, quiet_pct=quiet_pct, timing=timing,
                          stable_clocks=stable_clocks, lease=lease)
    finally:
        gate["turn"].end()
    if rc:
        return rc
    if gate["runs"]:
        print(f"[profile-4k] quiet gate passed {gate['passed']}/{gate['runs']} runs", flush=True)
    for name in names if arms else ():
        rep = paired_report(out, name, [a[0] for a in arms], args.pairs)
        print(f"[profile-4k] paired {name}: {rep['complete_pairs']}/{args.pairs} complete pairs; "
              f"{json.dumps({m: v['mean_delta'] for m, v in rep['metrics'].items()})}", flush=True)
    return 0 if arms else analyze(args)   # arm runs report through paired_report (their scene dirs hold pairN/ subdirs)


def analyze(args):
    out = args.out.resolve()
    sha = args.sha or "unknown"
    scenes, hashes = [], {}
    for name in scene_names(args.scenes):
        d = out / name
        if not (d / "frames.jsonl").exists():
            print(f"[profile-4k] NOT RUN: scene {name} is missing {d / 'frames.jsonl'}; no report is written for a partial set", flush=True)
            return 1
        try:
            rec = check_receipt(d, None, args.sha, (args.width, args.height))
            hashes[name] = rec.get("exe_sha256")
            if name.endswith("-soak"):
                write_soak(out, name, soak_stats(d))
            meta = {"width": args.width, "height": args.height, "dwell_s": args.dwell, "gpu": rec.get("gpu"), "adapters": rec.get("adapters"),
                    "exe_sha256": rec.get("exe_sha256"), "clock_mode": rec.get("clock_mode"), "quiet_gate_passed": rec.get("quiet_gate_passed"),
                    "game_cpus": rec.get("game_cpus"), "cpu_load_before": (rec.get("before") or {}).get("cpu_percent"),
                    "gpu_contention": rec.get("gpu_contention") or []}
            if meta["gpu_contention"]:
                print(f"[profile-4k] WARN: {name}: GPU contended during the capture (its ms are a warning, not a verdict): "
                      + "; ".join(meta["gpu_contention"]), flush=True)
            scenes.append(analyze_scene(name, d, meta, min_samples=args.min_samples))
        except ValueError as exc:
            print(f"[profile-4k] NOT RUN: {exc}", flush=True)
            return 1
    if len(set(hashes.values())) > 1:
        print(f"[profile-4k] NOT RUN: mixed executables across scenes: {hashes}", flush=True)
        return 1
    where = (f"{args.width}x{args.height} FULLSCREEN ON-SCREEN on the real monitor, GPU {args.gpu.upper()} (RX 7900 XTX)" if args.onscreen and args.gpu == "xtx"
             else f"{args.width}x{args.height} FULLSCREEN ON-SCREEN, GPU {args.gpu}" if args.onscreen
             else f"{args.width}x{args.height} windowed off-screen on the lane GPU (present excluded from GPU span)")
    note = (f"{where}. Static results skip the first {SKIP_S:.0f} s of frame time. Sweep results span the scheduled view frames. "
            "CPU busy subtracts sealed-frame and main-thread GPU waits.")
    ranked = write_reports(out, sha, scenes, note)
    for g in ranked[:6]:
        print(f"[profile-4k] hitch {g['kind']} {g['zone']}: n={g['count']} excess={g['excess']:.1f}ms worst={g['max_ms']:.1f}")
    return 0


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="cmd", required=True)
    for n in ("run", "analyze"):
        s = sub.add_parser(n)
        s.add_argument("--exe", type=Path, help="mc2.exe (optional when every arm has exe=)")
        s.add_argument("--out", type=Path, required=True)
        s.add_argument("--scenes", default=",".join(ALL_SCENES))
        s.add_argument("--width", type=int, default=3840)
        s.add_argument("--height", type=int, default=2160)
        s.add_argument("--dwell", type=float, default=8.0, help="seconds per camera pose on the stock scenes")
        s.add_argument("--duration", type=int, default=30, help="battle scenes: seconds (the bench cycles its 4 views over it)")
        s.add_argument("--gpu", default="xtx", choices=("xtx", "2070"))
        s.add_argument("--onscreen", action="store_true", help="fullscreen on the real monitor (owner-approved overnight; holds the cross-lane onscreen.lock)")
        s.add_argument("--soak-s", type=int, default=120, help="seconds for battle-day-soak / battle-night-soak scenes")
        s.add_argument("--quiet-pct", type=float, help="game CPU load limit (XTX timing requires >0 and <=50 percent, default 50)")
        s.add_argument("--quiet-wait-s", type=float, default=300, help="total admission seconds across all scenes and arms, excluding capture time")
        s.add_argument("--drain-wait-s", type=float, default=1500, help="XTX timing: per capture, retry up to this long (45 s holds, released between) for lane builds/deploys already running to finish")
        s.add_argument("--min-samples", type=int, default=MIN_SAMPLES, help="valid CPU and GPU frames required per scene (0 disables)")
        s.add_argument("--sha", help="full 40-digit build commit expected for every exe")
        s.add_argument("--arm", action="append", metavar="LABEL:K=V[,K=V][,exe=PATH]",
                       help="PERF-41: twice (A then B) for paired A/B runs interleaved AB/BA in one quiet window; arm env overrides one game gate set")
        s.add_argument("--pairs", type=int, default=3, help="number of A/B pairs per scene with --arm (>= 3)")
        s.add_argument("--vary", type=lambda t: [k.strip() for k in t.split(",") if k.strip()], default=[], metavar="Key[,Key]",
                       help="render options the two --arm runs may differ in on purpose (e.g. ColourGrade); any other difference is still refused")
    args = p.parse_args()
    return run(args) if args.cmd == "run" else analyze(args)


if __name__ == "__main__":
    raise SystemExit(main())

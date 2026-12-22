#!/usr/bin/env python3
"""Integrated mc2_24 battle evidence; game launches belong to the existing harnesses."""
from __future__ import annotations

import argparse
import contextlib
import functools
import hashlib
import json
import math
import os
from pathlib import Path
import re
import statistics
import sys
import threading
import time

import manifest_schema as ms
import stage_root as stages
import run_visual_capture as capture
from smoke_lib import deploy_lease, fingerprint, host_lease, render_options_pin, runner

def _cc_kw(redirected=False):
    """Console-child rule (scripts/console_child.py): no console window from a consoleless parent."""
    try:
        import os as _os, sys as _sys
        from pathlib import Path as _P
        for _d in [_P(__file__).resolve().parent, *_P(__file__).resolve().parents, _P("A:/Games/mc2-maintools")]:  # drive-path: ok PC-only maintools fallback
            if (_d / "scripts" / "console_child.py").is_file():
                _sys.path.insert(0, str(_d / "scripts")); break
        import console_child
        return console_child.child_kwargs(redirected=redirected)
    except Exception:
        return {"creationflags": 0x08000000} if __import__("os").name == "nt" else {}


ROOT = Path(__file__).resolve().parents[1]
SCENARIO = ROOT / "tests/visual/bookmarks/battle_bench_v1.json"
DEFAULT_EXE = Path("D:/mc2-installs/mc2-win64-mapgen/mc2.exe")
PASSES = {
    "terrain": ("VKIsl.Terrain",),
    "shadows": ("VKIsl.Shadow.",), "vegetation": ("VKIsl.Vegetation",),
    "props": ("VKIsl.Props", "VKIsl.Props.Late"), "mechs": ("VKIsl.Mech", "VKIsl.Mech.Skin"), "water": ("VKIsl.Water",),
    "post": ("VKIsl.Post.", "VKIsl.Present.Composite"), "vfx": ("VKIsl.Vfx",),
}
STOCK_MISSIONS = ("mc2_01", "mc2_10", "mc2_15", "mc2_19")
CORNER = {"name": "corner", "pos": [99999, 99999, 0], "rot": -45, "alt": 5853.4658, "proj": 12.5}


def stock_identity(exe, expected_sha):
    """Historical runs name their reference explicitly; harness HEAD is irrelevant."""
    if not re.fullmatch(r"[0-9a-f]{40}", expected_sha or ""):
        raise ValueError("stock corner requires a resolved 40-digit --ref-commit")
    identity = ms.exe_block(exe)
    provenance = ms.binary_provenance(identity, {"commit": expected_sha})
    if (not identity or not identity.get("sha256") or not provenance.get("available")
            or provenance.get("dirty") is not False or not provenance.get("source_head_matches_binary")):
        raise ValueError("missing, dirty or mismatched binary provenance")
    return identity


def stock_commands(directory):
    return f"bench_output {directory / 'frames.jsonl'}\n{view_command(CORNER)}\n"


def prepare_stock(directory):
    directory.mkdir(parents=True, exist_ok=False)
    channel = directory / "commands.txt"
    channel.write_text(stock_commands(directory), encoding="utf-8")
    return channel


def summarize_stock(directory, log):
    """Whole frames after the acknowledged pose; CPU work, never display intervals."""
    verify = (directory / "commands.txt.ack").read_text(encoding="utf-8")
    if f"{view_command(CORNER)} -> ok" not in verify or "bench_output " not in verify or " -> blocked" in verify:
        raise ValueError("stock corner/output acknowledgement missing or blocked")
    rows = read_frames(directory)
    clocks = [r for r in rows if r.get("type") == "clock"]
    views = [r for r in rows if r.get("type") == "view"]
    if len(clocks) != 1 or len(views) != 1 or "event=mission_ready" not in log:
        raise ValueError("missing post-load clock or unique corner pose")
    view = views[0]
    if (view.get("pos") != CORNER["pos"][:2] or view.get("yaw") != CORNER["rot"]
            or abs(view.get("alt", 0) - CORNER["alt"]) > .001 or view.get("pitch") != CORNER["proj"]):
        raise ValueError("acknowledged corner pose mismatch")
    start = max(clocks[0]["frame"], view["frame"])
    cpu = [r for r in rows if r.get("type") == "cpu" and r["frame"] > start]
    values = [r["ms"] for r in cpu]
    if not values or any(isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v) or v < 0 for v in values):
        raise ValueError("empty or invalid CPU samples")
    if any(b["frame"] != a["frame"] + 1 for a, b in zip(cpu, cpu[1:])):
        raise ValueError("nonconsecutive CPU samples")
    gpu = [r for r in rows if r.get("type") == "gpu" and cpu[0]["frame"] <= r["frame"] <= cpu[-1]["frame"]]
    if not gpu or any(not r.get("recorded") or r.get("recorded") != r.get("valid") or not math.isfinite(r["ms"]) or r["ms"] < 0 for r in gpu):
        raise ValueError("missing or invalid GPU samples")
    worlds = [r for r in rows if r.get("type") == "world" and r["frame"] >= start]
    return {"cpu_work": {**distribution(values), "over_6_06_ms": sum(v > 6.06 for v in values),
                         "over_8_33_ms": sum(v > 8.33 for v in values)},
            "main_ms": main_thread_distribution(cpu),
            "gpu_frame": distribution([r["ms"] for r in gpu]), "acknowledged_pose": view,
            "sampling": {"first_frame": cpu[0]["frame"], "last_frame": cpu[-1]["frame"],
                         "pose_frame_excluded": start, "pose_sim_s": view["sim_s"],
                         "last_world_sim_s": max((r["sim_s"] for r in worlds), default=None),
                         "cpu_work_sum_s": sum(values) / 1000},
            "metric": "CPU work times before the FPS cap (cap disabled), not measured display intervals",
            "raw": str(directory / "frames.jsonl")}


def stock_run(exe, directory, mission, expected_sha):
    """One stock 20-second run. Caller holds host then install leases."""
    saved = {k: v for k, v in os.environ.items() if k.startswith("MC2_")}
    try:
        for key in saved:
            if key != "MC2_VK_DEVICE" and not key.startswith(("MC2_HOST_", "MC2_DEPLOY_", "MC2_CHILD_", "MC2_HARNESS_")):
                os.environ.pop(key, None)
        return _stock_run(exe, directory, mission, expected_sha)
    finally:
        for key in list(os.environ):
            if key.startswith("MC2_"):
                del os.environ[key]
        os.environ.update(saved)


def _stock_run(exe, directory, mission, expected_sha):
    if mission not in STOCK_MISSIONS:
        raise ValueError("unsupported stock corner mission")
    stock_identity(exe, expected_sha)
    channel = prepare_stock(directory)
    declared = environment(channel, 1920, 1080)
    # Synthetic-battle A/B overrides never change stock replay settings.
    declared = {k: v for k, v in declared.items() if k not in {
        "MC2_SIM_OVERLAP", "MC2_SIM_OVERLAP_AUDIT", "MC2_VULKAN_VALIDATION", "MC2_FORCE_DYNAMIC_BUILDINGS", "MC2_MECH_VERTEX_PULL"}}
    env, record = capture.build_capture_env(SCENARIO, directory, 0, 30, False, declared)
    for key in ("MC2_VISUAL_BOOKMARK_CAPTURE", "MC2_VISUAL_CAPTURE_DIR", "MC2_VISUAL_CAPTURE_FRAME", "MC2_VISUAL_SETTLE"):
        env.pop(key, None)
        for section in record.values():
            if isinstance(section, dict):
                section.pop(key, None)
    actual = os.environ.copy()
    for key in runner.unregistered_ambient(actual, env):
        actual.pop(key, None)
    actual.update(runner.FORCED_ENV)
    for key, value in runner.SOFT_ENV.items():
        actual.setdefault(key, value)
    for key in runner.POPPED_ENV:
        actual.pop(key, None)
    actual.update(env)
    tags = actual.get("MC2_DIAG_TAGS") or runner.QUIET_TAG_DEFAULTS
    actual["MC2_DIAG_TAGS"] = tags + "".join(f",{t}" for t in runner.RUNNER_DIAG_TAGS if t not in tags)
    actual = capture.nofocus.apply_env(actual, small_window=False, offscreen=True, perf=True)
    record["effective"] = {k: v for k, v in actual.items() if k.startswith("MC2_")}
    record["render_options"] = render_options_pin.record(exe.parent, env)["values"]
    (directory / "environment.json").write_text(json.dumps(record, indent=2), encoding="utf-8")
    before = machine_load()
    result = runner.run_one(runner.RunConfig(exe=[str(exe)], profile="stock", stem=mission,
        duration=20, heartbeat_timeout_load_s=180, heartbeat_timeout_play_s=15,
        grace_s=240, env_extra=env, show_window=True))
    (directory / "engine.log").write_text(result.stdout_text, encoding="utf-8")
    verify_runtime(result.stdout_text, expected_sha)
    if result.exit_code or result.killed_by_timeout or not result.verdict.passed:
        raise RuntimeError(f"stock corner child failed: {directory}; exit={result.exit_code}")
    summary = summarize_stock(directory, result.stdout_text)
    times = dict((name, float(value)) for name, value in re.findall(r"\[TIMING v1\] event=(\w+) elapsed_ms=([\d.]+)", result.stdout_text))
    active_s = (times.get("mission_quit", -1) - times.get("mission_ready", 0)) / 1000
    if active_s < 19.9:
        raise ValueError("stock corner did not complete its 20s post-load duration")
    from smoke_lib import vk_profile
    gpus = sorted({p.device for p in vk_profile.parse(result.stdout_text)})
    if not gpus:
        raise ValueError("stock corner did not identify its actual GPU")
    summary.update(mission=mission, requested_duration_s=20, actual_mission_duration_s=active_s, actual_process_wall_s=result.walltime_s,
                   environment=record, actual_gpu=gpus, machine_load={"before": before, "after": machine_load()})
    (directory / "stock-corner.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    return summary


def stock_main(args):
    if not args.out or not args.ref_commit:
        raise ValueError("stock corner requires --out and --ref-commit")
    if args.baseline_exe or args.acceptance or args.runs not in (None, 1) or args.duration not in (None, 20) or args.resolution not in ("all", "1080p"):
        raise ValueError("stock corner is one 20s native-light 1080p run")
    identity = stock_identity(args.exe, args.ref_commit)

    def run():
        if stock_identity(args.exe, args.ref_commit) != identity:
            raise ValueError("binary changed during lease wait")
        stock_run(args.exe, args.out.resolve(), args.stock_corner, args.ref_commit)
    with_card_and_install("stock corner replay", args.exe.parent, run, limit_s=1200)
    return 0


def distribution(values):
    values = sorted(values)
    if not values:
        return None
    return {"n": len(values), "mean_ms": statistics.mean(values), "min_ms": values[0], "median_ms": statistics.median(values), "max_ms": values[-1],
            **{f"p{p}_ms": values[math.ceil(p / 100 * len(values)) - 1] for p in (50, 95, 99)}}

def main_thread_distribution(cpu):
    """Compute percentiles over per-frame CPU time minus the main thread's sim wait."""
    values = []
    for row in cpu:
        if "main_ms" in row:
            values.append(row["main_ms"])
        elif "wait_sim_ms" in row:
            values.append(row["ms"] - row["wait_sim_ms"])  # traces before the explicit field
        else:
            return None
    return distribution(values)


# Frame-time budget (ms) for the non-blocking FRAME BUDGET row (CPU frame). The owner's 12-17 decision is GPU-side (the GPU BUDGET
# rows below: a split of the 3 ms GPU target); the CPU p99 stays unset. Old proposal kept: no frame over 15 ms in a 5 min 4K battle.
FRAME_BUDGET_MS = {"p99_ms": None, "max_ms": 15.0}


def frame_budget_verdict(dist, budget=None):
    """(p99, max, verdict) from a CPU frame distribution: FAIL if a set budget is exceeded, UNSET if any budget is None, else PASS."""
    budget = FRAME_BUDGET_MS if budget is None else budget
    got = {k: dist[k] for k in ("p99_ms", "max_ms")}
    if any(budget[k] is not None and got[k] > budget[k] for k in got):
        return got["p99_ms"], got["max_ms"], "FAIL"
    return got["p99_ms"], got["max_ms"], "UNSET" if any(v is None for v in budget.values()) else "PASS"


def frame_budget_rows(report, budget=None):
    budget = FRAME_BUDGET_MS if budget is None else budget
    shown = " ".join(f"{k[:-3]}<={'unset' if v is None else format(v, '.1f')}" for k, v in budget.items())
    rows = []
    for run in report["runs"]:
        for scene, row in run["perf"].items():
            p99, mx, verdict = frame_budget_verdict(row["cpu_frame"], budget)
            rows.append(f"FRAME BUDGET p99={p99:.3f} max={mx:.3f} vs {shown} : {verdict} (non-blocking; CPU frame ms, run {run['index']} {scene})")
    return rows


# GPU budget (PERF-03.7, owner 12-17 08:49 "budgets are a split of the 3 ms GPU target"): the target split over the PASSES groups plus
# "other" (every top-level scope no group claims). docs/perf/gpu-budget-3ms.json holds the split; the rows are informational and
# never change the exit status. The split is shaped for 4096x2160 (--resolution 4096); 3840x2160 rows read slightly optimistic.
GPU_BUDGET_FILE = ROOT / "docs/perf/gpu-budget-3ms.json"
OTHER_PASS = "other"
GPU_BUDGET_SCENES = ("4k", "4096")   # scene key suffixes the 4K-shaped budget is reported for; 1080p rows would be meaningless
_STATISTICS = ("p50_ms", "p95_ms", "p99_ms", "mean_ms", "max_ms")


def load_gpu_budget(path=None):
    """The checked-in split. ValueError unless every PASSES group plus 'other' has a budget and the budgets sum to target_ms."""
    path = GPU_BUDGET_FILE if path is None else Path(path)
    budget = json.loads(path.read_text(encoding="utf-8"))
    names = set(PASSES) | {OTHER_PASS}
    if not isinstance(budget, dict) or not isinstance(budget.get("passes"), dict):
        raise ValueError(f"{path}: not a budget object with a 'passes' block")
    if set(budget["passes"]) != names:
        raise ValueError(f"{path}: pass groups {sorted(budget['passes'])} != {sorted(names)}")
    for name, value in [("target_ms", budget.get("target_ms")), *budget["passes"].items()]:
        if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value) or value < 0:
            raise ValueError(f"{path}: {name} must be a finite non-negative number, got {value!r}")
    if not budget["target_ms"] > 0:
        raise ValueError(f"{path}: target_ms must be positive")
    if abs(sum(budget["passes"].values()) - budget["target_ms"]) > 1e-6:
        raise ValueError(f"{path}: passes sum to {sum(budget['passes'].values()):.3f} ms, not target_ms {budget['target_ms']}")
    for key in ("frame_statistic", "pass_statistic"):
        if budget[key] not in _STATISTICS:
            raise ValueError(f"{path}: {key} {budget[key]!r} is not a distribution() field")
    return budget


def proportional_split(measured, target_ms, step=0.05):
    """Split target_ms over the measured groups in proportion to their cost, rounded to `step` ms; the rounding remainder goes to the
    most expensive group so the split sums to target_ms exactly. measured: {group: ms}."""
    total = sum(measured.values())
    if not total > 0:
        raise ValueError("nothing measured to split")
    split = {k: round(v / total * target_ms / step) * step for k, v in measured.items()}
    biggest = max(measured, key=measured.get)
    split[biggest] += target_ms - sum(split.values())
    return {k: round(v, 6) for k, v in split.items()}


def scene_pass_costs(row, statistic):
    """{group: ms} of one summarized scene (PASSES groups plus 'other'); unmeasured groups are absent, never zero."""
    costs = {name: entry["timing"][statistic] for name, entry in row.get("gpu_passes", {}).items() if entry.get("timing")}
    if row.get("gpu_other"):
        costs[OTHER_PASS] = row["gpu_other"][statistic]
    return costs


def gpu_budget_rows(report, budget=None):
    """One GPU frame row and one row per budgeted group for every 4K-class scene: PASS/FAIL/UNMEASURED, never an exit status."""
    if budget is None:
        try:
            budget = load_gpu_budget()
        except (OSError, ValueError, KeyError, TypeError) as exc:
            return [f"GPU BUDGET unavailable: {exc}"]
    fs, ps, target = budget["frame_statistic"], budget["pass_statistic"], budget["target_ms"]
    rows = []
    for run in report["runs"]:
        for scene, row in run["perf"].items():
            if not scene.endswith(GPU_BUDGET_SCENES):
                continue
            where = f"non-blocking; run {run['index']} {scene}"
            frame = row.get("gpu_frame")
            if frame:
                value = frame[fs]
                rows.append(f"GPU BUDGET frame {fs[:-3]}={value:.3f} vs {target:.2f} : {'PASS' if value <= target else 'FAIL'} ({where})")
            else:
                rows.append(f"GPU BUDGET frame unmeasured vs {target:.2f} : UNMEASURED ({where})")
            costs = scene_pass_costs(row, ps)
            for name, limit in budget["passes"].items():
                if name not in costs:
                    rows.append(f"GPU BUDGET {name} unmeasured vs {limit:.2f} : UNMEASURED ({where})")
                    continue
                value = costs[name]
                over = f", +{value - limit:.3f}" if value > limit else ""
                rows.append(f"GPU BUDGET {name} {ps[:-3]}={value:.3f} vs {limit:.2f} : {'PASS' if value <= limit else 'FAIL'}{over} ({where})")
    return rows


def split_from(path, scene=None, statistic="p50_ms", target_ms=None):
    """Proportional split of a measured profile: a battle-bench.json (first run; `scene` or its first 4K-class scene) or a flat
    {group: ms} JSON. Returns the 'passes' block for docs/perf/gpu-budget-3ms.json."""
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    target_ms = load_gpu_budget()["target_ms"] if target_ms is None else target_ms
    if "runs" in data:
        perf = data["runs"][0]["perf"]
        scene = scene or next((k for k in perf if k.endswith(GPU_BUDGET_SCENES)), None)
        if scene not in perf:
            raise ValueError(f"no scene {scene!r} in {path} (have {sorted(perf)})")
        measured = scene_pass_costs(perf[scene], statistic)
    else:
        measured = {k: float(v) for k, v in data.items()}
    names = set(PASSES) | {OTHER_PASS}
    extra = set(measured) - names
    if extra:
        raise ValueError(f"{path}: unexpected groups {sorted(extra)}")
    for name, value in measured.items():
        if not math.isfinite(value) or value < 0:
            raise ValueError(f"{path}: {name} must be finite and non-negative, got {value!r}")
    missing = names - set(measured)
    if missing:
        raise ValueError(f"{path}: unmeasured groups {sorted(missing)}: a split needs every group measured")
    return proportional_split(measured, target_ms)


def sha_file(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def content_identity(install):
    # Stock is pinned: inactive mod payloads do not participate in file resolution.
    files = set(install.glob("*.fst"))
    files.update(p for p in (install / "paks").rglob("*.mc2pak") if p.is_file())
    for directory in ("data", "assets", "shaders"):
        files.update(p for p in (install / directory).rglob("*") if p.is_file()
                     and not any(x.lower() in {"cache", ".cache", "debug_state"} for x in p.parts)
                     and p.suffix.lower() not in {".log", ".tmp"})
    rows = [{"path": p.relative_to(install).as_posix(), "bytes": p.stat().st_size, "sha256": sha_file(p)}
            for p in sorted(files)]
    shader_rows = [r for r in rows if r["path"].startswith("shaders/")]
    content_rows = [r for r in rows if not r["path"].startswith("shaders/")]
    digest = hashlib.sha256(json.dumps(content_rows, sort_keys=True).encode()).hexdigest()
    shader_digest = hashlib.sha256(json.dumps(shader_rows, sort_keys=True).encode()).hexdigest()
    mods = [{"path": p.relative_to(install).as_posix(), "sha256": sha_file(p)} for p in sorted((install / "mods").glob("*/mod.json"))]
    return {"sha256": digest, "files": content_rows, "shaders_sha256": shader_digest, "shader_files": shader_rows,
            "active_mod": None, "installed_mod_manifests": mods,
            "mod_policy": "stock; inactive mod bytes excluded"}


def view_command(mark):
    return "bench_view {} {} {} {} {}".format(*mark["pos"][:2], mark["rot"], mark["alt"], mark["proj"])


def prepare(directory, scenario, phase):
    directory.mkdir(parents=True, exist_ok=True)
    channel = directory / "commands.txt"
    spawn = scenario["spawn"]
    commands = [f"bench_output {directory / 'frames.jsonl'}"]
    if phase == "night": commands.append("set_light night")
    for i in range(spawn["count"]):
        x = spawn["origin"][0] + i % spawn["columns"] * spawn["spacing"]
        y = spawn["origin"][1] + i // spawn["columns"] * spawn["spacing"]
        commands.append(f"spawn clone {x} {y} 0 0 {spawn['pilot']}")
    commands += ["select all", "order powerup", "bench_attack", view_command(scenario["bookmarks"][0]), "list all"]
    channel.write_text("\n".join(commands) + "\n", encoding="utf-8")
    return channel


def environment(channel, width, height):
    declared = {"MC2_TEST_SPAWN": "1", "MC2_UI_COMMAND_FILE": str(channel),
                "MC2_DETERMINISTIC_RNG": "1", "MC2_SMOKE_SEED": "0xC0FFEE", "MC2_RNG_SEED": "0xC0FFEE",
                "MC2_VK_GPU_TIMESTAMPS": "1", "MC2_FPS_CAP": "0", "MC2_VSYNC": "0",
                "MC2_WIDTH": str(width), "MC2_HEIGHT": str(height), "MC2_LAUNCHER_ENV_JSON": "0",
                "MC2_FORCE_ALL_VISIBLE": "0"}
    if os.environ.get("MC2_SIM_OVERLAP") in ("0", "1"):   # G7 A/B: the bench passes this one gate through
        declared["MC2_SIM_OVERLAP"] = os.environ["MC2_SIM_OVERLAP"]
    if os.environ.get("MC2_SIM_OVERLAP_AUDIT") in ("0", "1"):
        declared["MC2_SIM_OVERLAP_AUDIT"] = os.environ["MC2_SIM_OVERLAP_AUDIT"]
    if os.environ.get("MC2_VFX_TUBE_VS") in ("0", "1"):   # SHADERIZE-01 A/B: tube ribbons expanded in the VS
        declared["MC2_VFX_TUBE_VS"] = os.environ["MC2_VFX_TUBE_VS"]
    if os.environ.get("MC2_MECH_VERTEX_PULL") in ("0", "1"):   # SHADERIZE-03 A/B: one instanced draw per mech run
        declared["MC2_MECH_VERTEX_PULL"] = os.environ["MC2_MECH_VERTEX_PULL"]
    if "MC2_VULKAN_VALIDATION" in os.environ:
        declared["MC2_VULKAN_VALIDATION"] = os.environ["MC2_VULKAN_VALIDATION"]
    if os.environ.get("MC2_FORCE_DYNAMIC_BUILDINGS") in ("0", "1"):
        declared["MC2_FORCE_DYNAMIC_BUILDINGS"] = os.environ["MC2_FORCE_DYNAMIC_BUILDINGS"]
    return declared


def drive_views(channel, marks, duration, done, errors):
    # Acknowledgement anchors the schedule after loading and spawning, independent of lease waits.
    ack = channel.with_suffix(channel.suffix + ".ack")
    while not done.wait(0.1):
        if ack.exists() and "bench_attack -> ok" in ack.read_text(encoding="utf-8", errors="replace"):
            break
    for mark in marks[1:]:
        if done.wait(duration / len(marks)):
            return
        try:
            if channel.stat().st_size:
                raise RuntimeError("command channel not consumed")
            channel.write_text(view_command(mark) + "\n", encoding="utf-8")
        except Exception as exc:
            errors.append(str(exc))
            return


def read_frames(directory):
    rows = []
    for line in (directory / "frames.jsonl").read_text(encoding="utf-8").splitlines():
        rows.append(json.loads(line))
    return rows


# These scopes are timed inside an already measured inclusive scope. Other
# dotted names (e.g. Terrain.CullCompute) are separate passes, not children.
GPU_INCOMPLETE_MAX_FRACTION = 0.01
GAMEOS_DIR = ROOT / "GameOS/gameos"
# Nested inside an enclosing scope in ANOTHER function, so scan_gpu_scopes() cannot see it: the water reflection pass replays the
# planar terrain/props records inside its own scope (vulkan_water_island_run.cpp record_reflection -> planarTerrainRecord/planarPropsRecord).
CROSS_FUNCTION_NESTED_GPU_SCOPES = frozenset({"VKIsl.Terrain.Refl", "VKIsl.Props.Refl", "VKIsl.Props.Refl.Cull"})
# Children opened inside an enclosing scope on the same command buffer. Pinned (not derived at run time) so the accounting is
# deterministic; test_battle_bench checks it equals scan_gpu_scopes(GameOS) nested set + CROSS_FUNCTION_NESTED_GPU_SCOPES, so a new
# nested scope fails the test instead of being counted twice. Props.Cull, Props.Late, Mech.Skin and Shadow.Skin are separate scopes.
NESTED_GPU_SCOPES = frozenset({
    "VKIsl.Props.Opaque", "VKIsl.Props.Core", "VKIsl.Props.Core.Depth", "VKIsl.Props.Fringe", "VKIsl.Props.Refl.Core",
    "VKIsl.Props.Core.Q0", "VKIsl.Props.Core.Q1", "VKIsl.Props.Core.Q2", "VKIsl.Props.Core.Q3",
    "VKIsl.Terrain.DepthPrepass", "VKIsl.Terrain.Patches", "VKIsl.Terrain.Refl.Patches", "VKIsl.Terrain.Skirts",
    "VKIsl.Vegetation.Depth", "VKIsl.Vegetation.Shade",
    "VKIsl.Water.Absorb", "VKIsl.Water.Idle", *(f"VKIsl.Water.Mode{i}" for i in range(8)),
    "VKIsl.Water.Reflection.Coverage", "VKIsl.Water.Reflection.Mask", "VKIsl.Water.Reflection.DepthCopy",
    "VKIsl.Post.AtmosphereComposite", "VKIsl.Post.FroxelComposite", "VKIsl.Post.ValleyFog",
    "VKIsl.Present.Compass",
}) | CROSS_FUNCTION_NESTED_GPU_SCOPES
# vk_gpu_profile.cpp emits "gap:<pass>" rows: idle GPU time before <pass>, not pass work.
GPU_GAP_PREFIX = "gap:"

_SCOPE_OPEN = re.compile(r"\bMC2_VK_GPU_SCOPE(?:_TRIS|_CENSUS)?\s*\(|\bgpuprof::Scope\s+(\w+)\s*\(")


_LEXEMES = re.compile(r"//[^\n]*|/\*.*?\*/|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'", re.S)


def _blank(text, keep_strings):
    """Same-length copy with comments (and, unless keep_strings, string/char literal bodies) blanked, so offsets line up."""
    def sub(m):
        t = m.group(0)
        if t[0] in "\"'":
            return t if keep_strings else t[0] + " " * (len(t) - 2) + t[-1]
        return re.sub(r"[^\n]", " ", t)
    return _LEXEMES.sub(sub, text)


def _call_args(code, start):
    """Top-level comma-split arguments of the call whose '(' is at code[start]; returns (args, index after ')')."""
    depth, args, cur, i = 0, [], start + 1, start
    while i < len(code):
        c = code[i]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                args.append(code[cur:i])
                return args, i + 1
        elif c == "," and depth == 1:
            args.append(code[cur:i])
            cur = i + 1
        elif c == '"':
            i = code.index('"', i + 1) if '"' in code[i + 1:i + 400] else i
        i += 1
    return args, len(code)


def _scope_names(expr, code, pos):
    """String literals of a scope-name argument; an indexed array (names[q]) resolves to its nearest preceding definition."""
    names = re.findall(r'"([^"]+)"', expr)
    for ident in re.findall(r"\b(\w+)\s*\[", expr):
        defs = list(re.finditer(rf"\b{ident}\s*\[\s*\w*\s*\]\s*=\s*\{{([^}}]*)\}}", code[:pos]))
        if defs:
            names += re.findall(r'"([^"]+)"', defs[-1].group(1))
    return names


@functools.lru_cache(maxsize=4)
def scan_gpu_scopes(gameos_dir=GAMEOS_DIR):
    """Every GPU scope name registered in GameOS (MC2_VK_GPU_SCOPE[_TRIS] and direct gpuprof::Scope) and the names opened while
    another scope of the same function is still open (brace depth, var.end()). Cross-function nesting is not visible here."""
    names, nested = set(), set()
    for path in sorted(Path(gameos_dir).glob("*.cpp")):
        text = path.read_text(encoding="utf-8", errors="replace")
        if "MC2_VK_GPU_SCOPE" not in text and "gpuprof::Scope" not in text:
            continue
        code, bare = _blank(text, True), _blank(text, False)
        events = []
        for m in _SCOPE_OPEN.finditer(code):
            args, _ = _call_args(code, m.end() - 1)
            var, expr = (m.group(1), args[1] if len(args) > 1 else "") if m.group(1) else (args[0].strip() if args else "", args[2] if len(args) > 2 else "")
            found = _scope_names(expr, code, m.start())
            if found:
                events.append((m.start(), "open", var.strip(), found))
        for m in re.finditer(r"\b(\w+)\s*\.\s*end\s*\(\s*\)", bare):
            events.append((m.start(), "end", m.group(1), None))
        events += [(m.start(), m.group(0), None, None) for m in re.finditer(r"[{}]", bare)]
        stack, depth = [], 0
        for _, kind, var, found in sorted(events, key=lambda ev: ev[0]):
            if kind == "{":
                depth += 1
            elif kind == "}":
                depth -= 1
                stack = [s for s in stack if s[1] <= depth]
            elif kind == "open":
                names.update(found)
                if stack:
                    nested.update(found)
                stack.append((var, depth))
            else:
                for k in range(len(stack) - 1, -1, -1):
                    if stack[k][0] == var:
                        del stack[k]
                        break
    return names, nested


def gpu_pass_sum(passes):
    """Top-level pass work only: nested children are inside their parent's time, gap rows are idle time."""
    return sum(value for name, value in passes.items() if name not in NESTED_GPU_SCOPES and not name.startswith(GPU_GAP_PREFIX))


def gpu_gap_sum(passes):
    return sum(value for name, value in passes.items() if name.startswith(GPU_GAP_PREFIX))


def pass_bucket_scopes(prefixes, scopes):
    """Scopes a PASSES bucket sums: exact names, or a trailing-dot prefix; a nested child of a matched parent never counts twice."""
    return [k for k in scopes if k not in NESTED_GPU_SCOPES and any(k == p or (p.endswith(".") and k.startswith(p)) for p in prefixes)]


def gpu_scope_check(scopes, gameos_dir=GAMEOS_DIR):
    """Missing-scope detection for the pass sum. unknown: measured names the GameOS scan does not register, so their nesting is
    unverified (None when no source tree). nested_with_gap: NESTED_GPU_SCOPES names that also carry a gap: row, i.e. began after
    idle GPU time, so they were not inside a parent and the sum dropped real work."""
    known = scan_gpu_scopes(gameos_dir)[0] if Path(gameos_dir).is_dir() else None
    return {"unknown": None if known is None else sorted(k for k in scopes if not k.startswith(GPU_GAP_PREFIX) and k not in known),
            "nested_with_gap": sorted(k for k in NESTED_GPU_SCOPES if GPU_GAP_PREFIX + k in scopes)}


def machine_load():
    """Sample outside the benchmark lifetime, so every mc2 PID is another run."""
    try:
        import psutil
        cpu = psutil.cpu_percent(interval=0.5)
        engines = []
        for proc in psutil.process_iter(["pid", "name", "exe"]):
            if (proc.info.get("name") or "").lower() == "mc2.exe":
                engines.append(dict(proc.info))
        return {"cpu_percent": cpu, "other_mc2_processes": engines, "sampled_at": time.time()}
    except Exception as exc:  # advisory evidence; unavailable data stays explicitly unknown
        return {"cpu_percent": None, "other_mc2_processes": None, "error": str(exc)}


def summarize(directory, log, scenario):
    rows = read_frames(directory)
    worlds = [r for r in rows if r["type"] == "world"]
    if not worlds:
        raise ValueError(f"no world evidence: {directory}")
    start = next((r["frame"] for r in rows if r["type"] == "clock" and "frame" in r), worlds[0]["frame"])
    samples = [r for r in rows if r.get("frame", 0) >= start]
    gpu = [r for r in samples if r["type"] == "gpu"]
    # Frames before `start` (load-in) are already excluded. A few incomplete rows elsewhere (a stall, a streaming hitch: 12 of
    # 5613 in the W148 quiet window) are dropped and counted; a large fraction still refuses the run.
    incomplete = [r for r in gpu if r["recorded"] != r["valid"]]
    if not gpu or len(incomplete) > GPU_INCOMPLETE_MAX_FRACTION * len(gpu) or len(incomplete) == len(gpu):
        raise ValueError(f"missing or incomplete per-frame GPU timestamps ({len(incomplete)} of {len(gpu)} frames)")
    if incomplete:
        print(f"[battle-bench] {len(incomplete)} of {len(gpu)} GPU frames had incomplete timestamps (dropped, "
              f"frames {incomplete[0]['frame']}..{incomplete[-1]['frame']})", flush=True)
        gpu = [r for r in gpu if r["recorded"] == r["valid"]]
    cpu = [r for r in samples if r["type"] == "cpu"]
    ticks = [r for r in samples if r["type"] == "tick"]
    memory = [r for r in rows if r["type"] == "memory"]
    scopes = sorted({k for r in gpu for k in r["passes"]})
    scope_check = gpu_scope_check(scopes)
    if scope_check["unknown"] or scope_check["nested_with_gap"]:
        print(f"[battle-bench] WARNING GPU pass sum classification is unverified: {scope_check} (see NESTED_GPU_SCOPES)", flush=True)
    by_pass = {}
    for name, prefixes in PASSES.items():
        matched = pass_bucket_scopes(prefixes, scopes)
        # No matching producer means unmeasured, never a fabricated zero.
        by_pass[name] = {"scopes": matched, "timing": distribution([sum(r["passes"].get(k, 0) for k in matched) for r in gpu]) if matched else None}
    # "other": top-level scopes no group claims (sky, light lists, HZB, present/HUD, RT upkeep...); nested children are already inside
    # their parent's time. Per frame, so its distribution is real, not a sum of per-scope percentiles.
    claimed = {k for entry in by_pass.values() for k in entry["scopes"]}
    other = [k for k in scopes if k not in claimed and k not in NESTED_GPU_SCOPES]
    times = dict((name, float(value)) for name, value in re.findall(r"\[TIMING v1\] event=(\w+) elapsed_ms=([\d.]+)", log))
    ack = (directory / "commands.txt.ack").read_text(encoding="utf-8", errors="replace")
    spawn_acks = re.findall(r"spawn clone .*? -> (\w+) \(([^\n]+)\)", ack)
    if len(spawn_acks) != scenario["spawn"]["count"] or any(status != "ok" or "WARNING" in detail for status, detail in spawn_acks):
        raise ValueError("spawn fixture failed health/count checks; inspect commands.txt.ack")
    destruction = max(r["destroyed"] for r in worlds) - worlds[0]["destroyed"]
    if destruction <= 0 or not any(r["type"] == "orders" and r["attacks"] > 0 for r in rows):
        raise ValueError("battle did not produce destruction and attack orders")
    return {"gpu_incomplete_frames": len(incomplete), "gpu_frame": distribution([r["ms"] for r in gpu]), "gpu_passes": by_pass,
            "gpu_pass_sum": distribution([gpu_pass_sum(r["passes"]) for r in gpu]),
            "gpu_gap_sum": distribution([gpu_gap_sum(r["passes"]) for r in gpu]), "gpu_scope_check": scope_check,
            "gpu_other": distribution([sum(r["passes"].get(k, 0) for k in other) for r in gpu]) if other else None,
            "gpu_other_scopes": other,
            "gpu_scopes": {k: distribution([r["passes"].get(k, 0) for r in gpu]) for k in scopes},
            "cpu_frame": distribution([r["ms"] for r in cpu]), "sim_tick": distribution([r["ms"] for r in ticks]),
            "main_ms": main_thread_distribution(cpu),
            "tick_spikes_over_1ms": [r for r in ticks if r["ms"] > 1],
            "catch_up_bursts": [r for r in cpu if r["ticks"] > 1],
            "max_ticks_per_frame": max((r["ticks"] for r in cpu), default=0),
            "tick_model": "fixed_30hz_sim_tick; sim_tick is one sim pass (R2), a render frame runs zero or more passes",
            "memory": {"vram_peak_mib": max((r["gpu"]["proc_dedicated_mb"] for r in memory), default=-1),
                       "vk_allocated_peak_mib": max((r["gpu"]["vk_allocated_mb"] for r in memory), default=-1),
                       "working_set_peak_bytes": max((r["working_set_peak_bytes"] for r in memory), default=0),
                       "sampling": "every 120 frames; process working set is OS lifetime peak"},
            "load_ms": times.get("mission_ready"), "world": {"movers_peak": max(r["movers"] for r in worlds),
                "units_alive_peak": max(r["units_alive"] for r in worlds), "mechs_peak": max(r["mechs"] for r in worlds),
                "new_destructions": destruction, "samples": worlds},
            "views": [r for r in rows if r["type"] == "view"], "warmup_sim_seconds": 0,
            "driver_receipts": [line for line in log.splitlines() if re.search(r"\[.*(?:DEVICE|VK_DEVICE|VULKAN).*\]|driver|deviceName", line, re.I)],
            "scope_note": "Pass sum excludes NESTED_GPU_SCOPES and gap: idle rows (gpu_gap_sum). GPU frame is the timestamp span, not a sum of passes; gaps and overlap can differ.",
            "raw": str(directory / "frames.jsonl")}


def verify_runtime(log, expected_sha):
    observed = fingerprint.parse_fingerprint(log)
    # either side may be the abbreviation (a lane passes 10 chars, the fingerprint prints 12)
    if not observed or observed["dirty"] or not (expected_sha.startswith(observed["sha"]) or observed["sha"].startswith(expected_sha)):
        raise ValueError(f"runtime build mismatch: expected {expected_sha}, observed {observed}")


def perf_run(exe, directory, scenario, phase, size, duration, expected_sha):
    channel = prepare(directory, scenario, phase)
    declared = environment(channel, *size)
    env, record = capture.build_capture_env(SCENARIO, directory, 0, 30, False, declared)
    for key in ("MC2_VISUAL_BOOKMARK_CAPTURE", "MC2_VISUAL_CAPTURE_DIR", "MC2_VISUAL_CAPTURE_FRAME", "MC2_VISUAL_SETTLE"):
        env.pop(key, None)
        for section in record.values():
            if isinstance(section, dict): section.pop(key, None)
    actual = os.environ.copy()
    for key in runner.unregistered_ambient(actual, env): actual.pop(key, None)
    actual.update(runner.FORCED_ENV)
    for key, value in runner.SOFT_ENV.items(): actual.setdefault(key, value)
    for key in runner.POPPED_ENV: actual.pop(key, None)
    actual.update(env)
    record["effective"] = {k: v for k, v in actual.items() if k.startswith("MC2_")}
    load_before = machine_load()
    done, errors = threading.Event(), []
    thread = threading.Thread(target=drive_views, args=(channel, scenario["bookmarks"], duration, done, errors), daemon=True)
    thread.start()
    try:
        result = runner.run_one(runner.RunConfig(exe=[str(exe)], profile="stock", stem=scenario["mission"],
            duration=duration, heartbeat_timeout_load_s=180, heartbeat_timeout_play_s=15,
            grace_s=240, env_extra=env, show_window=True))
    finally:
        done.set(); thread.join(timeout=2)
    load_after = machine_load()
    (directory / "engine.log").write_text(result.stdout_text, encoding="utf-8")
    (directory / "environment.json").write_text(json.dumps(record, indent=2), encoding="utf-8")
    if expected_sha is not None:  # exploratory profiles can omit --sha
        verify_runtime(result.stdout_text, expected_sha)
    violation = next((line.strip() for line in result.stdout_text.splitlines() if "[SIM_OVERLAP v1] VIOLATION" in line), "")
    if violation:   # the G7b overlap audit caught a cross-thread touch: RED whatever the timings say
        print(f"[battle_bench] RED overlap audit violation: {violation}", file=sys.stderr)
        raise RuntimeError(f"overlap audit violation: {directory}; {violation}")
    if result.exit_code or result.killed_by_timeout or not result.verdict.passed or errors:
        raise RuntimeError(f"smoke failed: {directory}; exit={result.exit_code}; verdict={result.verdict}; camera={errors}")
    summary = summarize(directory, result.stdout_text, scenario)
    summary["machine_load"] = {"before": load_before, "after": load_after}
    if len(summary["views"]) != len(scenario["bookmarks"]):
        raise ValueError("camera sweep incomplete")
    return summary


def capture_run(exe, directory, scenario, phase, expected_sha):
    channel = prepare(directory, scenario, phase)
    declared = environment(channel, 1920, 1080)
    command = [str(ROOT / "scripts/run_visual_capture.py"), "--no-kill", "--show-window",
               "--exe", str(exe), "--mission", scenario["mission"], "--bookmarks", str(SCENARIO),
               "--out-dir", str(directory), "--trigger-frame", str(scenario["capture_frame"]),
               "--settle", str(scenario["settle_frames"]), "--duration", "120"]
    for key, value in declared.items():
        command += ["--env-declare", f"{key}={value}"]
    saved_argv = sys.argv
    try:
        sys.argv = command
        with (directory / "harness.log").open("w", encoding="utf-8") as log, contextlib.redirect_stdout(log), contextlib.redirect_stderr(log):
            code = capture.main()
    finally:
        sys.argv = saved_argv
    if code:
        raise RuntimeError(f"capture refused/failed: {directory}; see harness.log")
    verify_runtime((directory / f"{scenario['mission']}_capture.log").read_text(encoding="utf-8", errors="replace"), expected_sha)
    return [str(directory / f"{scenario['mission']}_{m['name']}.png") for m in scenario["bookmarks"]]


def montage(paths, target):
    from PIL import Image, ImageDraw
    width, height = 960, 540
    canvas = Image.new("RGB", (width * 2, (height + 30) * math.ceil(len(paths) / 2)))
    draw = ImageDraw.Draw(canvas)
    for i, path in enumerate(paths):
        with Image.open(path) as source:
            canvas.paste(source.convert("RGB").resize((width, height)), (i % 2 * width, i // 2 * (height + 30) + 30))
        draw.text((i % 2 * width + 10, i // 2 * (height + 30) + 7), f"{Path(path).parent.name}: {Path(path).stem}", fill="white")
    canvas.save(target)


def table(report):
    lines = ["| Run / scene | GPU p50/p95/p99 ms | Pass sum p50/p95/p99 ms | Host CPU before/after % | Other mc2 PIDs before/after | CPU p95/p99 ms | Main p50/p95/p99 ms | Tick p95/p99 ms | VRAM MiB | Load ms |", "|---|---:|---:|---:|---|---:|---:|---:|---:|---:|"]
    for run in report["runs"]:
        for key, row in run["perf"].items():
            def timing(name, ps):
                return "/".join(f"{row[name][f'p{p}_ms']:.3f}" for p in ps)
            load = row.get("machine_load", {})
            host_cpu = "/".join(str(load.get(phase, {}).get("cpu_percent", "unknown")) for phase in ("before", "after"))
            other_pids = "/".join(str([p["pid"] for p in load.get(phase, {}).get("other_mc2_processes") or []])
                                  if load.get(phase, {}).get("other_mc2_processes") is not None else "unknown"
                                  for phase in ("before", "after"))
            pass_sum = timing("gpu_pass_sum", (50,95,99)) if row.get("gpu_pass_sum") else "unmeasured"
            main = timing("main_ms", (50,95,99)) if row.get("main_ms") else "unmeasured"
            lines.append(f"| {run['index']} / {key} | {timing('gpu_frame', (50,95,99))} | {pass_sum} | {host_cpu} | {other_pids} | {timing('cpu_frame', (95,99))} | {main} | {timing('sim_tick', (95,99))} | {row['memory']['vram_peak_mib']} | {row['load_ms']} |")
    return lines


def write_report(report, out):
    lines = [f"# Integrated battle baseline {report['sha'][:12]}", "", *table(report), "",
             "Main time subtracts each frame's simulation wait from its CPU frame time before calculating percentiles.", "",
             "GPU pass p50/p95/p99 (ms; absent scope = unmeasured):", "",
             "| Run / scene | Pass | p50 | p95 | p99 |", "|---|---|---:|---:|---:|"]
    notes = []
    for run in report["runs"]:
        for scene, row in run["perf"].items():
            for name, entry in row["gpu_passes"].items():
                t = entry["timing"]
                cells = " | ".join(f"{t[f'p{p}_ms']:.3f}" if t else "unmeasured" for p in (50,95,99))
                lines.append(f"| {run['index']} / {scene} | {name} | {cells} |")
            notes.append(f"{run['index']}/{scene}: {len(row['tick_spikes_over_1ms'])} ticks >1ms; {len(row['catch_up_bursts'])} catch-up bursts; max {row['max_ticks_per_frame']} ticks/frame; {row['world']['new_destructions']} destructions; {row['world']['movers_peak']} movers.")
    lines += ["", *notes, "", "Load policy: first launch vs repeated launch; OS/driver disk caches uncontrolled. CPU frame is elapsed work before the FPS cap, including driver waits. GPU frame is the first-to-last timestamped scope span, excluding present/vsync; pass sum excludes nested scopes and gap: idle rows. Host load is sampled before and after each process, not continuously; every mc2 PID in these snapshots belongs to another run. Remaining scopes are in JSON. VRAM is sampled, working set is OS lifetime peak.", "", "Variance (p95 max-min / mean):", "", "```json", json.dumps(report.get("variance", {}), indent=2), "```", "", "Frame budget (p99/max CPU frame ms; informational, never changes the exit status):", "", *frame_budget_rows(report), "", "GPU budget (PERF-03.7: the 3 ms GPU target split per pass group, docs/perf/gpu-budget-3ms.json, shaped for 4096x2160; informational, never changes the exit status):", "", *gpu_budget_rows(report), "", "Budget overruns (ms above p95 ceiling):", "", "```json", json.dumps(report.get("budget_violations", []), indent=2), "```", "", f"Montage: {out / 'montage.png'}"]
    (out / "battle-bench.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    (out / "battle-bench.md").write_text("\n".join(lines) + "\n", encoding="utf-8")


def diff(before, after):
    if before["scenario_sha256"] != after["scenario_sha256"] or before["content"]["sha256"] != after["content"]["sha256"]:
        raise ValueError("scenario/content mismatch: runs are not comparable")
    for key in ("profile", "render_options", "duration_s"):
        if before.get(key) != after.get(key):
            raise ValueError(f"{key} mismatch: runs are not comparable")
    print("| Scene / metric p95 ms | Before | After | Change |\n|---|---:|---:|---:|")
    for scene in before["runs"][0]["perf"]:
        for metric in ("gpu_frame", "cpu_frame", "sim_tick"):
            a = statistics.mean(r["perf"][scene][metric]["p95_ms"] for r in before["runs"])
            b = statistics.mean(r["perf"][scene][metric]["p95_ms"] for r in after["runs"])
            print(f"| {scene} / {metric} | {a:.3f} | {b:.3f} | {(b/a-1)*100:+.1f}% |")


def baseline_command(args, base_out):
    """Child invocation that benches the baseline exe with the same shape as the current run."""
    cmd = [sys.executable, str(Path(__file__).resolve()), "--exe", str(args.baseline_exe), "--out", str(base_out), "--allow-non-head",
           "--runs", str(args.runs), "--duration", str(args.duration), "--resolution", args.resolution]
    return cmd + (["--acceptance"] if args.acceptance else [])


def compare_with_baseline(args, out):
    import subprocess
    base_out = out.with_name(out.name + "-baseline")
    print(f"[battle-bench] BASELINE run: {args.baseline_exe} -> {base_out}", flush=True)
    rc = subprocess.call(baseline_command(args, base_out), **_cc_kw())  # background-launch: allow re-runs this same bench script (python child); it launches the game through its own offscreen path
    if rc:
        print(f"[battle-bench] baseline run failed rc={rc}", flush=True)
        return rc
    print("[battle-bench] BASELINE (before) vs CURRENT (after)", flush=True)
    diff(*(json.loads((d / "battle-bench.json").read_text(encoding="utf-8")) for d in (base_out, out)))
    return 0


def resolve_lengths(runs, duration, acceptance):
    """Iteration bench by default (1 run, 20 s); the 2 x 30 s acceptance shape only under --acceptance."""
    return runs or (2 if acceptance else 1), duration or (30 if acceptance else 20)


INSTALL_WAIT_S = 120.0    # the longest wait for an install folder by a run that has the graphics card (until 12-22: without end)
FOLDER_GRACE_S = 10.0     # with_card_and_install found the folder free just before, so a longer wait gives the card back (as run_smoke does)
LAUNCH_WAIT_S = 7200.0    # card and folder together: a bench that never gets both ends with the reason instead of waiting for ever


@contextlib.contextmanager
def hold_install(install, label="integrated battle benchmark", wait_s=INSTALL_WAIT_S):
    """The install's folder lease for one launch, taken after its host slot (smoke_lib/host_lease.py LOCK ORDER)."""
    deploy_lease.acquire_lease_waiting(str(install), label, wait_s)
    try:
        yield
    finally:
        deploy_lease.release_lease(str(install))


def with_card_and_install(label, install, run, exclusive=True, limit_s=LAUNCH_WAIT_S):
    """run() with the graphics card and then the install folder held, for one launch. Nothing is held while it waits for the folder: until 12-22 it
    held the card meanwhile, and nobody else could play. Raises the last reason when it does not get both within `limit_s`."""
    asked, end = time.time(), time.monotonic() + limit_s
    install = Path(install).resolve()
    started = []

    def start():
        started.append(True)
        return run()
    while True:
        left = max(0.0, end - time.monotonic())
        try:
            if not host_lease.holds():
                deploy_lease.wait_free(str(install), left)
                left = max(0.0, end - time.monotonic())
            with (host_lease.exclusive_window(label, timeout_s=left, queued=asked) if exclusive else host_lease.shared_window()):
                host_lease.acquire(label, timeout_s=left, queued=asked)   # the slot before the install folder (a no-op under the exclusive window)
                with hold_install(install, label, FOLDER_GRACE_S if host_lease.holds_alone() else left):
                    return start()
        except (host_lease.HostLeaseBusy, deploy_lease.FolderBusy) as exc:
            if started or time.monotonic() >= end:
                raise                    # a run that began is never repeated into its own output folder
            print(f"[battle-bench] not yet: {exc}", flush=True)
            time.sleep(1)


from smoke_lib.paths import PROOF_ROOT

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--stock-corner", choices=STOCK_MISSIONS, help="stock mission, native lighting; no clones or attack commands")
    parser.add_argument("--ref-commit", help="resolved historical SHA for --stock-corner")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--runs", type=int, default=None, help="default 1 (2 with --acceptance)")
    parser.add_argument("--duration", type=int, default=None, help="seconds per run, 20..300; default 20 (30 with --acceptance); over 30 is a soak")
    parser.add_argument("--acceptance", action="store_true",
                        help="orchestrator acceptance bench in a quiet window: hold the exclusive host lease around each launch "
                             "(without it launches use a normal slot and the numbers are provisional)")
    parser.add_argument("--resolution", choices=("all", "1080p", "4k", "4096"), default="all",
                        help="all = 4k (3840x2160) + 1080p; 4096 = 4096x2160, the native size of the 3 ms GPU target (asked for by name only)")
    parser.add_argument("--split-from", type=Path, metavar="JSON",
                        help="print the proportional 3 ms split of a measured battle-bench.json (or flat {group: ms} JSON) and exit")
    parser.add_argument("--split-scene", help="with --split-from: the scene key (default: the first 4K-class scene)")
    parser.add_argument("--diff", nargs=2, type=Path, metavar=("BEFORE", "AFTER"))
    parser.add_argument("--baseline-exe", type=Path,
                        help="also bench this non-HEAD exe (a clean build of an earlier commit) with the same options and print "
                             "baseline vs --exe side by side; the baseline report lands in <out>-baseline")
    parser.add_argument("--allow-non-head", action="store_true", help=argparse.SUPPRESS)  # set for the baseline child run
    args = parser.parse_args()
    if args.split_from:
        print(json.dumps({"passes": split_from(args.split_from, args.split_scene)}, indent=2)); return 0
    if args.diff:
        diff(*(json.loads(p.read_text(encoding="utf-8")) for p in args.diff)); return 0
    if args.stock_corner:
        return stock_main(args)
    args.runs, args.duration = resolve_lengths(args.runs, args.duration, args.acceptance)
    if args.runs < 1 or not 20 <= args.duration <= 300 or (args.acceptance and args.duration > 30):
        parser.error("--runs >=1 and --duration 20..300 required (acceptance: 20..30; longer is a soak, see scripts/profile_4k.py soak tables)")
    started = time.monotonic()
    scenario = json.loads(SCENARIO.read_text(encoding="utf-8"))
    identity = ms.identity_block(generator="battle_bench", exe_path=args.exe, repo_root=ROOT, deploy_target=args.exe.parent)
    provenance = identity["binary_provenance"]
    head_ok = args.allow_non_head or provenance.get("source_head_matches_binary")  # a baseline exe is clean but deliberately not HEAD
    if provenance.get("dirty") or not provenance.get("available") or not head_ok:
        raise ValueError("commit, build and deploy a clean binary first")
    sha = provenance["commit"] if args.allow_non_head else identity["git"]["commit"]
    out = (args.out or Path((PROOF_ROOT + '/run_battle_bench')) / sha).resolve()
    stages.preflight(out)
    out.mkdir(parents=True, exist_ok=True)
    if (out / "battle-bench.json").exists():
        raise ValueError("output already contains a run; choose --out to preserve the baseline")
    # Retain the declared overlap A/B gate as well as the host lease controls.
    for key in list(os.environ):
        if key.startswith("MC2_") and not key.startswith("MC2_HOST_LEASE") and key not in ("MC2_SIM_OVERLAP", "MC2_SIM_OVERLAP_AUDIT", "MC2_VULKAN_VALIDATION", "MC2_VFX_TUBE_VS", "MC2_MECH_VERTEX_PULL"):
            del os.environ[key]
    report = {"schema": "battle-bench/1", "sha": sha, "identity": identity, "scenario": scenario, "build_config": "RelWithDebInfo",
              "scenario_sha256": sha_file(SCENARIO), "content": None, "profile": "stock/default-on native Vulkan",
              "render_options": render_options_pin.record(args.exe.parent, {})["values"], "duration_s": args.duration,
              "acceptance": args.acceptance,
              "load_policy": "first-process (cold) and repeat-process (warm); OS cache not evicted", "runs": []}
    held_s = [0.0]
    def measured(run):
        """Exclusive host lease for one launch only; hashing, summaries and waits between launches use no slot."""
        def checked():
            if sha_file(args.exe) != identity["exe"]["sha256"]:
                raise ValueError("install binary changed while waiting; redeploy the recorded build")
            t0 = time.monotonic()
            try:
                return run()
            finally:
                held_s[0] += time.monotonic() - t0
        return with_card_and_install("integrated battle benchmark", args.exe.parent, checked, exclusive=args.acceptance)
    images = []
    for i in range(1, args.runs + 1):
        run = {"index": i, "perf": {}, "captures": []}
        for phase in ("day", "night"):
            # "4096" is the native acceptance size of the 3 ms GPU target (owner 12-12); it runs only when asked for by name.
            sizes = (("4k", (3840, 2160)), ("1080p", (1920, 1080)), ("4096", (4096, 2160)))
            for name, size in sizes:
                if (args.resolution != "all" and name != args.resolution) or (args.resolution == "all" and name == "4096"):
                    continue
                key = f"{phase}-{name}"
                print(f"[battle-bench] run {i}/{args.runs} {key}", flush=True)
                run["perf"][key] = measured(lambda: perf_run(args.exe.resolve(), out / f"run{i}" / key, scenario, phase, size, args.duration, sha))
            paths = measured(lambda: capture_run(args.exe.resolve(), out / f"run{i}" / f"capture-{phase}", scenario, phase, sha))
            run["captures"] += paths
            if i == args.runs:
                images += paths
        report["runs"].append(run)
        write_report(report, out)
    report["variance"] = {scene: {metric: (lambda v: (max(v)-min(v))/statistics.mean(v)*100)(
        [r["perf"][scene][metric]["p95_ms"] for r in report["runs"]]) for metric in ("gpu_frame", "cpu_frame", "sim_tick")}
        for scene in report["runs"][0]["perf"]}
    violations = []
    for scene in report["runs"][0]["perf"]:
        four_k = scene.endswith(GPU_BUDGET_SCENES)
        budgets = [("gpu_frame", 5.0)] if four_k else [("cpu_frame", 1.0)]
        budgets.append(("terrain", 0.5 if four_k else 0.15))
        for metric, budget in budgets:
            values = [(r["perf"][scene]["gpu_passes"]["terrain"]["timing"] if metric == "terrain" else r["perf"][scene][metric]) for r in report["runs"]]
            if any(v is None for v in values):
                continue
            measured = statistics.mean(v["p95_ms"] for v in values)
            if measured > budget:
                violations.append({"scene": scene, "metric": metric, "p95_ms": measured, "budget_ms": budget, "over_ms": measured-budget})
    report["budget_violations"] = sorted(violations, key=lambda v: v["over_ms"], reverse=True)
    print("[battle-bench] hashing runtime content after timing (preserves the first-load cache state)", flush=True)
    report["content"] = content_identity(args.exe.parent)
    montage(images, out / "montage.png")
    write_report(report, out)
    print("\n".join(table(report)))
    print(f"[battle-bench] {'exclusive' if args.acceptance else 'shared-slot (provisional)'} launches took {held_s[0]:.0f} s of {time.monotonic() - started:.0f} s wall")
    print(f"[battle-bench] evidence: {out}")
    if args.baseline_exe:
        return compare_with_baseline(args, out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

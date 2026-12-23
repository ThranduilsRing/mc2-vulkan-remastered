#!/usr/bin/env python3
"""S9 -- in-engine bookmark-capture runner (the missing Baseline-A wrapper).

S9 shipped the engine primitive (GameOS/gameos/gos_visual_capture.cpp) and the
bookmark JSON format (tests/visual/bookmarks/<mission>.json), but NO script to
actually launch mc2.exe, drive the deterministic sweep, collect the per-bookmark
PNGs, and verify byte-stability. This is that runner -- the thing you point at a
release candidate to produce Baseline-A golden-frame candidates.

Unlike scripts/capture_baseline.py (an OS-level pyautogui screenshot of the
desktop), this uses the engine's glReadPixels FBO readback: it does NOT grab the
screen, runs minimized, and is byte-stable across runs WHEN the deterministic
clock is engaged (MC2_SMOKE_FIXED_TIMESTEP=1 -- the engine stamps each sidecar's
`deterministic` flag honestly, so a non-deterministic capture is never
mislabeled golden).

Engine contract (gos_visual_capture.cpp):
  MC2_SMOKE_MODE=1               required (mission/seed determinism only defined here)
  MC2_SMOKE_SEED=0xC0FFEE        fixed RNG seed
  MC2_SMOKE_FIXED_TIMESTEP=1     fixed-step clock -> cross-run byte-stability
  MC2_DETERMINISTIC_RNG=1        per-mission simulation RNG seed (with the fixed clock)
  MC2_VISUAL_BOOKMARK_CAPTURE    path to the bookmark JSON (arms the sweep)
  MC2_VISUAL_CAPTURE_DIR         output dir for <mission>_<bookmark>.{png,json}
  MC2_VISUAL_CAPTURE_FRAME       deterministic trigger frame (default 120)
  MC2_VISUAL_SETTLE              settle frames per bookmark (default 30)
Engine emits, per bookmark: <dir>/<mission>_<safeName>.{png,json}
(safeName flattens / \\ : . -> _).

This runner additionally writes a unified-manifest sidecar
(<mission>_capture_manifest.json) carrying the S12 identity block + per-bookmark
sha256, so a capture set is self-describing and joinable with every other MC2
artifact on the same identity fields (scripts/manifest_schema.py).

Usage:
  py -3 scripts/run_visual_capture.py --mission mc2_01 \
      --exe "A:/Games/mc2-opengl/mc2-win64-v0.4/mc2.exe"
  py -3 scripts/run_visual_capture.py --mission mc2_01 --verify   # 2x, byte-diff
"""
from __future__ import annotations

import argparse
import atexit
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

# CAPTURE-ENV-PIN-1: shipped-by-default MC2_* pinning + sidecar recording.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import asset_parity  # noqa: E402  (ASSET-PARITY-1: a capture refuses an install whose assets drifted from v0.4)
import mc2_env_pin as env_pin  # noqa: E402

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


# WATER-VISUAL-GATE-1 concurrent-safety:
#   _SKIP_KILL  — when True, do NOT taskkill foreign mc2.exe (set by --no-kill).
#   _ORIG_CURSOR — saved desktop cursor pos, restored at exit so the harness
#                  never leaves the mouse permanently warped.
_SKIP_KILL = False
_ORIG_CURSOR = None
# CURSOR-STEAL-HARNESS-GUARD-1: last park outcome, so the per-poll park logs
# once per state change instead of spamming a line every iteration.
_PARK_OUTCOME_SEEN = None
# HARNESS-ISOLATION-1: own-only-your-children. Every child mc2.exe we launch is
# tracked here; we reap ONLY our own (terminate/kill) at run-start and atexit, and
# NEVER taskkill a foreign/other-session mc2.exe. With MC2_SMOKE_SEED set (always),
# the launcher-bootstrap skip-guard (gameosmain.cpp) fires, so each child is a single
# mc2.exe with no grandchildren — a tracked-PID reap is sufficient (no Job Object).
_ACTIVE: "list[subprocess.Popen]" = []


def _reap_active() -> None:
    """Terminate any still-alive child mc2.exe WE launched. Foreign instances are
    never in _ACTIVE, so they are untouched."""
    for proc in _ACTIVE:
        try:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    try:
                        proc.wait(timeout=5)
                    except Exception:
                        pass
        except Exception as e:
            print(f"[viscap] WARN reap child: {e}", file=sys.stderr)
    _ACTIVE.clear()

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import manifest_schema as ms  # noqa: E402
sys.path.insert(0, str(ROOT / "tools" / "visual_verify"))
from ab import payload_identity, stamp_identity  # noqa: E402
# BACKGROUND-SMOKE-1: no agent capture may take focus / fullscreen / the cursor.
from smoke_lib import nofocus  # noqa: E402
from smoke_lib import capture_backend, crash_delta, render_options_pin, render_resolution  # noqa: E402
from smoke_lib import exe_guard  # noqa: E402
from smoke_lib.firewall_dialog import Guard as FirewallGuard

DEFAULT_EXE = Path(r"A:/Games/mc2-opengl/mc2-win64-v0.4/mc2.exe")
BOOKMARK_DIR = (Path(os.environ["MC2_VISUAL_BOOKMARK_DIR"])
                if os.environ.get("MC2_VISUAL_BOOKMARK_DIR")
                else ROOT / "tests" / "visual" / "bookmarks")
DEFAULT_OUT = ROOT / "tests" / "visual" / "captures"
# Candidate golden sets land beside the blessed ones; the legacy
# tests/visual/golden-sets.json registry (and scripts/run_visual.py) are retired.
GOLDENS_DIR = ROOT / "tests" / "visual" / "goldens"


def resolve_bookmarks(spec, mission, exe):
    """(path or None, directories searched). `spec` is --bookmarks: an existing path, or a bare name (with or without .json,
    any case) looked up in the bookmark dir and in the exe's install saved_bookmarks/ (the in-game save location, where
    ab.py/capture.py bookmarks live). Without `spec` the mission name is looked up the same way. A name that is only listed
    under the install used to be refused with 'bookmarks missing' because only tests/visual/bookmarks was searched."""
    name = spec or mission
    p = Path(name)
    if spec and p.is_file():
        return p, []
    dirs = [BOOKMARK_DIR, Path(exe).parent / "saved_bookmarks"]
    stem = p.name[:-5] if p.name.lower().endswith(".json") else p.name
    for d in dirs:
        if d.is_dir():  # the on-disk spelling wins (the filesystem may be case-insensitive)
            for c in sorted(d.glob("*.json")):
                if c.stem.lower() == stem.lower():
                    return c, dirs
    return None, dirs


def _safe_name(name: str) -> str:
    out = []
    for c in name:
        out.append("_" if c in "/\\:." else c)
    return "".join(out)


def _load_bookmarks(path: Path) -> tuple[str, list[dict]]:
    doc = json.loads(path.read_text(encoding="utf-8"))
    return doc.get("mission", ""), doc.get("bookmarks", [])


def is_editor_launcher(exe: Path) -> bool:
    """True for the shipped "Mission Editor.exe" (tools/editor_launcher), which starts `mc2.exe --editor` itself; False for the
    legacy standalone editor binary, which has its own capture flags (run_editor_capture.py)."""
    try:
        return b"MC2EDITORLAUNCHER1" in Path(exe).read_bytes()
    except OSError:
        return False


def _kill_existing_mc2() -> None:
    # HARNESS-ISOLATION-1: the harness is now ALWAYS concurrent-safe. It never
    # taskkills foreign/other-session mc2.exe; instead it reaps ONLY its own tracked
    # children (_reap_active). The legacy blanket `taskkill /F /IM mc2.exe` is GONE.
    # `--no-kill` is retained as a deprecated no-op for callers (e.g. the gate) that
    # still pass it; both paths now behave identically (own-only reap).
    _reap_active()
    if _SKIP_KILL:
        print("[viscap] --no-kill (now default): own-children-only reap, "
              "foreign mc2.exe untouched", file=sys.stderr)


def _save_cursor() -> None:
    """No-op: the harness no longer moves the pointer, so there is nothing to put back."""


def _restore_cursor() -> None:
    """No-op (see _save_cursor)."""


def park_cursor_center() -> None:
    """No-op. The capture child runs MC2_SMOKE_MODE=1, in which the engine ignores the real pointer (no edge scroll, no grab); the harness
    never moves a person's pointer. Kept as a name because the poll loop calls it."""


def _disk_guard_advisory(path, need_gb: float, label: str) -> None:
    """DISK-GUARD-1 advisory probe. Prints the verdict; never blocks a capture.

    Capture output is the tree's biggest untracked-byte producer, so this is the
    natural place to surface a tightening drive. It stays advisory because
    aborting an investigation on a threshold is its own failure mode; the sites
    that abort are build_release.sh and deploy_payload.py.
    """
    guard = Path(__file__).resolve().parent / "check-disk-space.py"
    if not guard.is_file():
        return
    try:
        # background-launch: allow disk-guard advisory prints its verdict to the caller's console; inherits it (no new window when the parent has one)
        subprocess.run([sys.executable, str(guard), "--path", str(path),
                        "--need-gb", str(need_gb), "--label", label],
                       timeout=60, **_cc_kw())
    except Exception as e:  # noqa: BLE001 -- advisory only
        print(f"[visual_capture] disk guard skipped ({e})", file=sys.stderr)


def _engine_capture_done(log_path: Path, n_expected: int) -> bool:
    """True if the engine log shows >= n_expected '[VISUAL_CAPTURE ...] wrote'
    lines, or shows no 'wrote' protocol at all (older RC / VK readback path),
    in which case file stability alone decides."""
    try:
        txt = log_path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return True
    wrote = txt.count("] wrote ")
    if wrote == 0:
        return "[VISUAL_CAPTURE" not in txt or "readback requested" in txt
    return wrote >= n_expected


def _mission_started(log_path: Path) -> bool:
    """True once the engine has presented its first mission frame (the in-mission clock starts there)."""
    try:
        return "event=first_frame_presented" in log_path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return False


_FATAL_LINE = re.compile(r"^(?:\[crash\] (?:code=|\w+ violation)|(?:\[[a-z0-9_ ]+\] )?fatal[: ]|fatal error:)", re.M)


def _load_failed(log_path: Path) -> bool:
    """True when the engine log reports a fatal error before the first presented frame (do not wait out the load cap)."""
    try:
        txt = log_path.read_text(encoding="utf-8", errors="replace").lower()
    except OSError:
        return False
    # Anchored at line start: the engine's own fatal lines ("[CRASH] code=", "[CRASH] ... violation", "[TAG] FATAL:"), not any line that mentions the words.
    return _FATAL_LINE.search(txt) is not None


def guard_exe(exe: Path) -> bool:
    """Vet `exe` before any launch; print the identity line and the refusal.

    A capture against an exe that cannot stay off the desktop (no
    MC2_WINDOW_OFFSCREEN, or built before the cursor-grab fix) puts a window on
    the user's screen, so it is refused unless MC2_OWNER_VISIBLE_OK=1.
    """
    verdict = exe_guard.check_exe(exe, purpose="capture")
    print(verdict.banner().replace("[SMOKE]", "[CAPTURE]"), file=sys.stderr, flush=True)
    if not verdict.ok:
        print(verdict.refusal(), file=sys.stderr, flush=True)
    return verdict.ok


def build_capture_env(bookmarks_path: Path, out_dir: Path, trigger_frame: int, settle: int, deterministic_clock: bool,
                      declared_env: "dict | None", freeze_movers_at: "int | None" = None) -> "tuple[dict, dict]":
    """The environment a capture launches the engine under, and its record: the harness's own settings, the pinned drawable size, the declared
    variables, nothing else from the shell. Split out of run_one so the pinned size is testable without an engine."""
    # CAPTURE-ENV-PIN-1: do NOT inherit the ambient MC2_* environment.
    # os.environ.copy() would silently ride every stray gate in
    # the operator's shell into the captured frame -- unrecorded. See
    # scripts/mc2_env_pin.py for the incident that motivated this.
    harness_sets = {
        "MC2_SMOKE_MODE": "1",
        # MC2_LOG master gate: keep stdout live (engine default redirects it -> NUL
        # so normal play never hitches on the unbuffered printf flush). Capture
        # detection reads [VISUAL_CAPTURE] from stderr, but this keeps capture-run
        # behavior identical to pre-gate. See gameosmain.cpp after setvbuf.
        "MC2_LOG": "1",
        "MC2_SMOKE_SEED": "0xC0FFEE",
        "MC2_HEARTBEAT": "1",
        "MC2_VISUAL_BOOKMARK_CAPTURE": str(bookmarks_path),
        "MC2_VISUAL_CAPTURE_DIR": str(out_dir),
        "MC2_VISUAL_CAPTURE_FRAME": str(trigger_frame),
        "MC2_VISUAL_SETTLE": str(settle),
    }
    if freeze_movers_at is not None:
        # Movers, mech gait and tree sway advance on render frame length unless frozen, so full frames differ run to run (rebless-rca-1213
        # symptom 5). The engine reads `freeze_movers on <mission frame>` from the command file (consumed once, so written per launch).
        channel = Path(out_dir) / "freeze_movers.commands.txt"
        channel.parent.mkdir(parents=True, exist_ok=True)
        channel.write_text(f"freeze_movers on {int(freeze_movers_at)}\n", encoding="utf-8")
        harness_sets["MC2_TEST_SPAWN"] = "1"
        harness_sets["MC2_UI_COMMAND_FILE"] = str(channel.resolve())
    if deterministic_clock:
        harness_sets["MC2_SMOKE_FIXED_TIMESTEP"] = "1"
        # The simulation stream is wall-clock seeded in play; the night turret searchlights pick their sweep targets from it, so without the
        # per-mission seed two launches light a night pose differently (mc2_10 nightlow a: 13.3 mean |RGB| run to run, 0.000 with it).
        harness_sets["MC2_DETERMINISTIC_RNG"] = "1"

    # BACKGROUND-SMOKE-1: an agent capture must never take the display
    # fullscreen or grab the pointer. These are HARNESS_CONTROL vars in
    # mc2_env_pin, so they survive the scrub and are recorded under
    # `harness_control` in the sidecar.
    #
    # The drawable size is pinned (smoke_lib/render_resolution.py carries the
    # reason): a capture is graded at one resolution on every install instead of
    # at whatever options.cfg ResolutionX/Y says. A caller that declares
    # MC2_WIDTH/MC2_HEIGHT (--env-declare) takes the size it asked for.
    try:
        render_resolution.pin_unless_declared(harness_sets, declared_env)
    except render_resolution.HalfDeclaredSize as e:
        raise SystemExit(f"[viscap] {e}")
    for _k, _v in nofocus.NOFOCUS_ENV.items():
        harness_sets.setdefault(_k, _v)

    # NOFOCUS-FINISH-1: deliver MC2_WINDOW_OFFSCREEN too. This is the busiest
    # capture path in the project and it was the one still exposed: it builds
    # its child env through env_pin.build_pinned_env() rather than
    # nofocus.apply_env(), env_pin is deny-by-default, and MC2_WINDOW_OFFSCREEN
    # was not in its HARNESS_CONTROL passthrough -- so the engine-side fix
    # arrived inert and the only thing left was the 250ms park poller, which
    # cannot fire before the window exists. This is the fix for the
    # flash, not the backstop for it.
    #
    # Free of pixel consequences: the GL drawable keeps its full size, and this
    # runner reads pixels via the engine's glReadPixels FBO readback, not the
    # desktop composite -- same reason park_window_offscreen(force=True) below
    # is safe here and is not safe in the pyautogui harnesses.
    #
    # OWNER RULE (background-only): --show-window no longer opts out. It used to
    # mean "put the window on the desktop", which is exactly the focus/cursor
    # theft the owner banned. It now only means "not MINIMIZED" (SW_SHOWNOACTIVATE
    # instead of SW_SHOWMINNOACTIVE, so SDL does not throttle the loop); the
    # window is still parked offscreen and still non-activating.
    for _k, _v in nofocus.OFFSCREEN_ENV.items():
        harness_sets.setdefault(_k, _v)

    env, env_record = env_pin.build_pinned_env(harness_sets, declared_env)
    warn = env_pin.format_warning(env_record)
    if warn:
        print(warn, file=sys.stderr)
    return env, env_record


DEFAULT_DURATION_S = 15
MIN_CAPTURE_FPS = 5


def merge_bookmarks(bookmarks, mission, out):
    """Combine saved camera files for one mission without colliding shot names."""
    matching = [Path(b) for b in bookmarks if _load_bookmarks(b)[0] == mission]
    if len(matching) <= 1:
        return matching
    marks = []
    names = set()
    for b in matching:
        for mark in _load_bookmarks(b)[1]:
            name = f"{b.stem}__{mark['name']}"
            if _safe_name(name) in names:
                raise ValueError(f"duplicate batch shot filename: {name}")
            names.add(_safe_name(name))
            marks.append({**mark, "name": name})
    target = Path(out) / f"{mission}_bookmarks.json"
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(json.dumps({"mission": mission, "bookmarks": marks}), encoding="utf-8")
    return [target]


def batch_capture(bookmarks, out_dir, **kwargs):
    """One engine per mission, returning the usual result for each saved camera file."""
    groups = {}
    for b in bookmarks:
        mission, marks = _load_bookmarks(b)
        if not mission or not marks:
            raise ValueError(f"empty mission or poses: {b}")
        groups.setdefault(mission, []).append(Path(b))
    results = {}
    Path(out_dir).mkdir(parents=True, exist_ok=True)
    started = time.monotonic()
    launches = 0
    from smoke_lib import host_lease
    for mission, files in groups.items():
        mission_started = time.monotonic()
        merged = merge_bookmarks(files, mission, out_dir)[0]
        group_out = Path(out_dir) / (files[0].stem if len(files) == 1 else f"{mission}_batch")
        try:
            launches += 1
            result = run_one(mission=mission, bookmarks_path=merged, out_dir=group_out, **kwargs)
        finally:
            _reap_active()
            host_lease.release()
        result["seconds"] = round(time.monotonic() - mission_started, 3)
        for b in files:
            if len(files) == 1:
                results[b] = result
                continue
            dest = Path(out_dir) / b.stem
            dest.mkdir(parents=True, exist_ok=True)
            shots = []
            for mark in _load_bookmarks(b)[1]:
                prefixed = f"{b.stem}__{mark['name']}"
                shot = next(s for s in result["bookmarks"] if s["name"] == prefixed)
                png = dest / f"{mission}_{_safe_name(mark['name'])}.png"
                for ext in (".png", ".json"):
                    src = Path(shot["png"]).with_suffix(ext)
                    if src.is_file():
                        shutil.move(src, png.with_suffix(ext))
                side = png.with_suffix(".json")
                if side.is_file():
                    metadata = json.loads(side.read_text(encoding="utf-8"))
                    metadata.update(batch_label=prefixed, label=mark["name"])
                    side.write_text(json.dumps(metadata, indent=2), encoding="utf-8")
                shots.append({**shot, "name": mark["name"], "png": str(png)})
            results[b] = {**result, "bookmarks_path": str(b), "out_dir": str(dest),
                          "bookmarks": shots, "all_present": all(s["present"] for s in shots)}
    receipt = {"launch_count": launches, "mission_count": len(groups),
               "wall_seconds": round(time.monotonic() - started, 3)}
    (Path(out_dir) / "capture_batch.json").write_text(json.dumps(receipt, indent=2), encoding="utf-8")
    return results


def load_capture_plan(path, out):
    """Validate a JSON mission list and materialize existing engine bookmark inputs."""
    plan = json.loads(Path(path).read_text(encoding="utf-8"))
    if not isinstance(plan, list) or not plan:
        raise ValueError("capture plan must be a nonempty list")
    files = []
    seen = set()
    for row in plan:
        mission = row.get("mission") if isinstance(row, dict) else None
        if not isinstance(mission, str) or not re.fullmatch(r"[A-Za-z0-9_-]+", mission) or mission in seen:
            raise ValueError("capture plan needs unique mission stems")
        seen.add(mission)
        poses = row.get("poses")
        if not isinstance(poses, list) or not poses:
            raise ValueError(f"{mission}: poses must be a nonempty list")
        if row.get("tod") or row.get("perf_samples"):
            raise ValueError("bookmark engine cannot switch TOD or sample perf per shot; use authored mission lighting")
        names = set()
        for pose in poses:
            if not isinstance(pose, dict) or not isinstance(pose.get("name"), str) or not pose["name"]:
                raise ValueError(f"{mission}: each pose needs a name")
            name = _safe_name(pose["name"])
            if name in names:
                raise ValueError(f"{mission}: duplicate shot filename {name}")
            names.add(name)
            if len(pose.get("pos", [])) != 3:
                raise ValueError(f"{mission}: pose needs three position coordinates")
        frames = row.get("frames", 120)
        if type(frames) is not int or frames < 1:
            raise ValueError(f"{mission}: frames must be a positive integer")
        target = Path(out) / f"{mission}.json"
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(json.dumps({"mission": mission, "bookmarks": poses}), encoding="utf-8")
        files.append((target, frames))
    return files


def smoke_capture(bookmarks, mission, out, verify=False, exe=None):
    """Share a stock smoke boot with matching deterministic bookmark captures."""
    env = {}
    matching = merge_bookmarks(bookmarks, mission, out)
    for bookmark in matching:
        _, marks = _load_bookmarks(bookmark)
        pose_dir = out.resolve() / bookmark.stem
        if not verify:
            pose_dir.mkdir(parents=True, exist_ok=False)
            options = os.environ.get("MC2_OPTIONS_OVERRIDE", "")
            if "RemasteredBuildings=TRUE" not in options.split(","):
                options = f"{options},RemasteredBuildings=TRUE" if options else "RemasteredBuildings=TRUE"
            values, _ = build_capture_env(bookmark.resolve(), pose_dir, 431, 30, True,
                                         {"MC2_OPTIONS_OVERRIDE": options, "MC2_VISUAL_CAPTURE_CLEAN": "1"})
            env.update({k: v for k, v in values.items() if k.startswith("MC2_")})
        else:
            if len(marks) < 2:
                raise RuntimeError("capture requires at least two bookmark poses")
            for mark in marks:
                png = pose_dir / f"{mission}_{_safe_name(mark['name'])}.png"
                side = png.with_suffix(".json")
                if not png.is_file() or not side.is_file():
                    raise RuntimeError(f"tier1 capture missing PNG/sidecar: {png}")
                metadata = json.loads(side.read_text(encoding="utf-8"))
                if (not metadata.get("deterministic") or metadata.get("backend") != "vulkan"
                        or metadata.get("render_options", {}).get("RemasteredBuildings") is not True):
                    raise RuntimeError(f"invalid tier1 capture: {side}")
            if exe:
                # Keep the ordinary capture-sweep artifact contract, including
                # executable identity for a later --before-dir reuse.
                path = out / "capture_run.json"
                manifest = json.loads(path.read_text(encoding="utf-8")) if path.exists() else {
                    "kind": "visual-verify-capture", "schema_v": 2, "poses": [],
                    "frame": 431, "settle": 30, "deterministic_clock": True,
                    "n_requested": len(bookmarks), "install": str(Path(exe).resolve().parent),
                    "render_options": metadata["render_options"],
                    "backend": {"requested": "vulkan", "drew": ["vulkan"]},
                }
                if manifest.get("identity") and manifest["identity"]["exe"]["sha256"] != ms.file_sha256(exe):
                    raise RuntimeError("shared capture executable changed")
                primary = next((m for m in marks if not m["name"].endswith("_dup")), marks[0])
                png = pose_dir / f"{mission}_{_safe_name(primary['name'])}.png"
                manifest["poses"] = [p for p in manifest["poses"] if p["bookmark"] != bookmark.stem]
                manifest["poses"].append({"bookmark": bookmark.stem, "mission": mission,
                    "primary_png": str(png), "primary_sha256": ms.file_sha256(png),
                    "all_present": True, "engine_deterministic": True})
                manifest["n_captured"] = len(manifest["poses"])
                ms.attach(manifest, ms.identity_block(generator="tier1_shared_capture", exe_path=exe,
                                                      repo_root=str(ROOT), deploy_target=str(Path(exe).resolve().parent)))
                path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
                stamp_identity(out, payload_identity(Path(exe).resolve().parent))
    return env


def min_capture_fps() -> float:
    """The frame rate the capture budget assumes at worst. The box renders 1080p captures at about 9 fps under load (4K and a busy
    host go lower); the old 15 fps guess ended the engine at frame ~352 of a 431-frame trigger and every pose came back "no sidecar".
    MC2_CAPTURE_MIN_FPS overrides it (lower = longer timeout; the run still ends as soon as the captures land)."""
    try:
        value = float(os.environ.get("MC2_CAPTURE_MIN_FPS", ""))
    except ValueError:
        value = 0.0
    return value if value > 0 else float(MIN_CAPTURE_FPS)


def default_duration(n_bookmarks: int, trigger_frame: int, settle: int, min_fps: "float | None" = None) -> int:
    """The engine's --duration: wall seconds for trigger_frame + settle * n_bookmarks frames at min_fps, plus 5 s, never under
    DEFAULT_DURATION_S. The run ends as soon as the PNGs and sidecars are complete, so this is only a timeout: a generous floor
    costs nothing when the capture lands, a short one loses the whole sweep."""
    fps = min_fps if min_fps and min_fps > 0 else min_capture_fps()
    return max(DEFAULT_DURATION_S, 5 + int(-(-(trigger_frame + settle * n_bookmarks) // fps)))


def engine_progress(log_text: str) -> "tuple[int | None, float | None]":
    """(frames presented, wall seconds run) from the engine's smoke summary line; (None, None) when it never wrote one."""
    found = None
    for found in re.finditer(r"event=summary .*?duration_actual_ms=([0-9.]+) frames=(\d+)", log_text):
        pass
    return (int(found.group(2)), float(found.group(1)) / 1000.0) if found else (None, None)


_SIM_STALL_RE = re.compile(r"sim stalled at tick (-?\d+) \(< trigger (-?\d+)\)")


def sim_stall_reasons(log_text: str) -> "list[str]":
    """CAPTURE-FREEZE-AT-TRIGGER: the engine's stall fallback captured before the sim reached the trigger tick, so the poses sit at
    whatever tick the sim stopped on (it varies with load length run to run). That capture is not evidence; one line per stall."""
    return [f"the sim stalled at tick {m.group(1)} before the sweep trigger {m.group(2)}; the poses were captured at that arbitrary "
            f"tick, NOT deterministic (a freeze or pause that stops the sim clock before the trigger)"
            for m in _SIM_STALL_RE.finditer(log_text or "")]


def incomplete_reasons(log_text: str, missing: "list[str]", trigger_frame: int, settle: int, n_marks: int,
                       duration: int, crash) -> "list[str]":
    """Why poses have neither PNG nor sidecar, from the engine log: the real reason instead of a backend complaint about files that were
    never written. Empty when nothing is missing or the crash already explains it."""
    if not missing or crash:
        return []
    need = trigger_frame + settle * n_marks
    names = ", ".join(missing)
    frames, seconds = engine_progress(log_text)
    if frames is None:
        return [f"{names}: no PNG and no sidecar, and the engine log has no end-of-run summary (hung, or killed at the {duration}s "
                f"budget, or never reached the mission); the capture needs frame {need}"]
    fps = f"{frames / seconds:.1f}" if seconds else "?"
    if frames < need:
        return [f"{names}: the engine ended at frame {frames} after {seconds:.0f}s (~{fps} fps, --duration {duration}s) before the "
                f"capture finished at frame {need} (trigger {trigger_frame} + settle {settle} x {n_marks} poses); raise --duration or "
                f"set MC2_CAPTURE_MIN_FPS below {fps}"]
    return [f"{names}: the engine ran {frames} frames (the capture needs {need}) but wrote no PNG/sidecar for these poses; "
            f"the capture never fired for them"]


def run_one(exe: Path, mission: str, bookmarks_path: Path, out_dir: Path,
            trigger_frame: int, settle: int, duration: int | None,
            deterministic_clock: bool, show_window: bool = False,
            declared_env: dict | None = None, classic_assets: bool = False, freeze_movers_at: int | None = None, last_game: bool = False) -> dict:
    """Launch one capture sweep; return a result dict (never raises on engine
    failure -- records it instead). `last_game`: the caller starts no other one, so the card is given back before the pictures are read."""
    install_identity = payload_identity(exe.parent)
    if not guard_exe(exe):
        raise RuntimeError(f"exe guard refused {exe}")
    # The engine runs with cwd = the deploy dir and resolves
    # MC2_VISUAL_CAPTURE_DIR relative to THAT, so a relative out_dir would write
    # under the deploy (and fopen-fail if absent). Always pass an absolute path.
    out_dir = Path(out_dir).resolve()
    bookmarks_path = Path(bookmarks_path).resolve()

    # DISK-GUARD-1 (2026-07-29 ENOSPC incident): probe BEFORE mkdir / engine
    # launch. Capture sweeps are the single largest untracked-byte producer in
    # the tree (34.7 GB of PNG/TGA/.rdc accumulated under .claude/ across two
    # lanes and filled the drive). Advisory: warns, never blocks a capture.
    _disk_guard_advisory(out_dir, need_gb=2, label="visual capture sweep")

    out_dir.mkdir(parents=True, exist_ok=True)
    file_mission, marks = _load_bookmarks(bookmarks_path)
    mission_token = file_mission or mission
    minimum_duration = default_duration(len(marks), trigger_frame, settle)
    if duration is None:
        duration = minimum_duration
    elif duration < minimum_duration:
        raise ValueError(f"capture duration {duration}s is too short for trigger frame {trigger_frame} "
                         f"and {len(marks)} bookmarks (settle={settle}); use --duration "
                         f"{minimum_duration} or omit --duration (budget assumes at least {min_capture_fps():g} fps)")
    # HARNESS-ISOLATION-1 / bug-2 guard: the engine bookmark iterator
    # (gos_visual_capture.cpp) silently fails to fire the capture for a SINGLE-pose
    # bookmark (engine_capture_fired=True but present=False). A >=2-pose bookmark
    # fires fine. Until the engine ticket (HARNESS-SINGLEPOSE-2) lands, WARN loudly.
    if len(marks) < 2:
        print(f"[viscap] WARN single-pose bookmark ({len(marks)} pose) — engine "
              f"capture iterator may silently NOT fire; add a 2nd pose. "
              f"({bookmarks_path})", file=sys.stderr)
    expected_pngs = {
        m["name"]: out_dir / f"{mission_token}_{_safe_name(m['name'])}.png"
        for m in marks
    }
    # Clear any stale PNGs for these bookmarks so presence-polling is honest.
    for p in expected_pngs.values():
        for ext in (".png", ".json"):
            f = p.with_suffix(ext)
            if f.exists():
                f.unlink()

    env, env_record = build_capture_env(bookmarks_path, out_dir, trigger_frame, settle, deterministic_clock, declared_env,
                                         freeze_movers_at)

    _kill_existing_mc2()
    park_cursor_center()   # before launch: no edge-scroll from a stray cursor
    log_path = out_dir / f"{mission_token}_capture.log"
    log_fp = open(log_path, "w", encoding="utf-8", errors="replace")
    if ms.shader_dirty(exe):
        log_fp.write("[DEPLOY_FINGERPRINT] shader-dirty; binary stamp covers exe only\n")
        log_fp.flush()
    # The render options are an input of the capture like the drawable size: the install's options.cfg plus MC2_OPTIONS_OVERRIDE.
    options_rec = render_options_pin.record(exe.parent, env)
    if classic_assets:
        options_rec["values"]["RemasteredBuildings"] = False
    for rj in options_rec["rejected"]:
        print(f"[viscap] WARN render option rejected by the engine's grammar: {rj}", file=sys.stderr)
    proc_args = [str(exe), "--profile", "stock", "--mission", mission_token,
                 "--duration", str(duration)]
    if globals().get("_EDITOR_MODE", False) and not is_editor_launcher(exe):   # the launcher adds --editor itself
        proc_args.append("--editor")
    if classic_assets:
        proc_args.append("--classic-assets")
    print(f"[viscap] mission={mission_token} bookmarks={len(marks)} "
          f"trigger={trigger_frame} settle={settle} dur={duration}s "
          f"fixed_clock={deterministic_clock}")
    # OWNER RULE: the engine is launched through nofocus.spawn ONLY. spawn()
    # supplies the non-activating STARTUPINFO (SW_SHOWNOACTIVATE for
    # --show-window, else SW_SHOWMINNOACTIVE), re-applies the windowing env on
    # top of the pinned `env` (setdefault: pinned values win), and starts the
    # offscreen-park backstop for exes that predate MC2_WINDOW_OFFSCREEN. That is
    # safe HERE (unlike the pyautogui/mss harnesses) because this runner reads
    # pixels via the engine's glReadPixels FBO readback -- the window
    # contributes nothing to the capture and the drawable keeps its full size.
    # small_window=False: the pinned size above must not be replaced by the 640x480 smoke default.
    try:
        proc = nofocus.spawn(proc_args, stdout=log_fp, stderr=subprocess.STDOUT,
                             cwd=str(exe.parent), env=env,
                             show_window=show_window, small_window=False)
        _ACTIVE.append(proc)  # HARNESS-ISOLATION-1: track for own-only reap
        firewall = FirewallGuard(exe)
        # The budget starts once the engine is running: spawn() blocks on the host-wide game lease, and a wait
        # behind another lane's smoke must not eat the poses' time (it did, twice).
        t0 = time.time()

        # Poll for all expected PNGs, or process exit, or timeout. Re-park the
        # cursor every iteration so it stays pinned center through the ENTIRE sweep
        # window (trigger frame + per-bookmark settle) -- a single pre-launch park
        # is not enough if the cursor moves during the run.
        # The in-mission budget starts at the first presented frame, not at spawn: a slow or contended load (31 s measured at 4K, 74 s on a
        # busy host) used to eat the whole budget and kill the engine before any bookmark was requested, which then read as
        # "no sidecar or no backend/readback_source".
        # The cap is a hang detector, not a perf budget: a cold content-cook cache (fresh seed install, the gate's base arm) under the
        # gate's parallel stages measured 259 s for mc2_01 and passed 300 s on mc2_10 (window 1124b), killing a healthy load.
        load_cap = 600
        ready_t = None
        deadline = t0 + load_cap
        done_early = False
        last_sizes = None
        while time.time() < deadline:
            firewall.poll()
            park_cursor_center()
            if ready_t is None and _mission_started(log_path):
                ready_t = time.time()
                deadline = ready_t + duration + 30
            elif ready_t is None and _load_failed(log_path):
                break  # fatal error before the first frame: fail now (the process exit check below already covers a dead engine)
            if all(p.exists() for p in expected_pngs.values()):
                # CAPTURE-EARLY-EXIT-1: finished only when every PNG + sidecar
                # exists, sizes are non-zero and unchanged across two polls, and
                # (when the engine logs "wrote" lines) it has logged one per PNG.
                sizes = []
                for p in expected_pngs.values():
                    try:
                        sizes.append((p.stat().st_size,
                                      p.with_suffix(".json").stat().st_size))
                    except OSError:
                        sizes = None
                        break
                if sizes and all(a > 0 and b > 0 for a, b in sizes):
                    if sizes == last_sizes and _engine_capture_done(
                            log_path, len(expected_pngs)):
                        done_early = True
                        break
                last_sizes = sizes
            else:
                last_sizes = None
            if proc.poll() is not None:
                break
            time.sleep(0.5)

        # Drain the process. After early exit, shut down now (terminate, then kill
        # after 5 s -- same path as _reap_active); otherwise wait out the budget.
        try:
            if done_early and proc.poll() is None:
                proc.terminate()
                proc.wait(timeout=5)
            else:
                remaining = max(1, ((ready_t or t0) + duration + 15) - time.time())
                proc.wait(timeout=remaining)
        except subprocess.TimeoutExpired:
            proc.kill()
            try:
                proc.wait(timeout=10)
            except Exception:
                pass
        firewall.poll(final=True)
        if last_game:
            from smoke_lib import host_lease
            host_lease.game_over(proc)
        print(f"[viscap] capture {'complete, early exit' if done_early else 'ended'}"
              f" after {time.time() - t0:.1f}s (budget {duration}s)")
    finally:
        log_fp.flush()
    log_fp.close()

    # Collect results per bookmark.
    bm_results = []
    sidecars = []
    all_present = True
    any_nondet = False
    for m in marks:
        png = expected_pngs[m["name"]]
        side = png.with_suffix(".json")
        present = png.exists()
        all_present = all_present and present
        sha = ms.file_sha256(png) if present else None
        det = None
        # SIM-IDENTITY-HASH-1: carry the engine's world-state hash out of the
        # sidecar and into the manifest. Without this the block dies here and
        # the refuse-to-grade gate downstream sees nothing -- which it would
        # correctly report as UNGRADED, i.e. a broken pipe would look exactly
        # like a real desync.
        simid = None
        engine_options = None
        sc = None
        if side.exists():
            try:
                sc = json.loads(side.read_text(encoding="utf-8"))
                det = sc.get("deterministic")
                simid = sc.get("sim_identity")
                engine_options = sc.get("render_options")
            except Exception:
                det = None
                simid = None
                sc = None
        sidecars.append((m["name"], sc))
        if det is False:
            any_nondet = True
        bm_results.append({
            "name": m["name"],
            "png": str(png),
            "present": present,
            "sha256": sha,
            "covers": m.get("covers", []),
            "engine_deterministic": det,
            "sim_frame": (sc or {}).get("sim_frame"),
            "sim_identity": simid,
            "render_options": engine_options,
        })

    # Detect whether the engine's capture path even fired (RC may predate S9).
    fired = False
    logtxt = ""
    try:
        logtxt = log_path.read_text(encoding="utf-8", errors="replace")
        fired = "[VISUAL_CAPTURE" in logtxt
    except Exception:
        pass
    # A crashed engine explains every missing PNG and sidecar below: the result names the crash, never "no sidecar" as the headline.
    crash = crash_delta.log_crash(logtxt)
    sim_stalled = sim_stall_reasons(logtxt)
    for line in sim_stalled:
        print(f"[viscap] FAIL sim stalled: {line}", file=sys.stderr)

    # The engine's own report of the options is the record; this module's reading of the install must agree with it (a disagreement means the
    # grammar port or the launch environment is wrong, and the capture cannot be attributed).
    engine_opts = next((b["render_options"] for b in bm_results if b.get("render_options")), None)
    options_disagree = render_options_pin.check_engine(options_rec["values"], engine_opts, render_options_pin.rt_supported_from_log(logtxt))
    for line in options_disagree:
        print(f"[viscap] FAIL render options: harness reading and engine report disagree: {line}", file=sys.stderr)

    # The backend the capture asked for must be the one that drew it: a Vulkan request that fell back to GL is not a Vulkan capture.
    # A crashed process has no sidecar to grade; the crash is the reason.
    want_backend = capture_backend.requested(env)
    # A pose with neither PNG nor sidecar was never captured: say why (the engine ended early), not "no sidecar" as a backend verdict.
    never = [m["name"] for m, (_n, sc) in zip(marks, sidecars) if sc is None and not expected_pngs[m["name"]].exists()]
    incomplete = incomplete_reasons(logtxt, never, trigger_frame, settle, len(marks), duration, crash)
    for line in incomplete:
        print(f"[viscap] FAIL capture incomplete: {line}", file=sys.stderr)
    graded = [(n, sc) for n, sc in sidecars if n not in never] if incomplete else sidecars
    backend_disagree = capture_backend.check(want_backend, () if crash else graded)
    for line in backend_disagree:
        print(f"[viscap] FAIL render backend: {line}", file=sys.stderr)
    if crash:
        print(f"[viscap] FAIL crash: {crash[0]} (bundle {crash[1] or 'not named in the log'})", file=sys.stderr)

    # The GPU the run asked for and the one the engine logged, so A/Bs never mix GPUs.
    try:
        from smoke_lib import vk_profile
        logged_gpus = sorted({p.device for p in vk_profile.parse(log_path.read_text(encoding="utf-8", errors="replace"))})
    except Exception:
        logged_gpus = []
    gpu_rec = {"requested": nofocus.gpu_hint(env), "logged": logged_gpus}

    return {
        "mission": mission_token,
        "install_identity": install_identity,
        "gpu": gpu_rec,
        "backend": {"requested": want_backend,
                    "drew": sorted({d for d in (capture_backend.drew(sc) for _n, sc in sidecars if sc) if d}),
                    "disagree": backend_disagree},
        "render_options": {"values": {**options_rec["values"], **(engine_opts or {})},
                           "from": "engine + install" if engine_opts and options_rec["values"].keys() - engine_opts.keys() else "engine" if engine_opts else "install",
                           "inferred": sorted(options_rec["values"].keys() - (engine_opts or {}).keys()),
                           "rejected": options_rec["rejected"], "disagree": options_disagree},
        "bookmarks_path": str(bookmarks_path),
        "out_dir": str(out_dir),
        "all_present": all_present,
        "incomplete": incomplete,
        "sim_stalled": sim_stalled,
        "engine_capture_fired": fired,
        "any_nondeterministic": any_nondet,
        "show_window": show_window,
        "bookmarks": bm_results,
        "log": str(log_path),
        # (reason, bundle dir) of the crash the engine log announces; None when the process did not crash.
        "crash": crash,
        # CAPTURE-ENV-PIN-1: what the engine actually saw.
        "mc2_env": env_record,
    }


def fail_reasons(result: dict) -> "list[str]":
    """Why a capture result is a FAIL, one line each (empty when it passes): the manifest used to say FAIL and nothing else."""
    reasons = []
    if result.get("crash"):
        reasons.append(f"crash: {result['crash'][0]} (bundle {result['crash'][1] or 'not named in the log'})")   # first: it explains what is missing below
    reasons += [f"capture incomplete: {m}" for m in result.get("incomplete") or []]
    reasons += [f"sim stalled: {m}" for m in result.get("sim_stalled") or []]
    if not result["all_present"]:
        reasons.append("not every bookmark produced a PNG")
    if not result["engine_capture_fired"]:
        reasons.append("the engine capture did not fire")
    reasons += [f"render options: {m}" for m in (result.get("render_options") or {}).get("disagree") or []]
    reasons += [f"render backend: {m}" for m in (result.get("backend") or {}).get("disagree") or []]
    return reasons


def write_manifest(result: dict, exe: Path) -> Path:
    out_dir = Path(result["out_dir"])
    identity = payload_identity(exe.parent)
    if result.get("install_identity", identity) != identity:
        raise ValueError("capture payload changed during capture")
    reasons = fail_reasons(result)
    verdict = "FAIL" if reasons else "PASS"
    ident = ms.identity_block(
        generator="visual_capture",
        exe_path=exe,
        repo_root=str(ROOT),
        deploy_target=str(exe.parent),
        # CAPTURE-ENV-PIN-1: snapshot the env the ENGINE saw (pinned), not the
        # harness's own ambient env, and not a hardcoded 5-name subset.
        env=(result.get("mc2_env") or {}).get("effective") or {},
        env_keys=None,
        extra={
            "bookmarks_path": result["bookmarks_path"],
            "show_window": bool(result.get("show_window", False)),
            "mc2_env": result.get("mc2_env"),
            "render_options": result.get("render_options"),
            "backend": result.get("backend"),
            "gpu": result.get("gpu"),
        },
    )
    rep = ms.report_summary(
        verdict=verdict,
        missions=[result["mission"]],
        artifact_dir=str(out_dir),
        extra={
            "fail_reasons": reasons,
            "engine_capture_fired": result["engine_capture_fired"],
            "all_bookmarks_present": result["all_present"],
            "any_nondeterministic": result["any_nondeterministic"],
            "bookmarks": result["bookmarks"],
        },
    )
    manifest = ms.attach({"kind": "visual-capture"}, ident, rep)
    path = out_dir / f"{result['mission']}_capture_manifest.json"
    path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    run = out_dir / "capture_run.json"
    sidecar = json.loads(run.read_text(encoding="utf-8")) if run.exists() else {}
    sidecar["identity"] = ident
    run.write_text(json.dumps(sidecar, indent=2), encoding="utf-8")
    stamp_identity(out_dir, identity)
    return path


def compare_runs(runs: list[dict]) -> tuple[bool, dict[str, dict]]:
    """Per-bookmark stability across the supplied runs. A bookmark is stable
    iff its sha256 is non-null and identical in EVERY run. Returns
    (all_stable, {name: {stable, shas}})."""
    if not runs:
        return False, {}
    names = [b["name"] for b in runs[0]["bookmarks"]]
    per: dict[str, dict] = {}
    all_stable = True
    for name in names:
        shas = []
        for r in runs:
            match = next((b for b in r["bookmarks"] if b["name"] == name), None)
            shas.append(match["sha256"] if match else None)
        stable = (shas[0] is not None and all(s == shas[0] for s in shas))
        all_stable = all_stable and stable
        per[name] = {"stable": stable, "shas": shas}
    return all_stable, per


def materialize_candidate(set_name: str, last_run: dict, per: dict,
                          exe: Path, n_runs: int, n_warmup: int,
                          allow_partial: bool = False) -> Path:
    """Copy the (stabilized) last run's PNGs+sidecars into the golden set dir
    and write its set.json with status=candidate.

    A set is captured as 'candidate', reviewed by a human walking the gallery,
    then 'blessed' by a COMMIT flipping set.json status. This writes the
    candidate; the human blesses.

    allow_partial: include only bookmarks that were byte-stable across the
    compared runs; record the rest as `excluded_unstable` (a small-but-real
    baseline, per the advisor). When False, the caller has already gated on
    all-stable so every present bookmark is a member.
    """
    import shutil
    set_dir = GOLDENS_DIR / set_name
    set_dir.mkdir(parents=True, exist_ok=True)
    members = []
    excluded = []
    for b in last_run["bookmarks"]:
        if not b["present"]:
            continue
        stable = per.get(b["name"], {}).get("stable")
        if allow_partial and not stable:
            excluded.append({"name": b["name"], "covers": b["covers"],
                             "reason": "byte-unstable across compared runs",
                             "shas": per.get(b["name"], {}).get("shas")})
            continue
        src_png = Path(b["png"])
        dst_png = set_dir / src_png.name
        shutil.copy2(src_png, dst_png)
        src_side = src_png.with_suffix(".json")
        if src_side.exists():
            shutil.copy2(src_side, dst_png.with_suffix(".json"))
        members.append({
            "name": b["name"],
            "png": dst_png.name,
            "sha256": b["sha256"],
            "covers": b["covers"],
            "engine_deterministic": b["engine_deterministic"],
            "stable_across_runs": stable,
        })

    ident = ms.identity_block(
        generator="visual_capture",
        exe_path=exe,
        repo_root=str(ROOT),
        deploy_target=str(exe.parent),
        env=(last_run.get("mc2_env") or {}).get("effective") or {},
        env_keys=None,
        extra={"mc2_env": last_run.get("mc2_env")},
    )
    set_record = {
        "set_id": set_name,
        "status": "candidate",          # human blesses via a set.json commit
        "blessed_commit": None,
        "supersedes": None,
        "mission": last_run["mission"],
        "path": str(set_dir),
        "stabilization": {
            "runs": n_runs,
            "warmup_discarded": n_warmup,
            "rule": f"runs[{n_warmup}:] byte-identical per bookmark",
            "all_stable": (not excluded) and bool(members),
            "partial": bool(excluded),
        },
        "identity": ident,
        # What drew the set and under which options: a blessed set says it was GL or Vulkan and which render options it ran with.
        "backend": {k: v for k, v in (last_run.get("backend") or {}).items() if k != "disagree"},
        "render_options": (last_run.get("render_options") or {}).get("values"),
        "bookmarks": members,
        "excluded_unstable": excluded,
    }
    # Write the per-set record next to the PNGs (the lab's set.json).
    (set_dir / "set.json").write_text(json.dumps(set_record, indent=2) + "\n",
                                      encoding="utf-8")

    return set_dir


def capture_path_timing(args) -> int:
    """The existing Tracy recorder, launched through this off-screen entrypoint.

    Reuse the sweep's bench frame sink and corner pose; do not move the cursor.
    A capture has to contain at least 1800 measured rendered frames.
    """
    sys.path.insert(0, str(ROOT / "tools"))
    sys.path.insert(0, str(ROOT))
    import tracy_capture_compare as tracy
    import run_battle_bench as battle
    from tools.perf.main_busy import table, load_cpu_rows
    import math

    out = Path(args.tracy_output).resolve()
    out.parent.mkdir(parents=True, exist_ok=True)
    channel = out.with_suffix(".commands.txt")
    frames = out.with_suffix(".frames.jsonl")
    parked = env_pin.parse_declarations(args.env_declare).get("MC2_CAMERA_PARK")
    view = "" if parked else battle.view_command(battle.CORNER)
    channel.write_text(f"bench_output {frames}\n{view}\n"
                       + args.tracy_commands.replace(";", "\n") + "\n", encoding="utf-8")
    declared = battle.environment(channel, 1920, 1080)
    declared.update(env_pin.parse_declarations(args.env_declare))
    # This gate uses presence semantics: even "0" enables it. Absence is OFF.
    declared.pop("MC2_SMOKE_FIXED_TIMESTEP", None)
    declared["MC2_WINDOW_OFFSCREEN"] = "1"

    def launch(argv, **kwargs):
        # This approved runner owns the launch; the recorder owns cleanup/lease.
        return nofocus.spawn(argv, **kwargs)

    rc = tracy.capture_trace(Path(args.exe).resolve().parent, "vk", args.mission,
                             args.tracy_seconds, out,
                             extra_env=[f"{k}={v}" for k, v in declared.items()],
                             fixed_timestep=False, fps_cap=0, show_window=True,
                             spawn_game=launch, post_load=True, pose=parked)
    if rc:
        return rc
    tracy.assert_window_was_visible(out, tracy.tracy_exe("tracy-csvexport.exe"), "path timing")
    cpu = load_cpu_rows(frames)
    # Omit exactly the first 60 sink frames for settling; never trim tail hitches.
    cpu = cpu[60:]
    def stats(values):
        if not values:
            raise ValueError("missing timing samples")
        ordered = sorted(values)
        return {"samples": len(values), "mean_ms": sum(values) / len(values),
                "p99_ms": ordered[math.ceil(.99 * len(values)) - 1], "max_ms": ordered[-1]}

    frame_stats = stats([row["ms"] for row in cpu])
    result = {"mission": args.mission, "camera_park": parked, "frames": frame_stats,
              "frames_over_8_33_ms": sum(row["ms"] > 8.33 for row in cpu),
              "frame_table": table(cpu)}
    records = [json.loads(line) for line in frames.read_text(encoding="utf-8").splitlines() if line.strip()]
    # The existing sink emits one sample per simulation tick, even on the worker.
    # Mission.Update also runs on redraw-only frames and cannot stand in for this.
    ticks = [row["ms"] for row in records if row.get("type") == "tick" and row["frame"] >= cpu[0]["frame"]]
    result["tick"] = stats(ticks) if ticks else None
    for label, zone in (("path", "GameLogic.Warrior.Path"), ("wait_worker", "Frame.WaitWorker")):
        samples = tracy.zone_samples(out, zone, tracy.tracy_exe("tracy-csvexport.exe"))
        result[label] = stats([value / 1e6 for value in samples]) if samples else None
    result["path_ms_per_tick"] = (result["path"]["mean_ms"] * result["path"]["samples"] /
                                  result["tick"]["samples"]) if result["path"] and result["tick"] else None
    out.with_suffix(".timing.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(result, indent=2))
    if parked:  # Static renderer measurements require rendered frames, not a pathing scenario.
        return 0 if cpu else 1
    return 0 if len(cpu) >= 1800 and result["tick"] and result["path"] and result["wait_worker"] else 1


# --- TERRAIN-06 whole-map pilot ------------------------------------------------------------------------------------
WM_HFOV = 40.0                 # stock horizontal FOV (Camera::DefaultFov); render_matched.py documents it as horizontal
# The lens the engine really renders with is NOT always 40: Camera::effectiveFov(CameraView, CameraFov) picks the preset's own lens
# (mclib/camera.cpp kCameraPresets: stock 40, closer-wider 55, BT-like 65; RenderOptions default CameraView=2) unless the CameraFov option
# (30..90) is set. The S2 pilot fitted 40 deg while the install rendered 65 deg: tan(20)/tan(32.5) = 0.57, so a 0.95 fit filled ~54 %.
# The pilot pins CameraFov=WM_HFOV through MC2_OPTIONS_OVERRIDE and checks the lens the sidecar's render_options report.
WM_PRESET_FOV = (40.0, 55.0, 65.0)   # mirror of kCameraPresets[].fov; scripts/tests/test_whole_map_pilot.py keeps them in step
WM_ASPECT = 16 / 9
WM_FILL = 0.97                 # fraction of the limiting frame axis the bounding box fills; the real terrain edge sits inside the zmin..zmax box and fogs out,
                               # so the 233 fit at 0.95 measured 0.89-0.91 in the PNG (accept 0.90-0.98, no clipped corner)
WM_PITCHES = (30, 60)
WM_NORMAL_ALT = 1200.0         # gameplay-range orbit distance for the "before" frames
WM_SIZE = (3840, 2160)
# The engine's Y axis is the mirror of the fit model's (+y = far): Camera::setCameraOrigin builds the eye from polarToVector and maps
# actualPosition = (-x, z, y), so a view-file/pose Y of v puts the pivot at model y = -v. The 233 pilot aimed at model ty = -608 and the
# engine pivoted at +608: far edge row 12.4 % measured vs 4.3 % modelled, near corners clipped; the projection (lens, pitch, vanishing
# row) matched to 0.02 deg, only the pivot sign was wrong. Pose and view-file Y go through whole_map_engine_y.
WM_ENGINE_Y_SIGN = -1.0


def whole_map_lens(options):
    """Horizontal FOV (deg) the engine renders with for a render_options mapping (Camera::effectiveFov): CameraFov > 0 clamped to 30..90,
    else the CameraView preset's lens. A missing key takes the RenderOptions default (CameraView 2, CameraFov 0)."""
    fov = float(options.get("CameraFov", 0.0) or 0.0)
    if fov > 0:
        return min(max(fov, 30.0), 90.0)
    view = int(options.get("CameraView", 2))
    return WM_PRESET_FOV[min(max(view, 0), len(WM_PRESET_FOV) - 1)]


def whole_map_env(declared, hfov=WM_HFOV):
    """The capture env with the lens pinned: CameraFov=<hfov> appended to any declared MC2_OPTIONS_OVERRIDE (the last entry wins)."""
    env = dict(declared or {})
    spec = env.get("MC2_OPTIONS_OVERRIDE", "")
    env["MC2_OPTIONS_OVERRIDE"] = ",".join(x for x in (spec, f"CameraFov={hfov:g}") if x)
    return env


def whole_map_engine_y(ty):
    """The pose/view-file Y that puts the fit model's aim point `ty` under the camera pivot."""
    return WM_ENGINE_Y_SIGN * ty


def whole_map_project(corners, ty, tz, dist, pitch, hfov=WM_HFOV, aspect=WM_ASPECT):
    """NDC (x, y) of world points for an orbit camera: yaw 0 looks along +y, aim point (0, ty, tz), pitch deg above the horizon."""
    import math
    p = math.radians(pitch)
    th = math.tan(math.radians(hfov) / 2)
    tv = th / aspect
    dy, dz = math.cos(p), -math.sin(p)
    cy, cz = ty - dist * dy, tz - dist * dz
    out = []
    for x, y, z in corners:
        vy, vz = y - cy, z - cz
        zc = vy * dy + vz * dz
        if zc <= 0:
            raise ValueError("bounding volume is behind the camera")
        out.append((x / (zc * th), (-vy * dz + vz * dy) / (zc * tv)))
    return out


def whole_map_corners(half_x, half_y, zmin, zmax):
    return [(sx * half_x, sy * half_y, z) for sx in (-1, 1) for sy in (-1, 1) for z in (zmin, zmax)]


def whole_map_frame_stats(proj):
    """(longest-dimension fraction of the frame, max |ndc| over all points)."""
    xs, ys = [p[0] for p in proj], [p[1] for p in proj]
    return max((max(xs) - min(xs)) / 2, (max(ys) - min(ys)) / 2), max(max(abs(v) for v in xs), max(abs(v) for v in ys))


def fit_whole_map(half_x, half_y, zmin, zmax, pitch, tz=None, fill=WM_FILL, hfov=WM_HFOV):
    """Fit the terrain bounding box INCLUDING elevation: returns (aim_y, distance). The aim point is moved along y until the
    box is vertically centred, then the distance is bisected so the longest projected dimension fills `fill` of the frame.
    `tz` is the terrain height under the aim point (default box mid-height; refit with the sidecar's cap_pos z)."""
    if not (0 < fill < 1) or half_x <= 0 or half_y <= 0 or zmax < zmin or not 0 < pitch < 90:
        raise ValueError("bad whole-map fit inputs")
    corners = whole_map_corners(half_x, half_y, zmin, zmax)
    tz = (zmin + zmax) / 2 if tz is None else tz

    def centre_ty(dist):
        lo, hi = -4 * half_y, 4 * half_y
        for _ in range(60):
            mid = (lo + hi) / 2
            ys = [p[1] for p in whole_map_project(corners, mid, tz, dist, pitch, hfov)]
            lo, hi = (mid, hi) if max(ys) + min(ys) > 0 else (lo, mid)    # aiming further forward lowers the box in frame
        return (lo + hi) / 2

    lo, hi = 2 * max(half_x, half_y), 20 * max(half_x, half_y)
    for _ in range(60):
        dist = (lo + hi) / 2
        try:
            frac = whole_map_frame_stats(whole_map_project(corners, centre_ty(dist), tz, dist, pitch, hfov))[0]
        except ValueError:
            frac = 9.0
        lo, hi = (dist, hi) if frac > fill else (lo, dist)
    dist = (lo + hi) / 2
    return centre_ty(dist), dist


def whole_map_view_text(ty, dist, pitch):
    """MC2_HZB_VIEW_FILE text for the whole-map frame; NOCLAMP=1 lets the replay exceed the gameplay altitude ceiling."""
    return f"X=0 Y={ty} Z=0 ROT=0 ANGLE={pitch} ALT={dist} NOCLAMP=1"


def whole_map_check(side, want, tol_dist=0.01, tol_pitch=0.5, hfov=None, tol_pos=1.0, tol_rot=0.5):
    """Sidecar vs request: (ok, reasons). Distance error <=1 percent, pitch error <=0.5 deg and, with `hfov`, the lens the engine
    reports (sidecar render_options) equals the lens the frame was fitted for. A request with a pose (`pos`, `rot`) also pins the
    captured pivot X/Y (<= tol_pos world units) and the yaw (<= tol_rot deg, wrapped): a wrong pivot or yaw clips the map."""
    reasons = []
    if "pos" in want:
        cp = side.get("cap_pos")
        if not cp or len(cp) < 2:
            reasons.append("sidecar has no cap_pos")
        else:
            for axis, got, req in zip("XY", cp[:2], want["pos"][:2]):
                if abs(got - req) > tol_pos:
                    reasons.append(f"pivot {axis} {got:.1f} vs {req:.1f}")
    if "rot" in want:
        if side.get("cap_rot") is None:
            reasons.append("sidecar has no cap_rot")
        elif abs((side["cap_rot"] - want["rot"] + 180.0) % 360.0 - 180.0) > tol_rot:
            reasons.append(f"rotation {side['cap_rot']:.2f} vs {want['rot']:.2f}")
    if hfov is not None:
        lens = whole_map_lens(side.get("render_options") or {})
        if abs(lens - hfov) > 0.01:
            reasons.append(f"lens {lens:g} deg vs fitted {hfov:g} deg")
    if abs(side["cap_alt"] - want["alt"]) > tol_dist * want["alt"]:
        reasons.append(f"distance {side['cap_alt']:.1f} vs {want['alt']:.1f}")
    if abs(side["cap_proj"] - want["proj"]) > tol_pitch:
        reasons.append(f"pitch {side['cap_proj']:.2f} vs {want['proj']:.2f}")
    return not reasons, reasons


def whole_map_pilot(exe, mission, out, declared=None, *, pitches=WM_PITCHES, normal=True, data_cache=None):
    """TERRAIN-06 pilot: normal-distance vs whole-map frames at 30 and 60 deg, 3840x2160, off-screen. normal=False renders only
    the whole-map frames (the sweep); data_cache shares one stock-data extraction between missions."""
    sys.path.insert(0, str(ROOT / "tools" / "mc2data"))
    sys.path.insert(0, str(ROOT / "tools" / "repo_intel"))
    import stock_missions as stock
    import mission_facts
    if mission not in stock.stock_mission_stems(stock.load_manifest()):
        raise ValueError(f"{mission} is not a stock mission in tools/mc2data/stock_missions.md5")
    out = Path(out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    fst = exe.parent / "mission.fst"
    if not fst.is_file():
        raise ValueError(f"no mission.fst next to {exe}")
    data = stock.materialize_from_fst(fst, Path(data_cache) if data_cache else out / "stock-data")
    stock.resolve_missions_dir(explicit=data, missions=[mission])      # refuses bytes that differ from the manifest
    fit = (data / f"{mission}.fit").read_text(errors="replace")
    half = [abs(float(re.search(rf"TerrainMin{axis}\s*=\s*([-\d.]+)", fit)[1])) for axis in "XY"]
    facts = mission_facts.parse_pak(data / f"{mission}.pak")
    if facts["elev_min"] is None:
        raise ValueError(f"cannot read terrain elevation: {facts['note']}")
    water = mission_facts.read_water_elevation(data / f"{mission}.fit")
    zmin, zmax = min(facts["elev_min"], water if water is not None else facts["elev_min"]), facts["elev_max"]
    env = dict(whole_map_env(declared), MC2_WIDTH=str(WM_SIZE[0]), MC2_HEIGHT=str(WM_SIZE[1]), MC2_VISUAL_CAPTURE_CLEAN="1")
    hfov = whole_map_lens(render_options_pin.values_of(render_options_pin.record(exe.parent, env)) or {})
    rows = []

    def launch(tag, pose, view=None):
        poses = out / f"{mission}_{tag}_poses.json"
        # the engine's single-pose iterator needs a duplicate pose to finish reliably
        poses.write_text(json.dumps({"schema_v": 1, "mission": mission, "bookmarks": [pose, dict(pose, name=pose["name"] + "_dup")]}),
                         encoding="utf-8")
        e = dict(env)
        if view:
            vf = out / f"{mission}_{tag}_view.txt"
            vf.write_text(whole_map_view_text(view[0], view[1], pose["proj"]), encoding="utf-8")
            e["MC2_HZB_VIEW_FILE"] = str(vf)
        result = run_one(exe, mission, poses, out / tag, 180, 30, None, True, declared_env=e)
        write_manifest(result, exe)
        png = out / tag / f"{mission}_{pose['name']}.png"
        side = json.loads(png.with_suffix(".json").read_text(encoding="utf-8")) if png.with_suffix(".json").exists() else None
        return result, png, side

    for pitch in pitches:
        if normal:
            pose = {"name": f"normal_p{pitch}", "pos": [0, 0, 0], "rot": 0, "proj": pitch, "alt": WM_NORMAL_ALT}
            result, png, side = launch(f"normal_p{pitch}", pose)
            ok, why = whole_map_check(side, pose) if side else (False, ["no sidecar"])
            rows.append({"png": str(png), "kind": "normal", "pitch": pitch, "present": png.exists(), "fail": fail_reasons(result),
                         "side": side, "want": pose, "check_ok": ok, "check_why": why})
        tz = None
        for _ in range(2):      # the aim height is terrain-driven: refit once with the sidecar's cap_pos z
            ty, dist = fit_whole_map(half[0], half[1], zmin, zmax, pitch, tz, hfov=hfov)
            whole = {"name": f"whole_p{pitch}", "pos": [0, whole_map_engine_y(ty), 0], "rot": 0, "proj": pitch, "alt": dist}
            result, png, side = launch(f"whole_p{pitch}", whole, view=(whole_map_engine_y(ty), dist))
            if side is None or abs(side["cap_pos"][2] - (tz if tz is not None else (zmin + zmax) / 2)) < 5:
                break
            tz = side["cap_pos"][2]
        tz_used = side["cap_pos"][2] if side else (zmin + zmax) / 2
        # frame from the camera the engine reported, not the request (a wrong pivot or pitch must show in the framing numbers)
        ty_c, dist_c, pitch_c = ((WM_ENGINE_Y_SIGN * side["cap_pos"][1], side["cap_alt"], side["cap_proj"]) if side else (ty, dist, pitch))
        frac, worst = whole_map_frame_stats(whole_map_project(whole_map_corners(half[0], half[1], zmin, zmax), ty_c, tz_used, dist_c,
                                                              pitch_c, hfov))
        ok, why = whole_map_check(side, whole, hfov=hfov) if side else (False, ["no sidecar"])
        why = list(why)
        if not 0.90 <= frac <= 0.98:
            why.append(f"longest_dim_frac {frac:.3f} outside 0.90..0.98")
        if worst > 0.98:
            why.append(f"max_abs_ndc {worst:.3f} > 0.98")
        rows.append({"png": str(png), "kind": "whole", "pitch": pitch, "present": png.exists(), "fail": fail_reasons(result),
                     "side": side, "want": whole, "hfov": hfov, "longest_dim_frac": round(frac, 4), "max_abs_ndc": round(worst, 4),
                     "check_ok": ok and 0.90 <= frac <= 0.98 and worst <= 0.98, "check_why": why})
    summary = {"mission": mission, "half_extent": half, "zmin": zmin, "zmax": zmax, "hfov": hfov, "rows": rows}
    (out / f"{mission}_pilot.json").write_text(json.dumps(summary, indent=1), encoding="utf-8")
    print(f"[viscap] whole-map pilot: {out / (mission + '_pilot.json')}")
    return 0 if all(r["present"] and not r["fail"] and r["check_ok"] for r in rows) else 1


def whole_map_sweep_missions(requested=None):
    """The sweep's mission list: the requested stems (each must be stock) or every stock stem, sorted."""
    sys.path.insert(0, str(ROOT / "tools" / "mc2data"))
    import stock_missions as stock
    stems = stock.stock_mission_stems(stock.load_manifest())
    if requested:
        unknown = sorted(set(requested) - stems)
        if unknown:
            raise ValueError(f"not stock missions: {unknown}")
        return sorted(set(requested))
    return sorted(stems)


def whole_map_sheet(rows, path, thumb=480, columns=6):
    """Contact sheet of the sweep's whole-map PNGs, captioned 'mission pNN' (failed rows get a red frame); returns the path or None."""
    from PIL import Image, ImageDraw
    shots = [r for r in rows if r.get("kind") == "whole" and Path(r["png"]).is_file()]
    if not shots:
        return None
    th = thumb * WM_SIZE[1] // WM_SIZE[0]
    cols = min(columns, len(shots))
    sheet = Image.new("RGB", (cols * thumb, ((len(shots) + cols - 1) // cols) * (th + 20)), (16, 16, 16))
    draw = ImageDraw.Draw(sheet)
    for i, row in enumerate(shots):
        x, y = (i % cols) * thumb, (i // cols) * (th + 20)
        with Image.open(row["png"]) as im:
            sheet.paste(im.convert("RGB").resize((thumb, th)), (x, y))
        ok = row.get("present") and not row.get("fail") and row.get("check_ok")
        if not ok:
            draw.rectangle((x, y, x + thumb - 1, y + th - 1), outline=(220, 40, 40), width=4)
        draw.text((x + 4, y + th + 4), f"{row.get('mission', '?')} p{row['pitch']}{'' if ok else ' FAIL'}", fill=(230, 230, 230))
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(path)
    return path


def whole_map_sweep(exe, missions, out, declared=None, pitches=WM_PITCHES):
    """TERRAIN-06 done test: one whole-map frame per stock mission and pitch (no normal-distance frames), one shared stock-data
    extraction, sweep.json + sheet.png. A mission that fails is recorded with its reason, never dropped."""
    out = Path(out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    rows, failed = [], {}
    for mission in missions:
        try:
            rc = whole_map_pilot(exe, mission, out / mission, declared, pitches=pitches, normal=False, data_cache=out / "stock-data")
            summary = json.loads((out / mission / f"{mission}_pilot.json").read_text(encoding="utf-8"))
            rows += [dict(r, mission=mission, side=None) for r in summary["rows"]]
            if rc:
                failed[mission] = "; ".join(sorted({w for r in summary["rows"] for w in r["check_why"] + r["fail"]})) or "check failed"
        except (ValueError, OSError, RuntimeError) as exc:   # RuntimeError: StockDataError, exe guard refusal
            failed[mission] = f"{type(exc).__name__}: {exc}"
            if "guard" in type(exc).__name__.lower() or "exe_guard" in str(exc).lower():
                break                                       # a refused launch is not retried on the next mission
        (out / "sweep.json").write_text(json.dumps({"missions": missions, "pitches": list(pitches), "failed": failed, "rows": rows},
                                                   indent=1), encoding="utf-8")
    sheet = whole_map_sheet(rows, out / "sheet.png")
    print(f"[viscap] whole-map sweep: {len(missions) - len(failed)}/{len(missions)} missions OK; {out / 'sweep.json'}; sheet {sheet}")
    return 0 if not failed else 1


def main() -> int:
    global _EDITOR_MODE
    ap = argparse.ArgumentParser()
    ap.add_argument("--mission", default="mc2_01",
                    help="mission stem; bookmarks default to "
                         "tests/visual/bookmarks/<mission>.json")
    ap.add_argument("--editor", action="store_true", help="capture the game editor mode")
    ap.add_argument("--bookmarks", default=None,
                    help="explicit bookmark JSON path (overrides --mission lookup)")
    ap.add_argument("--plan", type=Path, help="JSON mission list with inline poses and trigger frames")
    ap.add_argument("--exe", default=str(DEFAULT_EXE))
    ap.add_argument("--tracy-output", help="record an uncapped corner trace and bench frame table")
    ap.add_argument("--tracy-seconds", type=int, default=60)
    ap.add_argument("--tracy-commands", default="", help="existing UI fixture commands, separated by semicolons")
    ap.add_argument("--classic-assets", action="store_true", help="use stock building art; override this run only")
    ap.add_argument("--allow-asset-drift", action="store_true",
                    help="capture although the install's data/assets/*.fst differ from v0.4 (default: refuse; a capture of drifted assets is not a capture of this build)")
    ap.add_argument("--out-dir", default=None,
                    help="output dir (default tests/visual/captures/<mission>)")
    ap.add_argument("--trigger-frame", type=int, default=120)
    ap.add_argument("--settle", type=int, default=30)
    ap.add_argument("--duration", type=int, default=None,
                    help="timeout in in-mission seconds (default: about 15, see default_duration); the run ends when the captures land")
    ap.add_argument("--no-fixed-clock", action="store_true",
                    help="DISABLE MC2_SMOKE_FIXED_TIMESTEP (captures will NOT be "
                         "byte-stable across runs; use only for eyeball checks)")
    ap.add_argument("--show-window", action="store_true",
                    help="launch the game window visible instead of minimized. "
                         "Required for Vulkan present/swapchain harnesses that "
                         "need a nonzero drawable extent; ordinary baseline "
                         "captures should keep the default minimized mode.")
    ap.add_argument("--runs", type=int, default=1,
                    help="number of capture runs (default 1). With --warmup K, "
                         "the first K runs are discarded as cold-start warmup "
                         "and the remaining runs[K:] must be byte-identical.")
    ap.add_argument("--warmup", type=int, default=0,
                    help="leading runs to DISCARD as warmup before stability "
                         "comparison (shader compile / texture residency / "
                         "static-prop streaming / PBR cache first-use noise). "
                         "Baseline-A recommended: --runs 3 --warmup 1.")
    ap.add_argument("--verify", action="store_true",
                    help="alias for --runs 2 --warmup 0 (raw 2-run byte-diff, "
                         "no warmup discard). Prefer --runs 3 --warmup 1 for bless.")
    ap.add_argument("--candidate-set", default=None,
                    help="on stability PASS, materialize the last run as a "
                         "golden set with this id (e.g. baselineA-rc1) under "
                         "tests/visual/goldens/<id>/ with status=candidate in "
                         "its set.json.")
    ap.add_argument("--allow-partial", action="store_true",
                    help="materialize the STABLE bookmark subset even if some "
                         "bookmarks drift (the drifters are recorded as "
                         "excluded_unstable). A small-but-real baseline. "
                         "Requires >=1 stable bookmark + engine fired.")
    # CAPTURE-ENV-PIN-1: the ONLY sanctioned way to deviate from the shipped
    # MC2_* configuration. Everything else in the ambient shell is scrubbed.
    ap.add_argument("--focus", metavar="mech[:N]", default=None,
                    help="MC2_CAPTURE_FOCUS: move every bookmark pose onto the Nth live "
                         "player-team mech (default 0); the bookmark still supplies rot/proj.")
    ap.add_argument("--focus-zoom", type=float, default=None, metavar="ALT",
                    help="camera altitude with --focus (default 200 = mech at about a fifth of the frame)")
    ap.add_argument("--env-declare", action="append", default=[],
                    metavar="MC2_KEY=VALUE",
                    help="explicitly opt this MC2_* var into the capture "
                         "environment (repeatable). Ambient MC2_* vars that are "
                         "NOT declared are scrubbed so the capture runs the "
                         "shipped configuration; the full effective set is "
                         "recorded in the sidecar.")
    ap.add_argument("--strict-env", action="store_true",
                    help="exit 2 instead of warning when an ambient MC2_* name would be scrubbed (not forwarded to the engine)")
    ap.add_argument("--no-kill", action="store_true",
                    help="WATER-VISUAL-GATE-1: do NOT taskkill foreign mc2.exe "
                         "(concurrent-safe). The capture still launches its own "
                         "child exe; only the global taskkill is skipped.")
    ap.add_argument("--whole-map-pilot", default=None, metavar="MISSION",
                    help="TERRAIN-06 pilot: normal-distance vs whole-map frames at 30 and 60 deg (3840x2160) for one stock mission")
    ap.add_argument("--whole-map-sweep", nargs="*", default=None, metavar="MISSION",
                    help="TERRAIN-06: one whole-map frame per stock mission (all of them when none is named) + sweep.json + sheet.png; "
                         "default out-dir <MC2_PROOFS>/whole-map/<date>")
    ap.add_argument("--whole-map-pitch", type=int, action="append", default=None, metavar="DEG",
                    help="pitch(es) for --whole-map-pilot/--whole-map-sweep (repeatable; default 30 and 60)")
    ap.add_argument("--screen", default=None, metavar="ID[@N]",
                    help="SCREEN-SETTLE-SHOT-1: screenshot a front-end screen (logistics, campaign_missions, mechbay, ...) after N settled "
                         "frames instead of a mission bookmark sweep; delegates to scripts/screen_shot.py")
    args = ap.parse_args()
    _EDITOR_MODE = args.editor
    is_mission_editor_exe = Path(args.exe).name.lower() == "mission editor.exe"
    if is_mission_editor_exe and is_editor_launcher(Path(args.exe)):
        _EDITOR_MODE = True     # the shipped Mission Editor.exe starts mc2.exe --editor; the engine capture below drives it like mc2.exe
    elif is_mission_editor_exe:
        import run_editor_capture
        sys.argv = [run_editor_capture.__file__, "--exe", args.exe,
                    "--mission", "stock:" + args.mission,
                    "--out", str(Path(args.out_dir or DEFAULT_OUT) / "editor.tga"),
                    "--frame", str(args.trigger_frame),
                    "--arg=-smoke-inspector", "--arg=-smoke-frame-selection", "--arg=-smoke-low-angle"]
        for declaration in args.env_declare:
            sys.argv.extend(["--env", declaration])
        return run_editor_capture.main()
    if args.strict_env:
        _dirty = {k: v for k, v in env_pin.scrubbable_ambient().items() if not env_pin.is_harness_only(k)}
        if _dirty:
            print("[viscap] ENV-DROPPED FATAL (--strict-env): ambient MC2_* name(s) would be scrubbed, not forwarded: "
                  + ", ".join(sorted(_dirty)), file=sys.stderr)
            return 2
    if args.tracy_output:
        return capture_path_timing(args)
    if args.screen:
        import screen_shot
        return screen_shot.run(Path(args.exe), args.screen, Path(args.out_dir or "tests/visual/captures/screens"),
                               declared=env_pin.parse_declarations(args.env_declare), show_window=args.show_window)

    # WATER-VISUAL-GATE-1 concurrent-safety: opt out of the global kill, and
    # always restore the desktop cursor on exit (the sweep parks it center).
    global _SKIP_KILL
    _SKIP_KILL = args.no_kill
    _save_cursor()
    atexit.register(_restore_cursor)
    atexit.register(_reap_active)  # HARNESS-ISOLATION-1: never leave our child alive

    exe = Path(args.exe)
    if not exe.exists():
        print(f"[viscap] ERROR exe missing: {exe}", file=sys.stderr)
        return 4
    if not guard_exe(exe):
        return 7
    drift = asset_parity.capture_drift(exe.parent)
    if drift is not None and not drift.ok and not args.allow_asset_drift:
        print(f"[viscap] {asset_parity.verdict_line(drift, asset_parity.default_ref())}", file=sys.stderr)
        print(f"[viscap] ABORT: the install's assets drifted from v0.4; a capture would grade old art. "
              f"Redeploy (deploy_payload syncs it), or pass --allow-asset-drift to capture anyway.", file=sys.stderr)
        return 8
    if drift is not None:
        print(f"[viscap] {asset_parity.verdict_line(drift, asset_parity.default_ref())}", file=sys.stderr)
    if args.plan:
        base_out = Path(args.out_dir or DEFAULT_OUT / "plan").resolve()
        planned = load_capture_plan(args.plan, base_out / "inputs")
        declared = env_pin.parse_declarations(args.env_declare)
        results = []
        started = time.monotonic()
        for bookmark, frame in planned:
            result = batch_capture([bookmark], base_out, exe=exe, trigger_frame=frame,
                                   settle=args.settle, duration=args.duration,
                                   deterministic_clock=not args.no_fixed_clock,
                                   show_window=args.show_window, declared_env=declared)
            for shot in result.values():
                write_manifest(shot, exe)
                results.append(shot)
        summary = {"launch_count": len(results), "mission_count": len(planned),
                   "wall_seconds": round(time.monotonic() - started, 3)}
        (base_out / "capture_batch.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
        print(f"[viscap] plan: {summary}")
        return int(any(fail_reasons(r) for r in results))
    pitches = tuple(args.whole_map_pitch or WM_PITCHES)
    if args.whole_map_sweep is not None:
        try:
            import paths
            out = args.out_dir or paths.PROOFS / "whole-map" / time.strftime("%Y%m%d-%H%M")
            return whole_map_sweep(Path(args.exe), whole_map_sweep_missions(args.whole_map_sweep), out,
                                   env_pin.parse_declarations(args.env_declare), pitches)
        except ValueError as e:
            print(f"[viscap] ERROR {e}", file=sys.stderr)
            return 4
    if args.whole_map_pilot:
        try:
            return whole_map_pilot(Path(args.exe), args.whole_map_pilot, args.out_dir or DEFAULT_OUT / "whole-map-pilot",
                                   env_pin.parse_declarations(args.env_declare), pitches=pitches)
        except ValueError as e:
            print(f"[viscap] ERROR {e}", file=sys.stderr)
            return 4
    bookmarks_path, searched = resolve_bookmarks(args.bookmarks, args.mission, exe)
    if bookmarks_path is None:
        print(f"[viscap] ERROR bookmarks missing: {args.bookmarks or args.mission}", file=sys.stderr)
        print(f"[viscap] searched: {[str(d) for d in searched]}", file=sys.stderr)
        for d in searched:
            if d.is_dir():
                print(f"[viscap] available in {d}: {sorted(p.name for p in d.glob('*.json'))}", file=sys.stderr)
        return 4

    base_out = Path(args.out_dir) if args.out_dir else (DEFAULT_OUT / args.mission)
    det_clock = not args.no_fixed_clock

    try:
        args.env_declare = list(args.env_declare) + env_pin.focus_declarations(args.focus, args.focus_zoom)
        declared_env = env_pin.parse_declarations(args.env_declare)
    except ValueError as e:
        print(f"[viscap] ERROR {e}", file=sys.stderr)
        return 4
    if declared_env.get("MC2_CAPTURE_MIN_FPS"):   # a row's --env-declare MC2_CAPTURE_MIN_FPS=N sets this run's timeout budget (box rows cannot set the harness's own env)
        os.environ["MC2_CAPTURE_MIN_FPS"] = str(declared_env["MC2_CAPTURE_MIN_FPS"])
    if declared_env:
        print(f"[viscap] env-declare: "
              f"{', '.join(f'{k}={v}' for k, v in sorted(declared_env.items()))}")

    # Resolve run plan. --verify is the legacy 2-run alias.
    n_runs = 2 if (args.verify and args.runs <= 1) else max(1, args.runs)
    n_warmup = max(0, args.warmup)
    if n_warmup >= n_runs:
        print(f"[viscap] ERROR --warmup {n_warmup} >= --runs {n_runs} "
              f"(nothing left to compare)", file=sys.stderr)
        return 4
    if n_runs > 1 and n_runs - n_warmup < 2:
        print(f"[viscap] ERROR --runs {n_runs} --warmup {n_warmup} keeps one run; stability needs >= 2 retained runs "
              f"(a lone run's hash trivially equals itself)", file=sys.stderr)
        return 4

    # Single-run mode: capture once, no stability claim.
    if n_runs == 1:
        result = run_one(exe, args.mission, bookmarks_path, base_out,
                         args.trigger_frame, args.settle, args.duration,
                         det_clock, args.show_window, declared_env, args.classic_assets, last_game=True)
        man = write_manifest(result, exe)
        _print_result(result, man)
        return 0 if not fail_reasons(result) else 1   # one predicate: the manifest, the log and the exit code agree

    # Multi-run stabilization mode.
    runs = []
    for i in range(1, n_runs + 1):
        # HARNESS-ISOLATION-1: honor the FULL out-dir leaf. Was
        # `base_out.parent / f"{mission}_r{i}"` which dropped the caller's leaf, so
        # gate `after/` + `before/` both collapsed to `base/{mission}_rN` and
        # clobbered each other. Now each owns `<out_dir>/rN`.
        out_i = base_out / f"r{i}"
        r = run_one(exe, args.mission, bookmarks_path, out_i,
                    args.trigger_frame, args.settle, args.duration, det_clock,
                    args.show_window, declared_env, args.classic_assets, last_game=i == n_runs)
        write_manifest(r, exe)
        runs.append(r)
        time.sleep(2)

    compared = runs[n_warmup:]
    all_stable, per = compare_runs(compared)

    print(f"\n[viscap] === STABILITY ({n_runs} runs, {n_warmup} warmup "
          f"discarded; comparing runs {n_warmup + 1}..{n_runs}) ===")
    for name, info in per.items():
        shas = [(s or "MISSING")[:12] for s in info["shas"]]
        flag = "STABLE" if info["stable"] else "DRIFT"
        print(f"[viscap]   {name:20} {flag:7} {' '.join(shas)}")
    fired = all(r["engine_capture_fired"] for r in runs)
    # p31: the same predicate as single-run mode; a run whose engine capture did not fire proves nothing about stability.
    bad = [(i, r_) for i, r in enumerate(runs, 1) for r_ in fail_reasons(r)]
    if bad:
        for i, why in bad:
            print(f"[viscap] FAIL: run {i}: {why}; the stability result is void")
        return 1
    if not det_clock:
        print("[viscap]   NOTE: --no-fixed-clock set; drift is EXPECTED.")
    print(f"[viscap] STABILITY {'PASS (all bookmarks byte-stable post-warmup)' if all_stable else 'FAIL (residual drift)'}")

    n_stable = sum(1 for v in per.values() if v["stable"])
    if args.candidate_set:
        gate_ok = fired and (all_stable or (args.allow_partial and n_stable >= 1))
        if gate_ok:
            set_dir = materialize_candidate(args.candidate_set, runs[-1], per,
                                            exe, n_runs, n_warmup,
                                            allow_partial=args.allow_partial)
            kind = ("FULL" if all_stable
                    else f"PARTIAL ({n_stable}/{len(per)} stable)")
            print(f"[viscap] candidate set written ({kind}): {set_dir}")
            print(f"[viscap] set record: {set_dir / 'set.json'} (status=candidate)")
            if not all_stable:
                drifters = [n for n, v in per.items() if not v['stable']]
                print(f"[viscap] excluded_unstable: {drifters} "
                      "(known v2 items -- need engine streaming-freeze)")
            print("[viscap] BLESS = a human commit to set.json flipping "
                  "status->blessed with blessed_commit set.")
        else:
            print("[viscap] candidate NOT materialized (stability/fire gate "
                  "failed). Use --allow-partial to bless the stable subset, or "
                  "fix drift first.")
            return 1
    # Exit 0 when fully stable OR a partial candidate was successfully written.
    if all_stable:
        return 0
    if args.candidate_set and args.allow_partial and fired and n_stable >= 1:
        return 0
    return 1


def _print_result(result: dict, manifest_path: Path) -> None:
    print(f"[viscap] engine_capture_fired={result['engine_capture_fired']} "
          f"all_present={result['all_present']} "
          f"nondeterministic={result['any_nondeterministic']}")
    for b in result["bookmarks"]:
        sha = (b["sha256"] or "MISSING")[:16]
        det = b["engine_deterministic"]
        print(f"[viscap]   {b['name']:20} present={b['present']!s:5} "
              f"det={det!s:5} {sha} covers={b['covers']}")
    print(f"[viscap] manifest: {manifest_path}")
    print(f"[viscap] log:      {result['log']}")


if __name__ == "__main__":
    sys.exit(main())

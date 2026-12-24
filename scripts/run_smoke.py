#!/usr/bin/env python3
# scripts/run_smoke.py
"""MC2 smoke matrix runner.

Examples:
  python scripts/run_smoke.py --tier tier1 --fail-fast
  python scripts/run_smoke.py --tier tier1 --duration 30 --keep-logs
  python scripts/run_smoke.py --tier tier2
  python scripts/run_smoke.py --tier resolution --deploy lane2    # weekly: one mission at 1920x1080 and 3840x2160
  python scripts/run_smoke.py --mission mc2_01 --mission mc2_24
  python scripts/run_smoke.py --menu-canary
  python scripts/run_smoke.py --menu-shot --exe D:/mc2-installs/<install>/mc2.exe --gpu 2070 --resolution 2560x1440   # main-menu capture

WARNING: --with-menu-canary and --kill-existing are both DANGEROUS in normal
use (kill-existing can kill a concurrent mc2.exe and produce a false
crash_silent; with-menu-canary/long durations are not part of the standard
smoke gate) -- do not add them to routine invocations.
"""
from __future__ import annotations

import argparse
import atexit
import datetime as dt
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))


def _smoke_passthrough_names() -> frozenset:
    """Gate names whose table row carries smokePassthrough (Gates/gate_table.json)."""
    with open(ROOT / "Gates" / "gate_table.json", encoding="utf-8") as fh:
        return frozenset(g["name"] for g in json.load(fh)["gates"] if g.get("smokePassthrough"))


_SMOKE_PASSTHROUGH = _smoke_passthrough_names()

from scripts import proc
from scripts.smoke_lib import baselines, manifest, nofocus, render_options_pin, render_resolution, report
from scripts.smoke_lib import exe_guard as _exe_guard
from scripts.smoke_lib import install_seal as _install_seal
from scripts.smoke_lib import launch_queue as _launch_queue
from scripts.smoke_lib import pak_gate as _pak_gate
from scripts.smoke_lib.gates import Verdict as _Verdict
from scripts.smoke_lib.logparse import LogSummary as _LogSummary
from scripts.smoke_lib.runner import RunConfig, run_one
from scripts.smoke_lib import runner as _smoke_runner
from scripts.smoke_lib import stall as _smoke_stall

# HARNESS-HYGIENE-3: what the run was ACTUALLY configured with. Ambient MC2_*
# vars reach the engine (see runner.py's ENV COMPOSITION CONTRACT), so the run
# is only self-describing if we write them down. Emitted into report.json.
_env_manifest: dict = {}
# Cockpit is strictly post-verdict and must never affect the smoke verdict,
# including via an import-time failure (e.g. SyntaxError in cockpit.py).
try:
    from scripts.smoke_lib import cockpit as _cockpit
except Exception:
    _cockpit = None
# Deploy-fingerprint check. DEFAULT = HARD FAIL on mismatch/absence
# (DEPLOY-FINGERPRINT-DEFAULT-ON-1, e01e8ac1); opt OUT with
# MC2_SMOKE_REQUIRE_FINGERPRINT=0. See the _fp_require site in main().
#
# SMOKE-DEPLOY-TRAP-1: the import stays exception-safe so this module can be
# imported by contract checkers on a machine with a broken smoke_lib, but a
# failed import is NOT silently tolerated at run time. If the module is
# unavailable the fingerprint check cannot run at all, and a run that cannot
# verify which exe it smoked must not be able to print PASS -- that is the
# whole defect this guard exists to close, reachable by a 3-line import break.
# main() promotes the import failure to a hard abort (exit 2) unless the
# operator has explicitly opted out.
try:
    from scripts.smoke_lib import fingerprint as _fingerprint
    _fingerprint_import_error = None
except Exception as _fp_import_exc:  # pragma: no cover - defensive
    _fingerprint = None
    _fingerprint_import_error = _fp_import_exc
# SMOKE-CRASH-SILENT-EVIDENCE-1: post-verdict environment evidence capture for
# crash_silent / heartbeat_freeze. Import-safe; never affects the verdict.
try:
    from scripts.smoke_lib import crash_evidence as _crash_evidence
except Exception:
    _crash_evidence = None
# gate-devlost-1: a real crash bundle that appears under <install>/crashes/ during a mission fails it, whatever its buckets said.
from scripts.smoke_lib import crash_delta as _crash_delta
from scripts import console_child
# No default exe path: callers must either pass --exe explicitly or let the
# deploy-lease system auto-select the least-recently-used deploy folder. This
# avoids drift toward a stale fixed default and keeps load balanced across
# 0.4 / 0.4c / 0.4d-rc1 / 0.5.0 / 0.5-testing.
ARTIFACT_ROOT = Path(os.environ.get("MC2_SMOKE_ARTIFACT_ROOT", ROOT / "tests" / "smoke" / "artifacts"))
MANIFEST_PATH = ROOT / "tests" / "smoke" / "smoke_missions.txt"


def _mission_dirs(exe):
    """data/missions of the install, plus the active mod's (MC2_ACTIVE_MOD) for --allow-any-mission."""
    base = Path(exe).resolve().parent
    dirs = [base / "data" / "missions"]
    mod = os.environ.get("MC2_ACTIVE_MOD")
    todo, seen = ([mod] if mod else []), set()
    while todo:  # the active mod and the mods it depends on (a sound mod rides on the campaign mod that owns the mission)
        name = todo.pop()
        if name in seen:
            continue
        seen.add(name)
        dirs.append(base / "mods" / name / "data" / "missions")
        try:
            todo += json.loads((base / "mods" / name / "mod.json").read_text(encoding="utf-8")).get("dependencies", [])
        except (OSError, ValueError, AttributeError):
            pass
    return dirs
BASELINE_PATH = ROOT / "tests" / "smoke" / "baselines.json"
DEFAULT_MENU_SCRIPT = ROOT / "tests" / "smoke" / "menu_canary_first_mission.txt"
GAME_AUTO = ROOT / "scripts" / "game_auto.py"


def _parse_veg_summary(stdout_text: str) -> dict | None:
    """Parse VEG_SUMMARY line from captured engine output.

    Returns a dict with keys instance_count (int), draw_calls (int),
    flush_reason (str) if found; None if the line is absent.

    Format emitted by GosVegetation::emitSummary():
      VEG_SUMMARY instance_count=N draw_calls=N flush_reason=<reason>
    """
    import re as _re
    _VEG_RE = _re.compile(
        r"VEG_SUMMARY\s+"
        r"instance_count=(?P<ic>\d+)\s+"
        r"draw_calls=(?P<dc>\d+)\s+"
        r"flush_reason=(?P<fr>\S+)"
    )
    for line in reversed(stdout_text.splitlines()):
        m = _VEG_RE.search(line)
        if m:
            return {
                "instance_count": int(m.group("ic")),
                "draw_calls":     int(m.group("dc")),
                "flush_reason":   m.group("fr"),
            }
    return None


def _check_veg_floor(stem: str, veg: dict | None) -> list[str]:
    """VEG-SMOKE-FLOOR-1: assert veg output contract for a single mission.

    Returns a list of failure messages (empty = pass).
    Only called when MC2_VEGETATION_CARDS=1.

    Floors:
      mc2_01: instance_count > 100000  (dense forest mission)
      others: instance_count > 1000    (drier terrain — "not zero")
    """
    if veg is None:
        return [f"VEG-SMOKE-FLOOR FAIL {stem}: VEG_SUMMARY line absent from log "
                f"(engine may not have called emitSummary, or MC2_LOG not set)"]

    floor = 100000 if stem == "mc2_01" else 1000
    fails = []
    if veg["instance_count"] <= floor:
        fails.append(
            f"VEG-SMOKE-FLOOR FAIL {stem}: "
            f"instance_count={veg['instance_count']} draw_calls={veg['draw_calls']} "
            f"flush_reason={veg['flush_reason']} "
            f"(instance_count must be > {floor})")
    if veg["draw_calls"] <= 0:
        fails.append(
            f"VEG-SMOKE-FLOOR FAIL {stem}: "
            f"instance_count={veg['instance_count']} draw_calls={veg['draw_calls']} "
            f"flush_reason={veg['flush_reason']} "
            f"(draw_calls must be > 0)")
    if veg["flush_reason"] != "submitted":
        fails.append(
            f"VEG-SMOKE-FLOOR FAIL {stem}: "
            f"instance_count={veg['instance_count']} draw_calls={veg['draw_calls']} "
            f"flush_reason={veg['flush_reason']} "
            f"(flush_reason must be 'submitted')")
    return fails


def _parse_order_liveness_summary(stdout_text: str) -> dict | None:
    """Parse the ORDER_LIVENESS_SUMMARY line (META-FIX design F fixture,
    code/mission.cpp under MC2_FIXTURE_ORDER_LIVENESS + MC2_SOAK_AUTOWIN).

    Format (reviewed grammar — contract, do not normalize):
      ORDER_LIVENESS_SUMMARY issued_move=N moved=N refused=N stalled=N verdict=PASS|FAIL

    Returns dict(issued_move, moved, refused, stalled, verdict) or None.
    """
    import re as _re
    _OL_RE = _re.compile(
        r"ORDER_LIVENESS_SUMMARY\s+"
        r"issued_move=(?P<im>\d+)\s+"
        r"moved=(?P<mv>\d+)\s+"
        r"refused=(?P<rf>\d+)\s+"
        r"stalled=(?P<st>\d+)\s+"
        r"verdict=(?P<v>\w+)"
    )
    for line in reversed(stdout_text.splitlines()):
        m = _OL_RE.search(line)
        if m:
            return {
                "issued_move": int(m.group("im")),
                "moved":       int(m.group("mv")),
                "refused":     int(m.group("rf")),
                "stalled":     int(m.group("st")),
                "verdict":     m.group("v"),
            }
    return None


def _check_order_liveness_floor(stem: str, ol: dict | None) -> list[str]:
    """META-FIX design F runner floor (VEG-SMOKE-FLOOR clone): only called
    when MC2_FIXTURE_ORDER_LIVENESS is set in the runner env. Absence of the
    summary IS a failure — it catches the fixture itself dying silently."""
    if ol is None:
        return [f"ORDER-LIVENESS FAIL {stem}: ORDER_LIVENESS_SUMMARY line "
                f"absent from log (fixture never reached its summary phase — "
                f"needs MC2_SOAK_AUTOWIN and a >=10s autowin window)"]
    fails = []
    if ol["verdict"] != "PASS":
        fails.append(
            f"ORDER-LIVENESS FAIL {stem}: verdict={ol['verdict']} "
            f"issued_move={ol['issued_move']} moved={ol['moved']} "
            f"refused={ol['refused']} stalled={ol['stalled']} "
            f"(stalled>0 = an ordered unit neither moved >=25m nor produced "
            f"a classified refusal — the CLASS-F silent dead-end)")
    return fails


#: The [GAME_RULES] snapshot fields at the shipped defaults (code/game_rules.h GameRules{}): calledShots Floors, skill weight 100 %,
#: salvage MC2, C-Bill multiplier 100 %. A run under anything else simulates different rules than every baseline pins.
_RULES_DEFAULTS = {"calledShots": "1", "pilotSkillWeight": "100", "salvage": "1", "cbillMultiplier": "100"}


def _nondefault_rules(stdout_text: str) -> list[str]:
    """One description per [GAME_RULES] snapshot line that shows a non-default rule. A snapshot from an older exe without the salvage and
    cbillMultiplier fields is judged on the fields it has."""
    found = []
    for m in re.finditer(r"\[GAME_RULES\] snapshot (.*)", stdout_text):
        kv = dict(re.findall(r"(\w+)=(\S+)", m.group(1)))
        bad = [f"{k}={kv[k]} (default {d})" for k, d in _RULES_DEFAULTS.items() if k in kv and kv[k] != d]
        if bad:
            found.append(", ".join(bad))
    return found


def _norm_path(p: str) -> str:
    """Normalize an exe path for comparison: resolve, forward-slash, casefold.
    Windows paths are case-insensitive and may mix slashes; an unresolvable
    string (e.g. empty ExecutablePath) yields ''."""
    if not p:
        return ""
    try:
        return str(Path(p).resolve()).replace("\\", "/").casefold()
    except Exception:
        return p.replace("\\", "/").casefold()


def _enum_mc2_processes() -> list[tuple[int, str, str]]:
    """Return (pid, exe_path, command_line) for every running mc2.exe from the
    process inventory. ExecutablePath/CommandLine may be empty on PIDs
    we lack rights to query; callers fall back to CommandLine matching.

    This is the impure half (reads the inventory). The pure path-discrimination
    logic lives in _same_path_mc2 below, which is what the unit test exercises."""
    if sys.platform == "linux":
        from scripts.smoke_lib import child_registry
        rows = []
        for pid, _name in child_registry.engine_processes(images={"mc2"}):
            try:
                command = Path(f"/proc/{pid}/cmdline").read_bytes().replace(b"\0", b" ").decode(errors="replace")
                rows.append((pid, child_registry.image_path(pid) or "", command))
            except OSError:
                continue
        return rows
    try:
        return [(p.pid, proc.exe_path(p), proc.command_line(p)) for p in proc.find(name="mc2.exe")]
    except Exception:
        return []


# Backwards-compat alias (older callers / tooling may import this name).
_all_mc2_procs = _enum_mc2_processes


def _exe_from_cmdline(cmd: str) -> str:
    """Extract the leading executable path token from a process command line.

    Handles a leading quoted path (`"C:\\dir\\mc2.exe" arg ...`) and an
    unquoted path with no embedded spaces (`C:\\dir\\mc2.exe arg ...`). Returns
    '' when no token can be isolated. This lets the CommandLine fallback in
    _same_path_mc2 do an EXACT exe-path comparison instead of a substring test
    (which made `mc2-win64-v0.4` spuriously match inside `mc2-win64-v0.4c`)."""
    if not cmd:
        return ""
    s = cmd.strip()
    if not s:
        return ""
    if s[0] in ('"', "'"):
        q = s[0]
        end = s.find(q, 1)
        return s[1:end] if end != -1 else ""
    # Unquoted: the exe is the token up to the first whitespace. Our deploy
    # paths contain no spaces; a space-bearing unquoted path is unrecoverable
    # and correctly yields a non-matching token (treated as foreign).
    return s.split(None, 1)[0]


def _same_path_mc2(procs: list[tuple[int, str, str]],
                   target_exe) -> list[tuple[int, str]]:
    """PURE filter: given (pid, exe_path, cmd) tuples, return only those PIDs
    whose exe was launched from OUR target_exe path.

    Normalizes both sides (resolve -> forward-slash -> casefold). For PIDs with
    an empty ExecutablePath (access-denied), reconstructs the exe path from the
    CommandLine (_exe_from_cmdline) and EXACT-matches it against the target exe.
    No substring/dir-prefix test: a `mc2-win64-v0.4` target must NOT block a
    running `mc2-win64-v0.4c` instance — only the SAME deploy exe blocks.
    If a null-path PID yields no usable CommandLine exe token, it is treated as
    FOREIGN (NOT blocked) -- we never block on an unknown process.
    Foreign mc2.exe (a different deploy path) are never returned.

    Takes the process list as an argument so it can be unit-tested with
    synthetic inputs without launching anything."""
    tgt = _norm_path(str(target_exe))
    matched = []
    for pid, path, cmd in procs:
        npath = _norm_path(path)
        if npath:
            if npath == tgt:
                matched.append((pid, path))
            continue
        # ExecutablePath empty -> reconstruct the exe path from the CommandLine
        # and EXACT-match it. No substring/dir-prefix test, so a v0.4 target
        # never blocks a running v0.4c instance. Only the same deploy exe blocks.
        ncmd_exe = _norm_path(_exe_from_cmdline(cmd))
        if ncmd_exe and ncmd_exe == tgt:
            matched.append((pid, cmd))
        # else: different deploy path / no usable hint -> FOREIGN (not blocked).
    return matched


def _wait_same_install_exit(target_exe, enum_fn=None, sleep_fn=time.sleep, clock_fn=time.monotonic,
                            bound_s=None, poll_s=2.0) -> list[tuple[int, str]]:
    """Wait (bounded) for mc2.exe processes of OUR install to exit; return those still alive.

    The previous row of the same merge/lane (same install, lease already released) can still be tearing its game
    down when the next row starts; that is not a collision, so it gets a grace window instead of an immediate
    exit 4. Foreign installs never come through here (the host game lease serializes them). The window is
    MC2_SMOKE_SAMEPATH_WAIT_S (default 600 s); after it the caller refuses as before."""
    if bound_s is None:
        try:
            bound_s = float(os.environ.get("MC2_SMOKE_SAMEPATH_WAIT_S", "600"))
        except ValueError:
            bound_s = 600.0
    enum_fn = enum_fn or _enum_mc2_processes
    deadline = clock_fn() + bound_s
    while True:
        alive = _same_path_mc2(enum_fn(), target_exe)
        if not alive or clock_fn() >= deadline:
            return alive
        sleep_fn(poll_s)


def _running_mc2(target_exe: Path) -> list[tuple[int, str]]:
    """PIDs of mc2.exe instances launched from OUR target exe path.
    Thin wrapper = filter(enum()). Path-discrimination lives in _same_path_mc2."""
    return _same_path_mc2(_enum_mc2_processes(), target_exe)


def _lane_lock_token(lease_folder: str | None, exe_path: str,
                     short_name_fn) -> str:
    """PURE: derive the filesystem-safe lane token used to name the per-lane
    smoke.<token>.lock file (SMOKE-LATENCY-WINS-1 win #2).

    lease_folder: the folder path we hold a lease on, or None (no lease --
      --no-lease or lease system unavailable).
    exe_path: args.exe (used as the fallback lane identity when there's no
      lease, so two --no-lease invocations pointed at the SAME exe still
      serialize against each other).
    short_name_fn: deploy_lease._short_name (injected so this can be unit
      tested without importing the real deploy_lease module's DEPLOY_FOLDERS
      global state).

    Two invocations resolving to the SAME lane token must serialize (same
    lock file); two resolving to DIFFERENT tokens must run concurrently
    (different lock files). Sanitizes to [A-Za-z0-9_-] so short names
    containing '.' (e.g. "0.4") or an arbitrary directory name can't break
    the lock filename.
    """
    if lease_folder is not None:
        lane_key = short_name_fn(lease_folder)
    else:
        lane_key = Path(exe_path).resolve().parent.name or "default"
    return "".join(c if c.isalnum() or c in "-_" else "_" for c in lane_key)


def _menu_canary_refusal() -> str | None:
    """The canary replays Escape/Enter keystrokes as global input to the foreground window."""
    if nofocus.allow_foreground():
        return None
    return ("the menu canary sends synthetic keystrokes to whatever window has focus, which in an agent "
            "session is the owner's. It runs only in a user-present session: set "
            "MC2_HARNESS_ALLOW_FOREGROUND=1.")


def _run_menu_canary(exe: Path, script_path: Path, artifact_dir: Path,
                     keep_logs: bool, settle_s: int) -> int:
    why = _menu_canary_refusal()
    if why:
        print(f"[runner] ERROR: {why}", file=sys.stderr)
        return 5
    env = os.environ.copy()
    for var in ["MC2_SMOKE_MODE", "MC2_HEARTBEAT", "MC2_SMOKE_SEED"]:
        env.pop(var, None)
    env["MC2_MENU_CANARY_SKIP_INTRO"] = "1"
    # The MC2_SMOKE_MODE pop above is deliberate (the canary must exercise the
    # real menu path), but it also drops the engine-side cursor/activation
    # suppression that smoke mode implies. nofocus.apply_env re-adds
    # MC2_NO_CURSOR_GRAB=1, which is what actually stops SDL from activating
    # its window; the STARTUPINFO only covers the early-boot/console window.
    exe_dir = str(exe.resolve().parent)
    proc = nofocus.spawn(
        [str(exe)],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
        cwd=exe_dir,
        env=env,
    )

    start_wall = time.monotonic()
    time.sleep(1.0)
    exited_before_replay = proc.poll() is not None
    auto = subprocess.run(
        [sys.executable, str(GAME_AUTO), "script", str(script_path)],
        text=True,
        capture_output=True,
        cwd=str(ROOT),
        **nofocus.hidden_kwargs()
    )
    replay_elapsed_s = time.monotonic() - start_wall
    time.sleep(max(0, settle_s))

    game_alive = proc.poll() is None
    if game_alive:
        try:
            proc.wait(timeout=max(1, settle_s))
        except subprocess.TimeoutExpired:
            proc.kill()
    try:
        stdout, _ = proc.communicate(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        stdout, _ = proc.communicate(timeout=2)
    exit_code = proc.returncode
    lowered = (stdout or "").lower()
    clean_exit = "[exit] gos_terminateapplication called" in lowered
    crashy = any(token in lowered for token in [
        "unhandled exception",
        "fatal error",
        "access violation",
        "stack overflow",
        "abort",
        "assert",
    ])
    early_exit = exit_code == 0 and replay_elapsed_s > 0 and not game_alive and exited_before_replay
    passed = (
        auto.returncode == 0
        and clean_exit
        and not crashy
        and exit_code == 0
        and not early_exit
    )

    md = [
        "# Menu Canary",
        "",
        f"- script: `{script_path.name}`",
        f"- replay_exit: `{auto.returncode}`",
        f"- replay_elapsed_s: `{replay_elapsed_s:.2f}`",
        f"- exited_before_replay: `{str(exited_before_replay).lower()}`",
        f"- game_alive_after_replay: `{str(game_alive).lower()}`",
        f"- game_exit_code: `{exit_code}`",
        f"- clean_exit_marker: `{str(clean_exit).lower()}`",
        f"- crash_signature: `{str(crashy).lower()}`",
        f"- early_exit: `{str(early_exit).lower()}`",
        f"- result: `{'PASS' if passed else 'FAIL'}`",
    ]
    report_text = "\n".join(md) + "\n"
    (artifact_dir / "menu_canary_report.md").write_text(report_text, encoding="utf-8")
    if keep_logs or not passed:
        (artifact_dir / "menu_canary_game.log").write_text(stdout or "", encoding="utf-8", errors="replace")
        (artifact_dir / "menu_canary_replay.log").write_text(
            (auto.stdout or "") + ("\n" if auto.stdout and auto.stderr else "") + (auto.stderr or ""),
            encoding="utf-8",
            errors="replace",
        )
    sys.stdout.buffer.write(report_text.encode("utf-8"))
    sys.stdout.buffer.flush()
    return 0 if passed else 1


def _modmission_env_guard(e, deploy_dir: Path, caller_env: dict) -> tuple[bool, dict, str]:
    """SMOKE-MODMISSION-ENV-GUARDS-1: pre-launch guard for mod missions.

    Returns (ok, env_overrides, error_msg).
      ok=True  -> safe to launch; env_overrides must be merged into env_extra.
      ok=False -> do NOT launch; error_msg is the single-line error to print.

    Guards applied (only when e.mod is non-empty):
      G1 AUTO-SET: Set MC2_ACTIVE_MOD/MC2_MOD_DEPS from manifest.  If caller
         already set them and they DISAGREE, prefer manifest and log a warning.
      G2 VALIDATE: mods/<mod>/data/missions/<stem>.fit must exist in deploy dir.
         Also checks each dep dir exists; warns if absent.
      G3 STALE-CACHE: Deletes mods/<mod>/.modindex-cache (and each dep's) in
         deploy dir before launch to prevent the copied-deploy path staleness class.
    """
    if not e.mod:
        return True, {}, ""

    # Imported campaign IDs depend on content, not legacy manifest folder names.
    # Resolve an explicit caller selection only when the import receipt owns this FIT.
    selected = caller_env.get("MC2_ACTIVE_MOD", "")
    if selected and selected != e.mod and Path(selected).name == selected:
        imported = deploy_dir / "mods" / selected
        receipt = imported / ".campaign-import.json"
        if receipt.is_file():
            try:
                saved = json.loads(receipt.read_text())
                metadata = json.loads((imported / "mod.json").read_text())
                rel = f"data/missions/{e.stem}.fit"
                import hashlib
                owned = saved["files"]
                if (hashlib.sha256((imported / rel).read_bytes()).hexdigest() == owned.get(rel)
                        and hashlib.sha256((imported / "mod.json").read_bytes()).hexdigest() == owned.get("mod.json")
                        and metadata["id"] == selected):
                    from dataclasses import replace
                    e = replace(e, mod=selected, deps=",".join(metadata["dependencies"]))
                    print(f"[runner] [ENV-GUARD] resolved imported campaign {selected} for {e.stem}", file=sys.stderr)
            except (OSError, ValueError, KeyError, TypeError):
                return False, {}, f"[runner] [ENV-GUARD] invalid imported campaign receipt: {receipt}"
        elif not (deploy_dir / "mods" / e.mod).is_dir() and (imported / f"data/missions/{e.stem}.fit").is_file():
            # A release install ships campaigns under their content IDs without import receipts, so the catalog's dev
            # folder name (cfv2_* -> MCO-ClanEagle) is absent there; the caller's mod that carries this FIT stands in.
            try:
                metadata = json.loads((imported / "mod.json").read_text())
                if metadata["id"] == selected:
                    from dataclasses import replace
                    e = replace(e, mod=selected, deps=",".join(metadata.get("dependencies", [])))
                    print(f"[runner] [ENV-GUARD] resolved released campaign {selected} for {e.stem}", file=sys.stderr)
            except (OSError, ValueError, KeyError, TypeError):
                pass  # G2 below reports the missing catalog mod

    env_overrides: dict = {}
    # G1: auto-set MC2_ACTIVE_MOD
    caller_mod = caller_env.get("MC2_ACTIVE_MOD", "")
    if caller_mod and caller_mod != e.mod:
        print(f"[runner] [ENV-GUARD] WARNING: caller MC2_ACTIVE_MOD={caller_mod!r} "
              f"disagrees with manifest mod={e.mod!r} for mission {e.stem!r} — "
              f"using manifest value", file=sys.stderr)
    env_overrides["MC2_ACTIVE_MOD"] = e.mod

    # G1: auto-set MC2_MOD_DEPS
    deps_list = [d.strip() for d in e.deps.split(",") if d.strip()] if e.deps else []
    if deps_list:
        caller_deps = caller_env.get("MC2_MOD_DEPS", "")
        manifest_deps = ",".join(deps_list)
        if caller_deps and caller_deps != manifest_deps:
            print(f"[runner] [ENV-GUARD] WARNING: caller MC2_MOD_DEPS={caller_deps!r} "
                  f"disagrees with manifest deps={manifest_deps!r} for mission "
                  f"{e.stem!r} — using manifest value", file=sys.stderr)
        env_overrides["MC2_MOD_DEPS"] = manifest_deps

    # G2: validate mod dir + .fit file exist in deploy
    mod_dir = deploy_dir / "mods" / e.mod
    if not mod_dir.is_dir():
        msg = (f"[runner] [ENV-GUARD] mod dir not found: {mod_dir} for mod={e.mod!r} "
               f"(deploy={deploy_dir}) — check deploy/mod, NOT a code crash")
        return False, {}, msg

    fit_path = mod_dir / "data" / "missions" / f"{e.stem}.fit"
    if not fit_path.is_file():
        msg = (f"[runner] [ENV-GUARD] mission '{e.stem}' not found at {fit_path} "
               f"for mod={e.mod!r} (deploy={deploy_dir}) — check deploy/mod, NOT a code crash")
        return False, {}, msg

    # G2: check dep dirs exist (warn only — a missing compat may still boot)
    for dep in deps_list:
        dep_dir = deploy_dir / "mods" / dep
        if not dep_dir.is_dir():
            print(f"[runner] [ENV-GUARD] WARNING: compat dep dir missing: {dep_dir} "
                  f"for mod={e.mod!r} — mission may fail to load ABL/pak resources",
                  file=sys.stderr)

    # G3: clear stale .modindex-cache for mod + each dep
    all_mods_to_clear = [e.mod] + deps_list
    for mod_name in all_mods_to_clear:
        cache_path = deploy_dir / "mods" / mod_name / ".modindex-cache"
        try:
            if cache_path.exists():
                cache_path.unlink()
                print(f"[runner] [ENV-GUARD] cleared stale .modindex-cache for {mod_name}",
                      file=sys.stderr)
        except Exception as _exc:
            print(f"[runner] [ENV-GUARD] WARNING: could not clear .modindex-cache "
                  f"for {mod_name}: {_exc}", file=sys.stderr)

    return True, env_overrides, ""


def select_missions(entries, missions):
    """Resolve --mission names against manifest entries.

    Returns (selected, unknown): selected preserves manifest order and
    drops skip-tier entries and duplicates; unknown is the sorted list of
    requested names that matched no non-skip manifest entry.
    """
    wanted = set(missions)
    selected = []
    seen = set()
    for e in entries:
        if e.tier == "skip" or e.stem not in wanted or e.stem in seen:
            continue
        selected.append(e)
        seen.add(e.stem)
    unknown = sorted(wanted - seen)
    return selected, unknown


# Owner rule (game runs are about 15 s of in-mission time): a run with no --duration and no tier-declared duration gets this.
DEFAULT_DURATION_S = 15
# Front-end videos, menu and mission load share this budget. owner 12-17 12:25: minute-scale, stays 300 s (> 1.25x the worst completed
# via-menu run in W135-queue.txt: COLD 30.1 s; the 207 s rows were timeouts, not completions).
VIA_MENU_TIMEOUT_S = 300
# owner 12-17: load-tolerant (worst seen: 12 s main-thread stalls and 5.8 s load gaps on a loaded PC): 5x the old 120 s grace / 60 s load
# heartbeat, 2x the worst 12 s stall for the play heartbeat (was 3 s). A game that never ends is still killed at duration + grace.
SMOKE_GRACE_S = 600
HEARTBEAT_LOAD_S = 300
HEARTBEAT_PLAY_S = 30
# A freshly deployed exe rebuilds the model cache on its first launch (~85 s measured 2026-10-27): the load cap gets this much extra once.
COLD_CACHE_EXTRA_GRACE_S = 120


def gpu_routing_failure(headless, env, visible, devices, stdout_text):
    """The GPU-routing failure text for one run, or None. --headless opens no GPU device, so there is no device line to route (W133 --sim:
    the routing HARD FAIL turned every headless determinism row red; sim_determinism.headless_exit_ok refuses any HARD FAIL line)."""
    if headless:
        return None
    return nofocus.gpu_mismatch(env, visible, devices, stdout_text)


def cold_cache_extra_grace(exe, extra=COLD_CACHE_EXTRA_GRACE_S):
    """Extra load grace (s) when this exe has not been launched by the harness since it was deployed; records the launch."""
    exe = Path(exe)
    marker = exe.parent / ".smoke_warm"
    try:
        st = exe.stat()
        stamp = f"{st.st_size}:{st.st_mtime_ns}"
        cold = not marker.is_file() or marker.read_text().strip() != stamp
        if cold:
            marker.write_text(stamp)
    except OSError:
        return 0
    if cold:
        print(f"[runner] first launch of this exe since deploy: load grace +{extra}s for the model cache rebuild")
    return extra if cold else 0


def _acquire_lane_lock(lock_path: Path, pid_alive=None) -> str | None:
    """Take the lane lock. None = acquired; else the holder (pid text, or 'unknown') and the lock is left alone.

    A holder is replaced only when its pid was read AND proved dead. An unreadable lock or a liveness probe that
    raises is treated as live (fail closed): deleting a live runner's lock lets two runs share one install.
    """
    pid_alive = pid_alive or proc.pid_alive
    try:
        handle = open(lock_path, "x")
    except FileExistsError:
        try:
            holder = lock_path.read_text().strip()
            if pid_alive(int(holder)):
                return holder
        except Exception:
            return "unknown"
        lock_path.unlink(missing_ok=True)
        handle = open(lock_path, "x")
    handle.write(str(os.getpid()))
    handle.flush()
    atexit.register(lambda: lock_path.unlink(missing_ok=True))
    return None


# Gate -> dotted counter path in latest_render_state.json["frame_graph"]; the counter must be > 0 to prove the gate did work.
_REQUIRE_GATE_COUNTERS: dict[str, str] = {
    "MC2_FRAMEGRAPH_DRYRUN": "frame_graph_dryrun.frames",
}


def _render_state_dir(exe: str) -> Path:
    override = os.environ.get("MC2_DEBUG_STATE_DUMP_DIR", "")
    return Path(override) if override else Path(exe).resolve().parent / "debug_state"


def _require_gate_failures(gates, state_dir: Path, started_at: float) -> list[str]:
    """--require-gate for ONE child: the dump must be written by that child (not before `started_at`) and carry its counter."""
    latest = state_dir / "latest_render_state.json"
    try:
        dump = json.loads(latest.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        return [f"{latest} unreadable ({error}); set MC2_DEBUG_STATE_DUMP=1"]
    failures: list[str] = []
    written = dump.get("written_at_epoch")
    if not isinstance(written, (int, float)) or written < started_at:
        failures.append(f"stale dump: written_at_epoch={written!r} is before this child started ({started_at:.0f})")
    if not dump.get("session_id"):
        failures.append("dump has no session_id")
    if failures:
        return failures
    frame_graph = dump.get("frame_graph", {})
    for gate in gates:
        path = _REQUIRE_GATE_COUNTERS.get(gate)
        if path is None:
            print(f"[runner] [REQUIRE_GATE] WARNING: {gate} has no known proof-counter in "
                  f"_REQUIRE_GATE_COUNTERS; add it to scripts/run_smoke.py.", file=sys.stderr)
            continue
        value: object = frame_graph
        for part in path.split("."):
            value = value.get(part, 0) if isinstance(value, dict) else 0
        try:
            count = int(value) if value else 0
        except (TypeError, ValueError):
            count = 0
        if count <= 0:
            failures.append(f"--require-gate {gate} but its dump counter frame_graph.{path}={count} "
                            f"(var did not reach child or did nothing)")
        else:
            print(f"[runner] [REQUIRE_GATE] {gate}: frame_graph.{path}={count} -- PASS", file=sys.stderr)
    return failures


def _late_run_failures(*, veg_active: bool, veg_failures, order_active: bool, order_failures,
                       gate_failures, diag_failure: str) -> list[str]:
    """Run-level failures from the checks that used to run after the reports were written."""
    out: list[str] = []
    if veg_active and veg_failures:
        out.append("VEG-SMOKE-FLOOR: " + "; ".join(veg_failures))
    if order_active and order_failures:
        out.append("ORDER-LIVENESS: " + "; ".join(order_failures))
    if gate_failures:
        out.append("REQUIRE_GATE: " + "; ".join(gate_failures))
    if diag_failure:
        out.append("DIAG_STATE: " + diag_failure)
    return out


def _report_asset_parity(args) -> None:
    # ASSET-PARITY-1: log the install's data/assets/*.fst parity with v0.4 so a capture or smoke run names its
    # asset state. deploy_payload syncs it; a drift here is reported, never hidden (run_smoke does not refuse).
    try:
        import asset_parity as _asset_parity
        _drift = _asset_parity.capture_drift(Path(args.exe).resolve().parent)
        if _drift is None:
            print(f"{_asset_parity.PREFIX} SKIPPED exe={args.exe} (exempt install or no v0.4 reference on this host)",
                  file=sys.stderr, flush=True)
        else:
            print(_asset_parity.verdict_line(_drift, _asset_parity.default_ref()), file=sys.stderr, flush=True)
            for _ln in ([] if _drift.ok else _asset_parity.detail_lines(
                    _drift, Path(args.exe).resolve().parent, _asset_parity.default_ref())):
                print(_ln, file=sys.stderr, flush=True)
    except Exception as _ap_exc:  # advisory here: deploy and the capture tools are the enforcers
        print(f"[ASSET_PARITY] SKIPPED ({_ap_exc})", file=sys.stderr, flush=True)


# ----- Deploy-coherence verify (preflight) ---------------------------
# The target dir run_smoke would launch from = parent of --exe. We call
# deploy_payload.py --verify-only against THAT dir, reusing its sha256
# reconciliation (no hashing reimplemented here). This block runs BEFORE
# the concurrency lock / mission setup, so --verify-only takes no lock,
# launches nothing, and writes nothing into the smoke artifact tree.
def _run_verify(args, strict: bool) -> int:
    verify_target = str(Path(args.exe).resolve().parent)
    cmd = [sys.executable, str(ROOT / "scripts" / "deploy_payload.py"),
           verify_target, "--verify-only"]
    if strict:
        cmd.append("--strict")
    print(f"[runner] [VERIFY] reconciling deploy target {verify_target} "
          f"(strict={str(strict).lower()})", file=sys.stderr)
    try:
        _v = subprocess.run(cmd, capture_output=True, text=True, timeout=300, **nofocus.hidden_kwargs())
    except Exception as _ve:
        print(f"[runner] [VERIFY] check error: {_ve}", file=sys.stderr)
        return 2
    for _line in ((_v.stdout or "") + (_v.stderr or "")).splitlines():
        if _line.strip():
            print(f"[runner] [VERIFY] {_line}", file=sys.stderr)
    # deploy_payload.py exit codes: 0 = clean OR advisory-clean (no
    # manifest / drift-without-strict); nonzero = hard mismatch under
    # --strict or bad config (we surface as 1).
    return 0 if _v.returncode == 0 else 1


def _check_install(args) -> None:
    """The checks of the install itself; an install that may not be tested ends the run (SystemExit)."""
    if args.verify_preflight:
        # Strict gate: verify must pass, else abort BEFORE any lock/mission.
        # On pass, fall through to the byte-identical normal smoke path.
        rc = _run_verify(args, strict=True)
        if rc != 0:
            print("[runner] [VERIFY] --verify-preflight gate FAILED; not "
                  "launching smoke.", file=sys.stderr)
            sys.exit(1)
        print("[runner] [VERIFY] --verify-preflight gate PASSED; proceeding "
              "to normal smoke.", file=sys.stderr)

    # DEPLOY-LANE-GUARD-1: opt-in pre-smoke lane guard (--guard). Default OFF ->
    # this whole block is skipped and behavior is byte-identical to before. When
    # on, it shells scripts/check-deploy-target.py; advisory unless --guard-fatal.
    if args.guard:
        try:
            _gsha = console_child.run_console(subprocess.run, ["git", "-C", str(ROOT), "rev-parse", "HEAD"],
                                   capture_output=True, text=True, timeout=10)
            _gexp = _gsha.stdout.strip() if _gsha.returncode == 0 else None
            _gbr = console_child.run_console(subprocess.run, ["git", "-C", str(ROOT), "rev-parse",
                                   "--abbrev-ref", "HEAD"],
                                  capture_output=True, text=True, timeout=10)
            _gbranch = _gbr.stdout.strip() if _gbr.returncode == 0 else None
            _gcmd = [sys.executable,
                     str(ROOT / "scripts" / "check-deploy-target.py"),
                     str(Path(args.exe).resolve().parent),
                     "--exe-name", Path(args.exe).name]
            if _gexp:
                _gcmd += ["--expected-sha", _gexp]
            if _gbranch:
                _gcmd += ["--branch", _gbranch]
            _g = subprocess.run(_gcmd, capture_output=True, text=True, timeout=60, **nofocus.hidden_kwargs())
            for _line in ((_g.stdout or "") + (_g.stderr or "")).splitlines():
                if _line.strip():
                    print(f"[runner] {_line}", file=sys.stderr)
            if _g.returncode != 0:
                if args.guard_fatal:
                    print("[runner] [DEPLOY_GUARD] HARD FAIL (--guard-fatal): "
                          f"guard exit {_g.returncode}; not launching smoke.",
                          file=sys.stderr)
                    sys.exit(2)
                print("[runner] [DEPLOY_GUARD] ADVISORY: non-OK verdict "
                      f"(exit {_g.returncode}); continuing (no --guard-fatal).",
                      file=sys.stderr)
        except SystemExit:
            raise
        except Exception as _ge:
            print(f"[runner] [DEPLOY_GUARD] check skipped: {_ge}", file=sys.stderr)

    # SMOKE-LATENCY-WINS-1 win #4: amortize the coherence + BOM preflights.
    # Both re-hash/re-read the full deploy manifest / shader tree every
    # invocation even though neither can change between two back-to-back
    # `run_smoke` calls unless the deploy dir or worktree HEAD actually
    # changed. Cache their (stdout, stderr, returncode) keyed on a cheap
    # fingerprint (HEAD sha + manifest mtime/size + shader dir count/max-mtime;
    # see scripts/smoke_lib/preflight_cache.py). A hit replays the prior
    # output verbatim and skips both subprocesses; a miss (or
    # --skip-preflight-cache) re-runs them and refreshes the cache. Purely an
    # advisory-tier latency win -- BOM-check's hard sys.exit(2) on FAIL still
    # fires identically whether the result came from cache or a fresh run.
    from scripts.smoke_lib import preflight_cache as _pfcache
    _pfcache_path = Path(args.exe).resolve().parent / ".preflight_cache.json"
    _pfcache_fp = None
    _pfcache_hit = None
    if not args.skip_preflight_cache:
        try:
            _pfcache_fp = _pfcache.compute_fingerprint(
                Path(args.exe).resolve().parent, ROOT)
            _pfcache_hit = _pfcache.check_cache_hit(_pfcache_path, _pfcache_fp)
        except Exception as _pce:
            print(f"[runner] [PREFLIGHT-CACHE] lookup skipped: {_pce}",
                  file=sys.stderr)

    if _pfcache_hit is not None:
        print("[runner] [PREFLIGHT-CACHE] HIT -- deploy manifest + shader tree "
              "+ HEAD unchanged since last cached run; replaying coherence/BOM "
              "results (pass --skip-preflight-cache to force a fresh check).",
              file=sys.stderr)
        _coh_out = _pfcache_hit.get("coherence", {})
        for _line in (_coh_out.get("text") or "").splitlines():
            if _line.strip():
                print(f"[runner] {_line}", file=sys.stderr)
        _bom_out = _pfcache_hit.get("bom", {})
        for _line in (_bom_out.get("text") or "").splitlines():
            if _line.strip():
                print(f"[runner] [BOM-CHECK] {_line}", file=sys.stderr)
        if _bom_out.get("returncode", 0) != 0:
            print("[runner] [BOM-CHECK] FATAL (cached): BOM detected in shader "
                  "source(s). Run `py -3 scripts/check_shader_bom.py --fix` "
                  "to strip.", file=sys.stderr)
            sys.exit(2)
    else:
        # Deploy-coherence advisory (scripts/check-deploy-coherence.py): detects
        # a stale deployed exe (fix built but never copied to the run dir).
        # STRICTLY advisory: never changes verdict, exit code, or gate behavior.
        _coh_text = ""
        try:
            _coh = subprocess.run(
                [sys.executable, str(ROOT / "scripts" / "check-deploy-coherence.py"),
                 str(Path(args.exe).resolve().parent), "--worktree", str(ROOT)],
                capture_output=True, text=True, timeout=30,
                **nofocus.hidden_kwargs())
            _coh_text = (_coh.stdout or "") + (_coh.stderr or "")
            for _line in _coh_text.splitlines():
                if _line.strip():
                    print(f"[runner] {_line}", file=sys.stderr)
        except Exception as _e:
            print(f"[runner] [DEPLOY_COHERENCE] check skipped: {_e}", file=sys.stderr)

        # Shader BOM preflight: UTF-8 BOM in any shader = silent compile death
        # (driver reports "unexpected token '€'" with no file name). Hard-fail
        # so a BOM-infected deploy never silently passes the smoke gate.
        _bom_text = ""
        _bom_rc = 0
        try:
            _bom = subprocess.run(
                [sys.executable, str(ROOT / "scripts" / "check_shader_bom.py")],
                capture_output=True, text=True, timeout=15,
                **nofocus.hidden_kwargs())
            _bom_text = (_bom.stdout or "") + (_bom.stderr or "")
            _bom_rc = _bom.returncode
            for _line in _bom_text.splitlines():
                if _line.strip():
                    print(f"[runner] [BOM-CHECK] {_line}", file=sys.stderr)
            if _bom_rc != 0:
                print("[runner] [BOM-CHECK] FATAL: BOM detected in shader source(s). "
                      "Run `py -3 scripts/check_shader_bom.py --fix` to strip.",
                      file=sys.stderr)
                sys.exit(2)
        except Exception as _e:
            print(f"[runner] [BOM-CHECK] check skipped: {_e}", file=sys.stderr)
        finally:
            # Cache even a BOM-FAIL result: a real BOM defect stays cached as a
            # fail until the shader tree's fingerprint changes (e.g. --fix
            # strips it, which changes shaders_fingerprint), so a cache HIT can
            # never mask a genuine, still-present BOM defect.
            if _pfcache_fp is not None:
                try:
                    _pfcache.save_cache(_pfcache_path, _pfcache_fp, {
                        "coherence": {"text": _coh_text},
                        "bom": {"text": _bom_text, "returncode": _bom_rc},
                    })
                except Exception as _pse:
                    print(f"[runner] [PREFLIGHT-CACHE] save skipped: {_pse}",
                          file=sys.stderr)

    # HARD STOP on an incoherent install (exe sha != shaders/data sha). The advisory above warned and carried on; a stale-shader
    # install then produced a day of bad measurements and a crash. Runs outside the preflight cache so a hit cannot hide it.
    # MC2_ALLOW_INCOHERENT_DEPLOY=1 overrides (logged); see scripts/deploy_coherence_gate.py.
    if args.exe and Path(args.exe).stem != "mc2_toy_scene":
        from scripts import deploy_coherence_gate as _dcg
        _dcg.enforce(Path(args.exe).resolve().parent, "run_smoke", Path(args.exe).name)


def _check_staleness(args) -> None:
    # SMOKE-FINGERPRINT-FULL-COVERAGE-1: the exe fingerprint only covers the exe
    # sha; a STALE shader or PDB in the deploy target (NaN frame -> fake green)
    # is invisible unless --verify-preflight is passed. Surface deployed-tree
    # drift (stale/missing shaders/PDB/exe vs .deployed_manifest.csv) on EVERY
    # run. Advisory by default (other sessions legitimately smoke partial trees);
    # MC2_SMOKE_REQUIRE_FRESH=1 gates it to a hard pre-mission abort. Reuses
    # deploy_payload.staleness_report (single-source sha256 — no reimplemented
    # hashing). It trusts a row's recorded dest_mtime_ns stamp (size + mtime_ns the
    # file had when the deploy hashed it) and sha256-hashes only rows whose stamp is
    # absent or changed; merge_gate and --verify-only hash every file.
    #
    # SMOKE-LATENCY-WINS-1 win #4 scope note: this check is deliberately NOT
    # cached by preflight_cache (unlike coherence/BOM above): it is an in-process
    # call with a live hard-fail path (MC2_SMOKE_REQUIRE_FRESH=1 -> sys.exit(7)),
    # and the stamp comparison is its own cache, so it stays cheap and re-evaluates
    # the install as it is on disk right now.
    _fresh_require = os.environ.get("MC2_SMOKE_REQUIRE_FRESH") == "1"
    try:
        from scripts import deploy_payload as _dp
        _stale = _dp.staleness_report(str(Path(args.exe).resolve().parent))
    except Exception as _exc:  # noqa: BLE001
        _stale = None
        print(f"[DEPLOY_STALENESS] check skipped: {_exc}", file=sys.stderr)
    if _stale is not None:
        if not _stale["has_manifest"]:
            print("[DEPLOY_STALENESS] ADVISORY: no .deployed_manifest.csv — "
                  "cannot verify shader/PDB freshness", file=sys.stderr)
        elif not _stale["version_ok"]:
            print("[DEPLOY_STALENESS] ADVISORY: unrecognized manifest version",
                  file=sys.stderr)
        elif _stale["stale"] or _stale["missing"]:
            print(f"[DEPLOY_STALENESS] {'FAIL' if _fresh_require else 'WARNING'}: "
                  f"{len(_stale['stale'])} stale, {len(_stale['missing'])} missing "
                  f"vs manifest (src_commit={_stale['src_commit']})", file=sys.stderr)
            for r in (_stale["stale"] + _stale["missing"])[:20]:
                tag = "STALE" if r in _stale["stale"] else "MISSING"
                print(f"[DEPLOY_STALENESS]   {tag}: {r}", file=sys.stderr)
            if _fresh_require:
                print("[runner] MC2_SMOKE_REQUIRE_FRESH=1: deployed tree drifted "
                      "from manifest — aborting before missions", file=sys.stderr)
                sys.exit(7)
        else:
            print(f"[DEPLOY_STALENESS] OK: {_stale['ok']} files match manifest "
                  f"(src_commit={_stale['src_commit']})", file=sys.stderr)


RC_REFUSED = 9   # stopped before joining the line by a full disk (an install check keeps its own exit code)
RC_VOID = 8   # the install changed during the run, or the card was taken from it: no verdict, run it again (0 and 1 are the verdicts)
FOLDER_GRACE_S = 10.0   # a run that has the card waits this long for its install folder (the run before it writes its report), then gives the card back


def _check_key(args, stamp) -> str | None:
    """None = this check is not shared with other runs. HEAD and the switches the checks read are part of the key."""
    if not os.environ.get(_install_seal.CHECKED_ENV):
        return None
    head = console_child.run_console(subprocess.run, ["git", "-C", str(ROOT), "rev-parse", "HEAD"], capture_output=True, text=True)
    menus = bool(args.menu_canary or args.play_campaign or args.menu_shot or args.via_menu)
    return None if head.returncode else _install_seal.check_key(
        stamp, str(Path(args.exe).resolve()), head.stdout.strip(), args.verify_preflight, args.strict, args.guard, args.guard_fatal,
        args.skip_preflight_cache, menus, os.environ.get("MC2_SMOKE_REQUIRE_FRESH"), os.environ.get("MC2_ALLOW_INCOHERENT_DEPLOY"))


def _check_before_queue(args, deploy_lease) -> dict | None:
    """Check the install before joining the line, with no lock and no card held -> the stamp the checks hold for.

    None = the checks prove nothing and run again under the card, as they did before the launch queue: a deploy was running, or a check refused an
    install that another process holds or changed meanwhile. A refusal of an install nobody touched ends the run here (SystemExit).
    A folder that a deploy holds is not read at all: Windows lets nobody replace a file that is being read. (Another run holding it only reads it.)"""
    install, exe_name = Path(args.exe).resolve().parent, Path(args.exe).name
    if deploy_lease is not None and deploy_lease.held_by_deploy(str(install)):
        print("[launch-queue] a deploy holds the install; it is checked under the card", file=sys.stderr, flush=True)
        return None
    before = _install_seal.take(install, exe_name)
    if before is None or before["marker"] is not None:
        print("[launch-queue] a deploy is running or the install cannot be read; it is checked under the card", file=sys.stderr, flush=True)
        return None
    key = _check_key(args, before)
    first = _install_seal.recall_check(key)
    if first:
        print(f"[launch-queue] the install passed these checks at {first['at']} (pid {first['pid']}, stamp {_install_seal.seal_id(before)}) and has not "
              "changed; not checked twice", file=sys.stderr, flush=True)
        return before
    busy = deploy_lease is not None and deploy_lease.held_by_other(str(install))
    try:
        _report_asset_parity(args)
        _check_install(args)
        if not (args.menu_canary or args.play_campaign or args.menu_shot or args.via_menu):
            _check_staleness(args)
    except SystemExit as exc:
        if (busy or (deploy_lease is not None and deploy_lease.held_by_other(str(install)))
                or not _install_seal.same(before, _install_seal.take(install, exe_name))):
            print("[launch-queue] another process holds or changed the install during that check; it is checked again under the card", file=sys.stderr, flush=True)
            return None
        print(f"[launch-queue] REFUSED before joining the line (exit {exc.code}): the lines above name the reason and the fix", file=sys.stderr, flush=True)
        raise
    if key and _install_seal.same(before, _install_seal.take(install, exe_name)):
        _install_seal.remember_check(key)
    return before


def main():
    from smoke_lib import keep_awake as _keep_awake
    _keep_awake.keep_display_on()   # no screensaver/display sleep may arm during the run (it stalls every present)
    ap = argparse.ArgumentParser()
    ap.add_argument("--play-campaign", help="drive real objectives and logistics; evidence under MC2_SMOKE_ARTIFACT_ROOT")
    ap.add_argument("--tier", choices=["tier1", "tier2", "tier3", "resolution"])
    ap.add_argument("--mission", action="append", default=[])
    ap.add_argument("--identity-commanders", action="store_true",
                    help="launch with the logistics identity commandersToLoad table (mc10 load crash repro)")
    ap.add_argument("--objective-logistics", action="store_true",
                    help="initialize and settle logistics for the objectives_e6e fixtures")
    ap.add_argument("--allow-any-mission", action="store_true",
                    help="allow --mission stems not present in "
                         "tests/smoke/smoke_missions.txt, as long as a matching "
                         "<stem>.fit or <stem>.pak exists under the resolved "
                         "deploy's data/missions dir. Prints a WARNING per "
                         "auto-accepted stem. Default (no flag) behavior is "
                         "unchanged: unknown stems still hard-error (exit 2).")
    ap.add_argument("--menu-canary", action="store_true")
    ap.add_argument("--via-menu", action="store_true",
                    help="start the game as a player does: boot, main menu, campaign, mission (the real front end, MC2_BOOT_TO_BAY; no --mission, no smoke mode). "
                         "Reports time-to-menu, mission-load ms and the first-60-frame stats in summary.json. Stock campaign mission 1 (mc2_01); one run. See smoke_lib/via_menu.py")
    ap.add_argument("--menu-shot", action="store_true",
                    help="capture the MAIN MENU: boot to the menu (no mission, no MC2_BOOT_TO_BAY), the game saves 3 frames of it "
                         "(MC2_SCREENSHOT_AT_FRAME=-6: the 8th menu render, then 3 s and 6 s of real time later) and quits itself; the harness waits for the process to exit. "
                         "Needs --exe; honours --gpu, --resolution, MC2_USER_DIR and MC2_ACTIVE_MOD. Shots: <artifact dir>/menu.menu1/2/3.tga, summary.json. "
                         "--duration is the timeout (default 120, cap 300). See smoke_lib/menu_shot.py")
    ap.add_argument("--resolution", default=None, metavar="WxH",
                    help="with --menu-shot: drawable size (MC2_WIDTH/MC2_HEIGHT); default 1920x1080")
    ap.add_argument("--menu-intro", action="store_true", help="with --menu-shot: play the intro movie (skipped by default)")
    ap.add_argument("--skip-intro", action="store_true", help="with --via-menu: skip the intro movie and front-end videos (MC2_MENU_CANARY_SKIP_INTRO); they play by default")
    ap.add_argument("--via-bay", metavar="MISSION", default="",
                    help="with --via-menu: boot that mission's logistics at the mech bay and walk bay -> pilot ready -> launch (e.g. mc2_03; "
                         "stock mission 1 has no bay stage)")
    ap.add_argument("--cold-cache", action="store_true",
                    help="evict the install's files from the Windows file cache before launch (standby-list purge when elevated; else reads MC2_COLD_EVICT_GB of unrelated files). "
                         "A before/after read probe proves it; the result is in the summary")
    ap.add_argument("--with-menu-canary", action="store_true")
    ap.add_argument("--menu-script", default=str(DEFAULT_MENU_SCRIPT))
    ap.add_argument("--menu-settle", type=int, default=5)
    ap.add_argument("--fail-fast", action="store_true")
    ap.add_argument("--continue", dest="cont", action="store_true", default=True)
    ap.add_argument("--keep-logs", action="store_true")
    ap.add_argument("--strict-env", action="store_true",
                    help="exit 2 instead of warning when an ambient MC2_* name is not a registered gate and would be dropped")
    ap.add_argument("--allow-env-drop", action="store_true",
                    help="proceed even when MC2_* vars set in the environment "
                         "cannot be passed through to mc2.exe. Default is to "
                         "REFUSE: a run that silently ignores your gate "
                         "produces a PASS for a configuration that was never "
                         "applied (DETERMINISM-RATCHET-2).")
    ap.add_argument("--baseline-update", action="store_true")
    ap.add_argument("--kill-existing", action="store_true")
    # Safety hatch: restore old global-block behavior (ANY mc2.exe, regardless
    # of deploy path, blocks the run at once). Default is path-aware here and the
    # host-wide lease then waits for any foreign engine.
    ap.add_argument("--block-any-mc2", action="store_true",
                    help="block on any running mc2.exe regardless of its deploy "
                         "path (legacy global-block behavior; default is "
                         "path-aware)")
    ap.add_argument("--no-wait", action="store_true",
                    help="fail at once (exit 4) when another lane's engine is running or holds the host game lease; the default is "
                         "to wait for it (the lease is host-wide and covers every install)")
    ap.add_argument("--wait-timeout", type=float, default=None, metavar="SECONDS",
                    help="how long to wait for the host game lease (default 3600, or MC2_HOST_LEASE_TIMEOUT)")
    ap.add_argument("--duration", type=int, help="gameplay seconds; 0 exits after the first gameplay frame")
    ap.add_argument("--grace-s", type=int, default=SMOKE_GRACE_S, metavar="SECONDS",
                    help=f"walltime grace beyond --duration, load included (default {SMOKE_GRACE_S}); only the GPU-assisted validation row raises it (its load is minutes long)")
    ap.add_argument("--runtime-bridge", action="store_true", help="dev-only loopback observation socket v1")
    ap.add_argument("--runtime-bridge-script", default=None, metavar="OPS",
                    help="with the bridge: scripted control run, e.g. 'pause;step:5;hold:1;resume;set_speed:2;bogus'; "
                         "results land in latest_runtime_bridge.json control_log")
    ap.add_argument("--headless", action="store_true", help="no window, GPU device or audio (needs --ticks and the fixed clock; see docs/sim/headless-load.md)")
    ap.add_argument("--ticks", type=int, default=0,
                    help="tick-budget exit: quit after N sim ticks (needs MC2_SMOKE_FIXED_TIMESTEP=1, as the determinism runs set); --duration stays the timeout")
    ap.add_argument("--sim-determinism", action="store_true",
                    help="set only by tools/sim_determinism.py: raises the --duration cap from 30 to 60 s (owner ruling 2026-10-13: determinism pairs "
                         "need the longer window; tier smokes and captures keep the 30 s cap)")
    ap.add_argument("--allow-nondefault-rules", action="store_true",
                    help="opt in to a run whose [GAME_RULES] snapshot shows non-default rules (calledShots, pilotSkillWeight, salvage, "
                         "cbillMultiplier); without it such a run is a HARD FAIL, because every baseline pins the default rules")
    ap.add_argument("--sim-speed", type=int, choices=(1, 2, 3, 4), default=None, metavar="N",
                    help="non-visual proofs only (sim_determinism, saveload_roundtrip): MC2_SIM_SPEED=N runs N fixed 1/30 s sim steps per drawn "
                         "frame under the fixed-step clock, so the same sim frames take about 1/N of the host time; step size and RNG draws are those of 1x")
    ap.add_argument("--lite", action="store_true",
                    help="SMOKE-LITE-1 inner-loop profile: mc2_10 (night/urban, "
                         "heaviest) + mc2_01 (day) at --duration 10 (override "
                         "with --duration). ALL gates stay on (crash, heartbeat, "
                         "shader_error, deploy fingerprint, ...). "
                         "Reduced soak coverage: run full --tier tier1 before "
                         "milestones/landing.")
    ap.add_argument("--gpu", choices=("auto", "gate", "xtx", "2070"), default=None,
                    help="GPU routing: dual-XTX PCs use the acquired slot's runtime UUID; "
                         "PC auto uses either XTX lease slot (owner games reserve the display slot); "
                         "on other hosts xtx/2070 request AMD/NVIDIA; gate = the host's detected gate GPU "
                         "(host_lease.gate_device: MC2_GATE_GPU, else the 2070 on the PC, else the host's own discrete GPU); "
                         "xtx/2070 stay as PC aliases")
    ap.add_argument("--profile", default="stock")
    ap.add_argument("--editor", action="store_true", help="start the game in editor mode")
    ap.add_argument("--content-error-budget", type=int, default=0,
                    help="maximum content errors for a mod smoke (stock default: zero)")
    ap.add_argument("--show-window", action="store_true",
                    help="Start mission windows visible instead of minimized; use for FPS/perf runs.")
    ap.add_argument("--exe", default=None,
                    help="explicit path to mc2.exe; skips auto-selection but still "
                         "leases the folder (use --no-lease to bypass leasing). "
                         "Use this for any install outside the built-in names (<install>/mc2.exe);"
                         "--deploy accepts only the short names")
    ref = ap.add_mutually_exclusive_group()
    ref.add_argument("--ref-commit", metavar="SHA",
                     help="fingerprint reference: a clean git commit SHA; default is HEAD")
    ref.add_argument("--ref-exe", metavar="PATH",
                     help="fingerprint reference: require SHA-256 byte identity with this executable")
    # Deploy-folder lease / checkout system (scripts/smoke_lib/deploy_lease.py).
    # --deploy <name>: request a specific folder by short name (0.4/0.4c/0.4d-rc1/
    #   0.5.0/0.5-testing). Error if that folder is busy-and-fresh.
    # --no-lease: skip the lease system entirely (no coordination, legacy behavior).
    ap.add_argument("--deploy",
                    metavar="NAME",
                    help="request a specific deploy folder by short name "
                         "(0.4 / 0.4c / 0.4d-rc1 / 0.5.0 / 0.5-testing; NOT a path - "
                         "lane installs use --exe <path>/mc2.exe); "
                         "waits (see --wait-timeout) while another run holds it")
    ap.add_argument("--override-gate-quiet", action="store_true",
                    help="OWNER ONLY: run although a merge gate holds the GATE_QUIET.json marker in the ops directory (default: refuse, rc 75)")
    ap.add_argument("--no-lease", action="store_true",
                    help="OWNER ONLY (requires MC2_OWNER_NO_LEASE=1): skip the "
                         "deploy-folder lease system entirely. Agents never use "
                         "this; a stale lease is cleared with "
                         "`py -3 -m scripts.smoke_lib.deploy_lease --clear-dead`")
    # Tier 1.2 (docs/testing-strategy.md): opt-in safety net that promotes
    # GL_DEBUG_SEVERITY_HIGH from a silent log to abort(). Off by default.
    ap.add_argument("--resolve-only", action="store_true",
                    help="resolve and vet the install (lease, exe guard), print the "
                         "[SMOKE] exe=... src_commit=... line, then exit without "
                         "launching anything")
    # Deploy-coherence preflight (reuses deploy_payload.py --verify-only; does
    # NOT reimplement hashing). --verify-only = pure preflight (no mission, no
    # lock, no artifacts), advisory unless --strict. --verify-preflight = run
    # the verify THEN proceed to the normal smoke only if it passes.
    ap.add_argument("--verify-only", action="store_true",
                    help="reconcile the deploy target against its manifest and "
                         "exit; no mission launch (advisory unless --strict)")
    ap.add_argument("--verify-preflight", action="store_true",
                    help="run --verify-only as a gate, then proceed to the "
                         "normal smoke only if verify passes (implies --strict)")
    ap.add_argument("--strict", action="store_true",
                    help="with --verify-only/--verify-preflight: a hard "
                         "mismatch (stale/missing) exits 1 instead of advisory")
    # DEPLOY-LANE-GUARD-1 opt-in: shell scripts/check-deploy-target.py before
    # smoke to catch broken-tree (0.4c) / cross-lane contention / stale-exe
    # fingerprint. OFF by default (behavior unchanged). --guard = advisory
    # (log only, never changes verdict); add --guard-fatal to abort on a
    # non-OK guard verdict.
    ap.add_argument("--guard", action="store_true",
                    help="opt-in: run scripts/check-deploy-target.py against the "
                         "resolved deploy dir before smoke (advisory log only)")
    ap.add_argument("--guard-fatal", action="store_true",
                    help="with --guard: abort the smoke on a non-OK guard verdict "
                         "(broken-tree / contended / stale / fingerprint-mismatch)")
    ap.add_argument("--require-gate", action="append", default=[],
                    metavar="MC2_VAR",
                    help="after the run, assert the named MC2_* gate reached the "
                         "child and did work (reads its proof-counter from "
                         "debug_state/latest_render_state.json; exits non-zero if "
                         "counter is 0). Repeatable. Known gates: "
                         "MC2_FRAMEGRAPH_DRYRUN.")
    ap.add_argument("--check-only", action="store_true",
                    help="run the install checks of --exe and exit: 0 passed, else the run would be refused or checked under the card. No card, no game")
    ap.add_argument("--skip-preflight-cache", action="store_true",
                    help="SMOKE-LATENCY-WINS-1: skip the preflight result "
                         "cache and always re-run the coherence/BOM checks "
                         "(default: cache hit replays their prior output and "
                         "skips both subprocesses when the deploy manifest + "
                         "shader tree + HEAD are unchanged since the last "
                         "cached run; the staleness check always runs fresh)")
    ap.add_argument("--capture-bookmark", type=Path, action="append", default=[],
                    help="capture this saved camera during its matching mission; repeat for day/night")
    ap.add_argument("--capture-out", type=Path)
    ap.add_argument("--quiet-sample", help="mission to run without optional diagnostic/audit gates")
    ap.add_argument("--legacy-env", action="store_true",
                    help="A/B against an OLDER exe: forward only the MC2_* gates in Gates/gate_table.json at --ref-commit (the older exe's "
                         "commit), dropping the rest with a [LEGACY-ENV] line, so its strict config does not reject newer gates")
    ap.add_argument("--quiet", action="store_true",
                    help="print only verdicts, gate rows, failures/warnings, artifact paths and the DEPLOY_FINGERPRINT lines; "
                         "the full output goes to a log (path on the last line)")
    args = ap.parse_args()
    # The developer scene uses the same offscreen launch owner, without a mission.
    if args.exe and Path(args.exe).stem == "mc2_toy_scene":
        exe = Path(args.exe).resolve()
        if not os.environ.get("MC2_TOOL_CAPTURE"):
            ap.error("toy capture requires MC2_TOOL_CAPTURE to name its output file")
        capture = Path(os.environ["MC2_TOOL_CAPTURE"]).resolve()
        capture.parent.mkdir(parents=True, exist_ok=True)
        cwd = next((p for p in exe.parents if (p / "CMakeCache.txt").is_file()), exe.parent)
        env = dict(os.environ, MC2_VK_PRESENT_DUMP_PPM=str(capture), MC2_VK_PRESENT_DUMP_FRAME="3")
        toy = nofocus.spawn(
            [str(exe), "--headless", "--frames", "12", "--screenshot", str(capture)],
            cwd=str(cwd), env=env, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")
        try:
            output, _ = toy.communicate(timeout=30)
        except subprocess.TimeoutExpired:
            toy.kill()
            output, _ = toy.communicate()
            print(output)
            print("[TOY_CAPTURE] FAIL timeout")
            sys.exit(1)
        print(output)
        passed = toy.returncode == 0 and capture.is_file() and "scene_ready=true" in output
        print(f"[TOY_CAPTURE] {'PASS' if passed else 'FAIL'} path={capture}")
        sys.exit(0 if passed else 1)
    import quiet_output
    if quiet_output.wanted(args):
        quiet_output.install_quiet(name="run_smoke")
    if args.content_error_budget < 0:
        ap.error("--content-error-budget must be non-negative")
    if args.legacy_env:
        _legacy_ref = args.ref_commit or "HEAD"
        _t = console_child.run_console(subprocess.run, ["git", "-C", str(ROOT), "show", f"{_legacy_ref}:Gates/gate_table.json"], capture_output=True, text=True)  # background-launch: allow git show, console tool
        if _t.returncode != 0:
            sys.exit(f"--legacy-env: no Gates/gate_table.json at {_legacy_ref} (pass --ref-commit SHA of the older exe's commit)")
        _smoke_runner.set_legacy_gates(_smoke_runner.legacy_gate_names(_t.stdout))
    if args.gpu == "gate":
        from smoke_lib import host_lease as _hl
        try:
            _sel, _name = _hl.gate_device()
        except RuntimeError as _exc:
            sys.exit(f"--gpu gate: {_exc}")
        os.environ.setdefault("MC2_VK_DEVICE", _sel)
        os.environ["MC2_HARNESS_GPU"] = "auto"
        print(f"[run_smoke] --gpu gate -> MC2_VK_DEVICE={os.environ['MC2_VK_DEVICE']} (adapter: {_name})", flush=True)
    elif args.gpu:
        os.environ["MC2_HARNESS_GPU"] = args.gpu
    if args.capture_bookmark and not args.capture_out:
        ap.error("--capture-bookmark requires --capture-out")
    _fp_require = os.environ.get("MC2_SMOKE_REQUIRE_FINGERPRINT", "1") != "0"
    _fp_reference = None
    if _fingerprint is not None:
        try:
            _fp_reference = _fingerprint.resolve_reference(
                ROOT, ref_commit=args.ref_commit, ref_exe=args.ref_exe)
        except ValueError as exc:
            if _fp_require or args.ref_commit is not None or args.ref_exe is not None:
                ap.error(str(exc))
            print(f"[runner] [DEPLOY_FINGERPRINT] HEAD unavailable ({exc}) and "
                  "MC2_SMOKE_REQUIRE_FINGERPRINT=0 -- exe identity is NOT verified "
                  "for this run.", file=sys.stderr)
        if _fp_reference is not None:
            print("[runner] [DEPLOY_FINGERPRINT] reference: "
                  + _fingerprint.describe_reference(_fp_reference), file=sys.stderr)
    elif args.ref_commit is not None or args.ref_exe is not None:
        ap.error("fingerprint module unavailable; cannot verify a reference override")
    if args.lite:
        if args.tier or args.mission:
            ap.error("--lite selects its own missions; it cannot be combined "
                     "with --tier/--mission")
        args.mission = ["mc2_10", "mc2_01"]
        if args.duration is None:
            args.duration = 10
        print("[runner] [SMOKE-LITE] mc2_10 + mc2_01 @ "
              f"{args.duration}s, all gates on. Inner-loop check only; run "
              "full --tier tier1 before milestones.", file=sys.stderr)

    # Front-end runs include videos/loading; ordinary and determinism caps stay 30/60 s.
    duration_cap = 60 if args.sim_determinism else (VIA_MENU_TIMEOUT_S if (args.via_menu or args.menu_shot) else 30)
    if args.via_menu and args.duration is None:
        args.duration = duration_cap
    if args.menu_shot:
        from smoke_lib import menu_shot as _ms
        if args.tier or args.mission or args.lite or args.via_menu or args.menu_canary or args.with_menu_canary:
            ap.error("--menu-shot boots to the main menu once; it cannot be combined with --tier/--mission/--lite/--via-menu/--menu-canary")
        if not args.exe:
            ap.error("--menu-shot requires --exe <install>/mc2.exe")
        try:
            args.resolution = _ms.render_resolution.parse(args.resolution) if args.resolution else (
                _ms.render_resolution.PINNED_WIDTH, _ms.render_resolution.PINNED_HEIGHT)
        except ValueError as exc:
            ap.error(str(exc))
        if args.duration is None:
            args.duration = _ms.DEFAULT_TIMEOUT_S
    elif args.resolution or args.menu_intro:
        ap.error("--resolution/--menu-intro apply to --menu-shot only")
    # Mission test runs explicitly request a simulation budget in minutes.
    # Keep longer wall budgets confined to this headless developer fixture.
    if args.headless and os.environ.get("MC2_PLAY_MISSION") == "1":
        duration_cap = max(duration_cap, int(os.environ.get("MC2_PLAY_MISSION_SECONDS", "300")) + 30)
    if args.duration is not None:
        if args.duration > duration_cap:
            print(f"[runner] ERROR: --duration {args.duration} exceeds the hard "
                  f"cap of {duration_cap}s ({VIA_MENU_TIMEOUT_S} with --via-menu, 60 with --sim-determinism, otherwise 30).",
                  file=sys.stderr)
            sys.exit(2)

    # ----- Deploy-folder lease / auto-selection --------------------------
    # Must run before any code that uses args.exe (coherence check, lock, etc.)
    # so that args.exe is always a resolved, leased path before we proceed.
    #
    # Three cases:
    #   --no-lease          : skip leasing; use args.exe as-is (default exe if None)
    #   --exe GIVEN         : lease the folder it points to, skip auto-selection
    #   --deploy NAME       : select named folder, lease it (error if busy)
    #   (nothing given)     : auto-select first available preferred folder
    _lease_folder: str | None = None  # the folder we hold a lease on (None = no-lease)

    if args.no_lease and os.environ.get("MC2_OWNER_NO_LEASE") != "1":
        print("[runner] ERROR: --no-lease is owner-only and MC2_OWNER_NO_LEASE=1 is not set. "
              "Skipping the lease lets two smokes run on the host at once, which is what "
              "stole the owner's desktop and mouse on 2026-10-10. If a lease is stuck "
              "behind a dead run, clear it with "
              "`py -3 -m scripts.smoke_lib.deploy_lease --clear-dead` (only dead-owner "
              "leases are removed); if it is live, wait for that smoke to finish.",
              file=sys.stderr)
        sys.exit(6)
    if args.tier == "tier1" and not (args.exe or args.deploy):
        print("[runner] ERROR: --tier tier1 needs an explicit install: pass --deploy <name> "
              "(normally --deploy 0.4) or --exe <path>/mc2.exe. The runner never picks an "
              "install for a milestone tier on its own.", file=sys.stderr)
        sys.exit(2)

    try:
        from scripts.smoke_lib import deploy_lease as _deploy_lease
        _lease_available = True
    except Exception as _le:
        print(f"[runner] [LEASE] deploy_lease import failed: {_le}; "
              f"proceeding without leasing (--no-lease behavior)", file=sys.stderr)
        _lease_available = False

    # ----- Exe guard: never launch an exe that cannot stay off the desktop ----
    # Runs BEFORE any lease is taken, so a refused exe never holds a folder, and its first
    # line names the exe and the commit compiled into it. --verify-only launches nothing
    # and may inspect any install.
    _exe_verdict = None
    if not args.verify_only:
        _pre_exe = args.exe
        if _pre_exe is None and _lease_available:
            _names = dict(_deploy_lease.DEPLOY_FOLDERS)
            _lane = args.deploy or _deploy_lease._WALK_LANES[0]
            if _lane in _names:
                _pre_exe = str(Path(_names[_lane]) / "mc2.exe")
        if _pre_exe is not None and Path(_pre_exe).is_file():
            _exe_verdict = _exe_guard.check_exe(_pre_exe, purpose="smoke")
            print(_exe_verdict.banner(), file=sys.stderr, flush=True)
            if not _exe_verdict.ok:
                print(_exe_verdict.refusal(), file=sys.stderr, flush=True)
                sys.exit(7)

    # Validate every argument BEFORE the host-lease wait (a bad --deploy/--exe/--mission used
    # to fail only after up to an hour in the queue).
    if not args.verify_only:
        if args.deploy and re.search(r"[\\/:]", args.deploy) or (args.deploy and _lease_available and args.deploy not in dict(_deploy_lease.DEPLOY_FOLDERS)):
            print(f"[runner] ERROR: --deploy takes only a short name "
                  f"({', '.join(n for n, _ in (_deploy_lease.DEPLOY_FOLDERS if _lease_available else ()))}), got '{args.deploy}'. "
                  f"For any other install pass --exe <path>/mc2.exe.",
                  file=sys.stderr)
            sys.exit(2)
        if args.exe is not None and not Path(args.exe).is_file():
            hint = (f" It is a directory: pass --exe {Path(args.exe) / 'mc2.exe'}." if Path(args.exe).is_dir() else "")
            print(f"[runner] ERROR: --exe {args.exe} is not a file (expected <install>/mc2.exe).{hint}",
                  file=sys.stderr)
            sys.exit(2)
        if args.mission and not args.menu_canary:
            _early_unknown = select_missions(manifest.parse_manifest(MANIFEST_PATH), args.mission)[1]
            if _early_unknown and args.allow_any_mission:
                _early_exe = args.exe
                if _early_exe is None and _lease_available:
                    _early_exe = str(Path(dict(_deploy_lease.DEPLOY_FOLDERS).get(
                        args.deploy or _deploy_lease._WALK_LANES[0], "")) / "mc2.exe")
                if _early_exe:
                    _mds = _mission_dirs(_early_exe)
                    _early_unknown = [s for s in _early_unknown
                                      if not any((d / f"{s}.fit").is_file() or (d / f"{s}.pak").is_file() for d in _mds)]
            if _early_unknown:
                print(f"[runner] ERROR: unknown mission name(s) {', '.join(_early_unknown)} "
                      f"not found in {MANIFEST_PATH}"
                      f"{' or under the install data/missions' if args.allow_any_mission else ''}.",
                      file=sys.stderr)
                sys.exit(2)

    # CHECK FIRST, THEN TAKE THE CARD (launch queue slice 2, 12-21: the checks held the card for 16-24 s per run). The word `checks` in
    # A:/Games/mc2-ops/LAUNCH-QUEUE-OFF, or an empty file, restores the old order.
    _queue_on = not (args.verify_only or args.resolve_only) and _launch_queue.part_on("checks")
    _launch = None        # the history row of the card this run asks for or holds; a --headless run asks for none
    _launch_results = []  # (history row, mission result), closed with the run's verdict

    def _new_launch():
        return _launch_queue.Launch(
            tool="run_smoke", lane=ROOT.name, install=str(Path(args.exe).resolve().parent).replace("\\", "/") if args.exe else None,
            sha=(_fp_reference or {}).get("sha"), exe_sha=getattr(_exe_verdict, "src_commit", None), log=str(ARTIFACT_ROOT))

    if args.check_only:   # pc_run asks before it takes the card for a list of games
        sys.exit(0 if _check_before_queue(args, _deploy_lease if _lease_available else None) is not None else 1)
    if not (args.verify_only or args.resolve_only):
        try:
            _launch_queue.refuse_extra()
        except _launch_queue.RunRefused as _refused:
            print(f"[runner] {_refused}", file=sys.stderr)
            sys.exit(_refused.rc)
    if _queue_on:
        if args.deploy and _lease_available and not args.no_lease:
            args.exe = str((Path(dict(_deploy_lease.DEPLOY_FOLDERS)[args.deploy]) / "mc2.exe").resolve())
        if not args.headless:
            _launch = _new_launch()
        _no_space = _install_seal.disk_refusal([Path(args.exe).resolve().parent] * bool(args.exe) + [ARTIFACT_ROOT])
        if _no_space:
            print(f"[runner] ERROR: REFUSED: {_no_space}; free space there and start again", file=sys.stderr)
            if _launch:
                _launch.end("REFUSED", _no_space)
            sys.exit(RC_REFUSED)
    _checked = None       # the stamp of the install the checks passed on; None = they still have to run, under the card
    if _queue_on and args.exe and not args.headless and Path(args.exe).is_file():
        try:
            _checked = _check_before_queue(args, _deploy_lease if _lease_available else None)
        except SystemExit as _refused:
            _launch.end("REFUSED", f"an install check ended the run (exit {_refused.code})")
            raise
        if _checked is not None:
            _launch.note(checked=time.time(), seal=_install_seal.seal_id(_checked))

    # Host slots precede install leases so queued runs do not reserve an install.
    from scripts.smoke_lib import host_lease as _host_lease
    _host_wait: dict = {"lease_wait_s": 0.0, "host_load": None}

    def _take_card(label: str, kill_orphans: bool = False) -> None:
        """Hold the host game lease, or end the run with the wait on record."""
        _t_lease = time.monotonic()
        try:
            _host_lease.acquire(label, wait=not args.no_wait, timeout_s=args.wait_timeout, kill_orphans=kill_orphans,
                                exclusive=True if args.show_window or args.tier == "resolution" else None,
                                own_row=_launch is not None, queued=_launch.row["queued"] if _launch else None)
        except _host_lease.HostLeaseBusy as _busy:
            _waited = time.monotonic() - _t_lease
            print(f"[runner] ERROR: {_busy}", file=sys.stderr)
            print(_smoke_stall.line(",".join(args.mission or []) or "-", "lease_wait", _waited,
                                    _smoke_stall.lease_holders()), file=sys.stderr)
            if _launch:
                _launch.waited(*_host_lease.last_wait())
                _launch.end("ENV:wait-limit", str(_busy))
            if os.environ.get("MC2_SMOKE_ARTIFACT_ROOT"):
                # No run folder or report.json exists yet. A parent that set the artifact root (the merge gate) still has to
                # see this wait, or it books a 20-minute lease timeout as stage time (merge_gate.child_lease_reports).
                try:
                    ARTIFACT_ROOT.mkdir(parents=True, exist_ok=True)
                    (ARTIFACT_ROOT / f"lease-wait-{os.getpid()}-{time.time_ns()}.json").write_text(json.dumps(
                        {"outcome": "host_lease_busy", "host_wait": {"lease_wait_s": round(_waited, 1), "host_load": None}}),
                        encoding="utf-8")
                except OSError as _exc:
                    print(f"[runner] WARNING: lease wait not recorded: {_exc}", file=sys.stderr)
            sys.exit(getattr(_busy, "rc", 4))
        _host_wait["lease_wait_s"] = round(_host_wait["lease_wait_s"] + time.monotonic() - _t_lease, 1)
        if _launch:
            _launch.waited(*_host_lease.last_wait())
            _launch.granted()

    def _free_card() -> None:
        _host_lease.release()
        if _launch:
            _launch.released()

    # A folder another run holds is waited for (visible countdown, same bound as the host game lease); --no-wait fails at once.
    _lease_wait_s = 0.0 if args.no_wait else (
        args.wait_timeout if args.wait_timeout is not None
        else float(os.environ.get("MC2_HOST_LEASE_TIMEOUT") or 3600.0))

    def _take_card_and_folder(label: str, lock_folder, kill_orphans: bool = False) -> str:
        """The card, then the install folder (host_lease LOCK ORDER) -> the folder; `lock_folder(wait_s)` locks it or raises LeaseError.

        A run holds nothing while it waits for the folder (launch queue slice 1, 12-22: it held the card, which stood still for that time, and after
        300 s it lost the card as idle and died of a LockOrderError at its launch). It waits for the folder first, then joins the line at the place of
        its first request. When somebody else locked the folder in between, it gives the card back after FOLDER_GRACE_S and starts over. Inside a batch
        the card is not this run's to give back, and the word `order` in LAUNCH-QUEUE-OFF restores the old wait under the card."""
        _started = time.monotonic()
        _apart = bool(args.exe) and _lease_wait_s > 0 and _launch_queue.part_on("order")
        while True:
            _left = max(0.0, _lease_wait_s - (time.monotonic() - _started))
            if _apart and not _host_lease.holds():
                _t = time.monotonic()
                try:
                    _deploy_lease.wait_free(str(Path(args.exe).resolve().parent), _left)
                finally:
                    _t = time.monotonic() - _t
                    if _launch and _t >= 1:
                        _launch.waited(_t, {"the install folder": _t})
            _take_card(label, kill_orphans)
            _mine, _had = _host_lease.holds_alone(), _host_lease.holds()
            try:
                _folder = lock_folder(min(_left, FOLDER_GRACE_S) if _apart and _mine else _left)
            except _deploy_lease.FolderBusy as _exc:   # any other LeaseError (no such install) ends the run at once
                if not (_apart and _mine) or time.monotonic() - _started >= _lease_wait_s:
                    raise
                print(f"[launch-queue] the card goes back while this run waits for its install: {_exc}", file=sys.stderr, flush=True)
                _free_card()
                continue
            if _had and not _host_lease.holds():   # taken away while this run waited for the folder (a batch past its limit): no launch without it
                print("[launch-queue] the card was taken away while this run waited for its install; joining the line again", file=sys.stderr, flush=True)
                _deploy_lease.release_lease(_folder)
                _free_card()
                continue
            return _folder

    # --headless never opens a window or a GPU device, so it needs no host game slot (the install lease below still serialises one install).
    _needs_card = not (args.verify_only or args.resolve_only or args.headless)
    _card_label = f"run_smoke {args.deploy or args.exe or 'auto'}"
    if _needs_card and args.override_gate_quiet:
        os.environ[_host_lease.QUIET_OVERRIDE_ENV] = "1"

    if not _lease_available or args.no_lease:
        # No-lease path: --exe is REQUIRED here (no default fallback anymore).
        if args.exe is None:
            reason = "lease system unavailable" if not _lease_available else "--no-lease set"
            print(f"[runner] ERROR: {reason} and no --exe given. "
                  "Pass --exe <path>/mc2.exe, --deploy <name>, or let the lease "
                  "auto-acquire the least-recently-used folder.", file=sys.stderr)
            sys.exit(6)
        if args.no_lease and _lease_available:
            print("[runner] [LEASE] --no-lease: skipping lease system",
                  file=sys.stderr)
        if _needs_card:
            _take_card(_card_label, args.kill_existing)
    else:
        # Lease path
        _explicit_exe = args.exe  # None means "auto-select"
        # Describe what this lease is for (recorded in the owner record).
        _tier = getattr(args, "tier", None)
        _missions = getattr(args, "mission", None)
        if _tier:
            _intended_test = f"tier:{_tier}"
        elif _missions:
            _intended_test = "missions:" + ",".join(_missions)
        else:
            _intended_test = "adhoc"

        def _lock_folder(wait_s: float) -> str:
            """--deploy <name>: that folder; --exe: the folder it is in; neither: the first free one of the walk (no wait)."""
            folder = _deploy_lease.auto_acquire(explicit_folder=None if args.deploy else _explicit_exe, deploy_name=args.deploy or None,
                                                intended_test=_intended_test, wait_s=wait_s)
            if args.deploy or _explicit_exe is None:   # an explicit --exe stays exactly as the caller wrote it
                args.exe = str((Path(folder) / "mc2.exe").resolve())
            return folder
        try:
            _lease_folder = (_take_card_and_folder(_card_label, _lock_folder, args.kill_existing) if _needs_card
                             else _lock_folder(_lease_wait_s))
        except (_deploy_lease.LeaseError,
                _deploy_lease.NoFolderAvailable) as _lex:
            print(f"[runner] {_lex}", file=sys.stderr)
            if _launch:
                _launch.end("ENV:wait-limit", str(_lex))
            sys.exit(6)

        # The one release at the end of the run (normal exit and exceptions). It runs after the lane lock's own handler (last registered, first
        # run): the next run of this install may already hold the card, so it must not find the folder free and the lane lock still there.
        import atexit as _atexit

        def _release_folder() -> None:
            if _lease_folder is not None:
                _deploy_lease.release_lease(_lease_folder)
                _deploy_lease._log(f"[LEASE] released {_deploy_lease._short_name(_lease_folder)}")
        _atexit.register(_release_folder)

    if _needs_card:
        if _host_lease.redirected():
            _host_wait["host_load"] = {"checked": False, "note": "private host lease (test): the real host is not sampled"}
        elif os.environ.get("MC2_HOST_LEASE_EXCLUSIVE") == "1" or args.show_window or args.tier == "resolution":
            from scripts.smoke_lib import host_load as _host_load
            _host_wait["host_load"] = _host_load.wait_until_quiet(timeout_s=0.0 if args.no_wait else None)

    # Defensive: args.exe must be set by here (lease auto-acquire or explicit
    # --exe/--deploy). If somehow still None, fail loudly rather than silently
    # falling back to a default that doesn't exist anymore.
    if args.exe is None:
        print("[runner] ERROR: internal: args.exe is None after lease/exe resolution. "
              "This is a bug — pass --exe explicitly to work around.", file=sys.stderr)
        sys.exit(6)

    # The second stamp, under the card and the folder lock: an install that changed since its check is checked again. It also catches the
    # deploy-in-progress marker, which is part of the stamp. _seal is what the whole run is measured against (VOID below).
    _seal = _install_seal.take(Path(args.exe).resolve().parent, Path(args.exe).name) if _queue_on else None
    if _checked is not None and not _install_seal.same(_checked, _seal):
        print(f"[launch-queue] the install changed while this run waited ({_install_seal.describe(_install_seal.changes(_checked, _seal))}); "
              f"checking it again under the card", file=sys.stderr, flush=True)
        _checked = None
    elif _checked is not None:
        print("[launch-queue] the install is the one that was checked; starting", file=sys.stderr, flush=True)

    def _lost_card() -> str:
        """'' or who took the card from this run while it held it. Its game then ran beside another one, so there is no verdict (12-22 03:55: the
        merge took it from a run after 193 s, and that run reported a normal result). Part of `checks`, like every VOID. Ask before _free_card()."""
        return _host_lease.lost_lease() if _queue_on and _needs_card else ""

    def _end_void(why: str, outcome: str = "VOID") -> None:
        """End a run that has no mission loop, or no game yet, without a verdict."""
        if _launch:
            _launch.end(outcome, why)
        print(f"[runner] VOID: {why}; this run has no verdict, run it again", file=sys.stderr, flush=True)
        sys.exit(RC_VOID)

    _menus = bool(args.menu_canary or args.with_menu_canary or args.play_campaign or args.menu_shot or args.via_menu)

    def _changed_since_start() -> str:
        """'' while the install is the one this run started on, else what differs. Taken under the folder lock."""
        if _seal is None:      # the queue is off
            return ""
        _now = _install_seal.take(Path(args.exe).resolve().parent, Path(args.exe).name)
        return _install_seal.describe(_install_seal.foreign_changes(_seal, _now, menus=_menus))

    if _queue_on and _seal is None:
        _end_void(f"the install could not be read in {_install_seal.TRIES} tries, so a change during the run would go unseen")
    if _checked is None:
        _report_asset_parity(args)

    if args.resolve_only:
        sys.exit(0)

    if args.verify_only:
        if args.verify_preflight:
            ap.error("--verify-only and --verify-preflight are mutually exclusive")
        rc = _run_verify(args, args.strict)
        if rc == 0:
            print("[runner] [VERIFY] preflight OK (advisory clean or match)"
                  if not args.strict else "[runner] [VERIFY] preflight OK (strict)",
                  file=sys.stderr)
        else:
            print("[runner] [VERIFY] preflight reported a hard mismatch "
                  "(--strict)", file=sys.stderr)
        sys.exit(rc)

    if _checked is None:
        try:
            _check_install(args)
        except SystemExit as _refused:
            if _launch:
                _launch.end("REFUSED", f"an install check under the card ended the run (exit {_refused.code})")
            raise
        if _launch:
            _launch.note(checked=time.time(), seal=_install_seal.seal_id(_seal))

    # Concurrency lock: prevent two smoke runners from stepping on each other.
    # A second invocation with --kill-existing would taskkill the first run's
    # owned mc2.exe (image-name kill, not PID-specific), producing crash_silent
    # for whichever mission was in flight.  The lock is a flat file next to the
    # artifact root; open(..., 'x') is atomic on Windows (CreateFile CREATE_NEW).
    #
    # SMOKE-LATENCY-WINS-1 win #2: PER-LANE locking. The old lock was a single
    # global smoke.lock, serializing ALL smoke runs regardless of deploy
    # folder even though the lease system (scripts/smoke_lib/deploy_lease.py)
    # already isolates concurrent runs onto distinct deploy folders (0.4,
    # 0.4c, 0.4d-rc1, 0.5.0, 0.5-testing) and --kill-existing is already
    # path-scoped (_same_path_mc2 above never cross-kills a different lane's
    # exe). The lease itself would be a sufficient sole mutex EXCEPT it does
    # not protect --no-lease callers or two --exe invocations pointed at the
    # SAME folder without going through the lease at all -- so we still keep a
    # lock file, just keyed per-lane instead of one file for the whole
    # ARTIFACT_ROOT. Two runs on DIFFERENT lanes now take DIFFERENT lock files
    # and never collide; two runs on the SAME lane still serialize exactly as
    # before (same protection, narrower scope).
    #
    # Lane key: the leased folder's short name (e.g. "0.4", "0.5-testing") when
    # a lease is held; otherwise the resolved exe's parent dir name (covers
    # --no-lease / lease-unavailable, where no folder name is known but two
    # invocations pointed at the same exe path should still serialize). Pure
    # derivation lives in _lane_lock_token so it's unit-testable in isolation.
    _short_name_fn = _deploy_lease._short_name if _lease_folder is not None else (lambda f: f)
    _lane_token = _lane_lock_token(_lease_folder, args.exe, _short_name_fn)
    _LOCK_PATH = ARTIFACT_ROOT / f"smoke.{_lane_token}.lock"
    _LOCK_PATH.parent.mkdir(parents=True, exist_ok=True)
    _lock_holder = _acquire_lane_lock(_LOCK_PATH)
    if _lock_holder is not None:
        print(f"[runner] ERROR: another smoke run is already in progress "
              f"on lane '{_lane_token}' (PID {_lock_holder}); wait for it to "
              f"finish or remove {_LOCK_PATH} if it is stale. A different "
              f"lane (--deploy <name> or a distinct --exe) can run "
              f"concurrently -- this lock only serializes runs on the "
              f"SAME lane.", file=sys.stderr)
        sys.exit(5)

    # Existing-process safety (path-aware). Only mc2.exe launched from OUR
    # target exe path blocks the run; foreign mc2.exe from a different deploy
    # path are advised and ignored. --block-any-mc2 restores global blocking.
    _target_exe = Path(args.exe)
    _all_procs = _enum_mc2_processes()
    same_path = _same_path_mc2(_all_procs, _target_exe)
    foreign = []
    _same_pids = {p for p, _ in same_path}
    for pid, path, cmd in _all_procs:
        if pid in _same_pids:
            continue
        foreign.append((pid, path or cmd))
    # A foreign engine (another install, another lane, the owner's game) no longer runs beside this one: the host-wide lease below
    # waits until it is gone.
    if args.block_any_mc2:
        blockers = same_path + foreign
    else:
        blockers = same_path
    if blockers and not args.kill_existing and not args.block_any_mc2:
        print(f"[runner] mc2.exe of this install still running (PIDs {[p for p, _ in blockers]}); "
              f"waiting for it to exit (bounded)", file=sys.stderr, flush=True)
        blockers = _wait_same_install_exit(_target_exe)
    if blockers:
        block_pids = [p for p, _ in blockers]
        if args.kill_existing:
            # Only an orphan of a DEAD harness run is ended (child_registry): a game the owner or another
            # lane started on this install, or one whose runner is still alive, is never killed.
            from scripts.smoke_lib import child_registry as _children
            refused = []
            for _pid in block_pids:
                _killed, _why = _children.kill_if_orphan(_pid)
                print(f"[runner] mc2.exe PID {_pid}: {'killed, ' if _killed else 'left running, '}{_why}",
                      file=sys.stderr)
                if not _killed:
                    refused.append(_pid)
            if refused:
                print(f"[runner] ERROR: mc2.exe PIDs {refused} were not started by a dead smoke run; "
                      f"close them yourself.", file=sys.stderr)
                sys.exit(4)
        else:
            print(f"[runner] ERROR: mc2.exe already running (PIDs {block_pids}); "
                  f"--kill-existing ends only orphans of a dead smoke run.", file=sys.stderr)
            sys.exit(4)

    if args.menu_canary or args.with_menu_canary:
        _why = _menu_canary_refusal()
        if _why:
            print(f"[runner] ERROR: {_why}", file=sys.stderr)
            sys.exit(5)

    def _leave(rc: int) -> None:
        """End a run that has no mission loop."""
        _lost = _lost_card()
        if _lost:
            _end_void(f"the graphics card was taken from this run: {_lost}", "ENV:lease-lost")
        _changed = _changed_since_start()
        if _changed:
            _end_void(f"the install changed during the run ({_changed})")
        if _launch:
            _launch.end("FAIL" if rc else "PASS", f"exit {rc}" if rc else "")
        sys.exit(rc)

    if args.menu_canary:
        if args.tier or args.mission:
            ap.error("--menu-canary cannot be combined with --tier/--mission")
        timestamp = dt.datetime.now().strftime("%Y-%m-%dT%H-%M-%S-%f") + f"-{os.getpid()}"
        artifact_dir = ARTIFACT_ROOT / timestamp
        artifact_dir.mkdir(parents=True, exist_ok=True)
        _leave(_run_menu_canary(Path(args.exe), Path(args.menu_script),
                                artifact_dir, args.keep_logs, args.menu_settle))

    if args.play_campaign:
        if not args.exe:
            ap.error("--play-campaign requires --exe")
        from sweep_campaign import play_campaign
        _leave(play_campaign(Path(args.exe), args.play_campaign, ARTIFACT_ROOT))

    cold_result = None
    if args.cold_cache:
        from smoke_lib import cold_cache as _cold
        _inst = Path(args.exe).resolve().parent
        print(f"[runner] --cold-cache: evicting {_inst} from the file cache", flush=True)
        cold_result = _cold.make_cold(_inst, evict_roots=[Path("C:/Windows"), Path("C:/Program Files"), Path("C:/Program Files (x86)")]).as_dict()
        print(f"[runner] cold-cache: {json.dumps(cold_result)}", flush=True)
    if args.menu_shot:
        timestamp = dt.datetime.now().strftime("%Y-%m-%dT%H-%M-%S-%f") + f"-{os.getpid()}"
        artifact_dir = ARTIFACT_ROOT / timestamp
        summary = _ms.run_menu_shot(Path(args.exe), artifact_dir, args.resolution[0], args.resolution[1],
                                    timeout_s=float(args.duration), skip_intro=not args.menu_intro)
        (artifact_dir / "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
        print(f"[menu-shot] {summary['result'].upper()} {summary['reason']} {summary['width']}x{summary['height']} "
              f"shots={len(summary['shots'])} wall_s={summary['wall_s']} mod={summary['active_mod'] or '-'} artifacts={artifact_dir}", flush=True)
        _leave(0 if summary["result"] == "pass" else 1)
    if args.via_menu:
        if args.tier or args.mission or args.lite or args.menu_canary or args.with_menu_canary:
            ap.error("--via-menu runs the stock campaign front end once; it cannot be combined with --tier/--mission/--lite/--menu-canary")
        from smoke_lib import via_menu as _via
        timestamp = dt.datetime.now().strftime("%Y-%m-%dT%H-%M-%S-%f") + f"-{os.getpid()}"
        artifact_dir = ARTIFACT_ROOT / timestamp
        summary = _via.run_via_menu(Path(args.exe), artifact_dir, timeout_s=float(args.duration),
                                    campaign=os.environ.get("MC2_BOOT_TO_BAY") or _via.STOCK_CAMPAIGN,
                                    skip_intro=args.skip_intro, bay_mission=args.via_bay)
        if cold_result is not None:
            summary["cold_cache"] = cold_result
        # The menu path starts a campaign under the options.cfg rules (the direct --mission path always runs the defaults).
        if not (args.allow_nondefault_rules or os.environ.get("MC2_SMOKE_ALLOW_NONDEFAULT_RULES") == "1"):
            _vm_log = artifact_dir / "via_menu.log"
            _vm_bad = _nondefault_rules(_vm_log.read_text(encoding="utf-8", errors="replace") if _vm_log.exists() else "")
            if _vm_bad:
                print(f"[runner] [RULES] HARD FAIL: via-menu: [GAME_RULES] snapshot shows non-default rules: {'; '.join(_vm_bad)}; "
                      f"pass --allow-nondefault-rules to run on purpose", file=sys.stderr)
                summary["result"], summary["reason"] = "fail", "nondefault_rules"
        (artifact_dir / "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
        _f = summary["first60"]
        print(f"[via-menu] {summary['result'].upper()} {summary['reason']} time_to_menu_s={summary['time_to_menu_s']} "
              f"time_to_campaign_start_s={summary['time_to_campaign_start_s']} mission_load_ms={summary['mission_load_ms']} first60 avg_ms={_f.get('avg')} p99_ms={_f.get('p99')} max_ms={_f.get('max')} "
              f"cold={'yes' if cold_result and cold_result['ok'] else 'no'} artifacts={artifact_dir}", flush=True)
        _leave(0 if summary["result"] == "pass" else 1)
    entries = manifest.parse_manifest(MANIFEST_PATH)
    if args.mission:
        selected, unknown = select_missions(entries, args.mission)
        if unknown:
            if args.allow_any_mission:
                # --allow-any-mission: accept a stem not in smoke_missions.txt
                # if <stem>.fit or <stem>.pak resolves under the deploy's
                # data/missions dir. This exists so non-tier missions (e.g.
                # freshly-baked terrain-gen output like gaea_mountain_01) can
                # be smoke-tested without adding them to the curated manifest.
                still_unknown = []
                for stem in unknown:
                    fit_path = pak_path = None
                    for missions_dir in _mission_dirs(args.exe):
                        fit_path, pak_path = missions_dir / f"{stem}.fit", missions_dir / f"{stem}.pak"
                        if fit_path.is_file() or pak_path.is_file():
                            break
                    if fit_path.is_file() or pak_path.is_file():
                        print(f"[runner] WARNING: --allow-any-mission auto-accepting "
                              f"'{stem}' (not in {MANIFEST_PATH}, but found at "
                              f"{fit_path if fit_path.is_file() else pak_path}). "
                              "This mission is NOT part of the curated smoke tier "
                              "and has no baseline/duration/heartbeat tuning — "
                              "treat results as advisory.", file=sys.stderr)
                        selected.append(manifest.Entry(tier="tier1", stem=stem))
                    else:
                        still_unknown.append(stem)
                unknown = still_unknown
            if unknown:
                # Config-error class (exit 2, same as argparse / GOSFX fatal):
                # a typo'd mission list must never read as PASS to a CI gate.
                print(f"[runner] ERROR: unknown mission name(s) "
                      f"{', '.join(unknown)} not found in {MANIFEST_PATH} "
                      f"(or skip-tier), and not resolvable under data/missions "
                      f"(--allow-any-mission checked).", file=sys.stderr)
                sys.exit(2)
    elif args.tier:
        selected = [e for e in entries if e.tier == args.tier]
    else:
        ap.error("--tier or --mission required")

    if not selected:
        print("[runner] ERROR: no missions selected; empty selection is a "
              "config error, not a pass.", file=sys.stderr)
        sys.exit(2)

    if args.duration == 0:
        load_order = {e.stem: i for i, e in enumerate(entries) if e.tier == "tier2"}
        selected.sort(key=lambda e: load_order.get(e.stem, len(entries)))

    baseline_data = baselines.load(BASELINE_PATH)
    timestamp = dt.datetime.now().strftime("%Y-%m-%dT%H-%M-%S-%f") + f"-{os.getpid()}"
    artifact_dir = ARTIFACT_ROOT / timestamp
    artifact_dir.mkdir(parents=True, exist_ok=True)
    print(f"[runner] artifacts: {artifact_dir}", flush=True)

    menu_canary_rc = None
    if args.with_menu_canary:
        print("[runner] running menu canary", file=sys.stderr)
        menu_canary_rc = _run_menu_canary(Path(args.exe), Path(args.menu_script),
                                          artifact_dir, args.keep_logs, args.menu_settle)
        if menu_canary_rc != 0 and args.fail_fast:
            print("[runner] --fail-fast: stopping after menu canary failure", file=sys.stderr)
            sys.exit(menu_canary_rc)

    # The pinned reference keeps every mission's verdict attributable to one build.
    _fp_expected_sha = _fp_reference.get("sha") if _fp_reference else None
    _fp_checks = []
    _fp_hard_fail = False
    # DEPLOY-FINGERPRINT-DEFAULT-ON-1 (Truth-First arc): default ON (opt-OUT via
    # MC2_SMOKE_REQUIRE_FINGERPRINT=0). A smoke that ran a stale/wrong-lane exe
    # (fingerprint mismatch) must NOT be allowed to report PASS — that is exactly
    # the "passed on the wrong binary" failure this arc exists to kill. Escape
    # hatch preserved for intentionally running a pre-built external exe.
    # SMOKE-DEPLOY-TRAP-1: no fingerprint module => no way to tell which exe we
    # smoked. Refuse to start rather than run the missions and print a verdict
    # that cannot be attributed to a binary.
    if _fingerprint is None:
        if _fp_require:
            print(
                f"\n[runner] [DEPLOY_FINGERPRINT] FATAL: the fingerprint module "
                f"could not be imported ({_fingerprint_import_error!r}), so the "
                f"smoked exe cannot be verified against the selected reference.\n"
                f"[runner] Refusing to run -- a PASS here would be unattributable "
                f"to any binary (this is exactly the stale/wrong-lane exe trap).\n"
                f"[runner] Fix scripts/smoke_lib/fingerprint.py, or set "
                f"MC2_SMOKE_REQUIRE_FINGERPRINT=0 to intentionally smoke an "
                f"unverified exe.",
                file=sys.stderr)
            sys.exit(2)
        print(f"[runner] [DEPLOY_FINGERPRINT] check UNAVAILABLE "
              f"({_fingerprint_import_error!r}) and MC2_SMOKE_REQUIRE_FINGERPRINT=0 "
              f"-- exe identity is NOT verified for this run.", file=sys.stderr)
    if _fingerprint is not None:
        _fp_reference_text = (_fingerprint.describe_reference(_fp_reference)
                              if _fp_reference is not None else "worktree HEAD (unavailable)")
    else:
        _fp_reference_text = "worktree HEAD (fingerprint module unavailable)"

    if _checked is None:
        _check_staleness(args)

    # VEG-SMOKE-FLOOR-1: only active when MC2_VEGETATION_CARDS=1.
    _veg_floor_active = os.environ.get("MC2_VEGETATION_CARDS") == "1"
    _veg_floor_failures: list[str] = []  # accumulated across all missions
    _rg_failures: list[str] = []         # --require-gate, one check per child session

    # META-FIX design F (ORDER-LIVENESS floor): only active when the fixture
    # gate is set in the runner env (VEG activation-flag pattern) — non-fixture
    # runs are untouched. Absence of ORDER_LIVENESS_SUMMARY is a failure.
    _order_liveness_active = (
        os.environ.get("MC2_FIXTURE_ORDER_LIVENESS") not in (None, "", "0"))
    _order_liveness_failures: list[str] = []

    rows: list[report.Row] = []
    _resolution_failures: list[str] = []
    _gpu_failures: list[str] = []
    _pak_failures: list[str] = []
    _rules_failures: list[str] = []
    # MC2_DIAGNOSTIC_TRACE_FILE: normalise to absolute once, outside the
    # per-mission loop.  The game launches with cwd=exe_dir (not the runner
    # cwd), so a relative path would land in the deploy dir rather than the
    # runner's working directory — the MCP tool (mc2_render_state_server.py)
    # would then be unable to find it.  Absolute paths pass through unchanged.
    _exe_dir = Path(args.exe).resolve().parent
    _trace_file_raw = os.environ.get("MC2_DIAGNOSTIC_TRACE_FILE", "")
    _trace_file_abs = (
        str(_exe_dir / _trace_file_raw)
        if _trace_file_raw and not Path(_trace_file_raw).is_absolute()
        else _trace_file_raw
    )

    _cold_grace = cold_cache_extra_grace(args.exe)
    _void = ""            # why this run has no verdict: the install changed under it, or the card was taken away
    _void_as = "VOID"     # its outcome in the launch history

    for mission_index, e in enumerate(selected):
        if mission_index and not args.headless:
            # Yield to queued lanes between missions; preserve host-before-folder lock order.
            if _lease_folder is not None:
                _deploy_lease.release_lease(_lease_folder)
                _lease_folder = None
            _host_lease.release()
            if _launch:
                _launch = _new_launch()
                _launch.note(seal=_install_seal.seal_id(_seal))   # no check of its own: the stamp below says whether the first one still holds
            if not _lease_available or args.no_lease:
                _take_card(f"run_smoke {args.exe} {e.stem}")
            else:
                try:
                    _lease_folder = _take_card_and_folder(f"run_smoke {args.exe} {e.stem}", lambda wait_s: _deploy_lease.auto_acquire(
                        explicit_folder=args.exe, deploy_name=None,   # the exe, not its folder: auto_acquire takes the parent itself
                        intended_test=_intended_test, wait_s=wait_s))
                except _deploy_lease.LeaseError as _lex:
                    print(f"[runner] {_lex}", file=sys.stderr)
                    if _launch:
                        _launch.end("ENV:wait-limit", str(_lex))
                    sys.exit(6)
            _changed = _changed_since_start()
            if _changed:   # the lock was free between the missions: this mission would test another install than the ones before it
                _free_card()
                _void = f"the install changed before {e.stem} ({_changed})"
                if _launch:
                    _launch.end("VOID", _void)
                break
        # Lease heartbeat: refresh last_used timestamp at the start of each mission
        # so a multi-mission run does not go stale mid-run.
        if _lease_folder is not None and _lease_available:
            try:
                _deploy_lease.touch_lease(_lease_folder)
            except Exception:
                pass  # heartbeat failure is non-fatal

        # SMOKE-MODMISSION-ENV-GUARDS-1: pre-launch env + .fit validation for mod missions.
        _mod_ok, _mod_env, _mod_err = _modmission_env_guard(
            e, deploy_dir=Path(args.exe).resolve().parent, caller_env=os.environ)
        if not _mod_ok:
            print(_mod_err, file=sys.stderr)
            _env_miss_verdict = report.Row(
                stem=e.stem,
                verdict=_Verdict(passed=False,
                                 buckets=["env_mission_not_found"],
                                 details=[_mod_err]),
                summary=_LogSummary(),
            )
            rows.append(_env_miss_verdict)
            if args.fail_fast:
                break
            continue

        duration = args.duration if args.duration is not None else (e.duration or DEFAULT_DURATION_S)
        tier = args.tier or "adhoc"
        # Infantry loads lazily after tick 2404; a short wall-clock tier run
        # missed its sim-worker render API call even with the audit armed.
        finale_audit = args.tier == "tier1" and e.stem == "mc2_24"
        # The `resolution` tier runs one stem once per size, so its rows, logs and baseline keys carry the size.
        label = f"{e.stem}@{e.resolution}" if e.resolution else e.stem
        cfg = RunConfig(
            exe=[args.exe] + (["--editor"] if args.editor else []) + (["--objective-logistics"] if args.objective_logistics else []) + (["--identity-commanders"] if args.identity_commanders else []),
            profile=e.profile or args.profile,
            stem=e.stem,
            duration=duration,
            heartbeat_timeout_load_s=max(e.heartbeat_timeout_load or 0, HEARTBEAT_LOAD_S),   # owner 12-17: load-tolerant
            heartbeat_timeout_play_s=max(e.heartbeat_timeout_play or 0, HEARTBEAT_PLAY_S),
            grace_s=args.grace_s + _cold_grace,  # cap = duration + grace and includes load; a cold mc2_03 load took 64 s beside other engines
            allow_asset_oob=e.allow_asset_oob,
            content_error_budget=args.content_error_budget,
            # META-FIX INFRA-3: per-mission marker-bucket downgrades from the
            # manifest (allow_asset_oob analog for registered marker rows).
            marker_overrides=e.marker_overrides,
            show_window=args.show_window,
            editor=args.editor,
            ticks=max(args.ticks, 2600) if finale_audit else args.ticks,
            headless=args.headless,
            env_extra={
                "MC2_SMOKE_SEED": "0xC0FFEE",
                # META-FIX design A: force the read-only mover-registry
                # coherence audit ON for tier runs (same spirit as
                # MC2_DEBUG_STATE_DUMP in the canonical command — shipping
                # default stays OFF). Any [MOVER_COHERENCE] VIOLATION line
                # red-flags the mission via the mover_coherence marker bucket.
                **({"MC2_MOVER_COHERENCE_AUDIT": "1"} if args.tier and e.stem != args.quiet_sample else {}),
                # G7b overlap audit (dev selector, shipped OFF): ON in tier1 and smoke-lite. It aborts on the first
                # [SIM_OVERLAP v1] VIOLATION, which the sim_overlap_violation marker bucket turns red.
                # A caller-set level (2 = render-owns fence, 3..52 = jitter) wins, so a lane can run the stronger audit.
                **({"MC2_SIM_OVERLAP_AUDIT": os.environ.get("MC2_SIM_OVERLAP_AUDIT") or "1"} if args.tier == "tier1" or args.lite else {}),
                **({"MC2_SMOKE_FIXED_TIMESTEP": "1", "MC2_SIM_SPEED": "4"} if finale_audit else {}),
                **({"MC2_SIM_SPEED": str(args.sim_speed)} if args.sim_speed else {}),
                **(render_resolution.tier_size_env(tier, e.resolution) if e.resolution or args.tier == "resolution" or args.show_window
                   else {"MC2_WIDTH": os.environ.get("MC2_WIDTH") or "854", "MC2_HEIGHT": os.environ.get("MC2_HEIGHT") or "480"}),   # a perf lane sets both to measure at 1080p
                # SMOKE-MODMISSION-ENV-GUARDS-1: inject MC2_ACTIVE_MOD/MC2_MOD_DEPS
                # from manifest (already validated by _modmission_env_guard above).
                **_mod_env,
                # MC2_DIAGNOSTIC_TRACE_FILE is always absolute (computed above)
                # so the engine writes to _exe_dir/debug_state/... regardless
                # of where the smoke runner is invoked from.
                **({"MC2_DIAGNOSTIC_TRACE_FILE": _trace_file_abs} if _trace_file_abs else {}),
                # Propagate PatchStream env vars from parent if set —
                # subprocess.Popen's env arg replaces the inherited env
                # entirely, so vars not explicitly listed get dropped.
                # Gates the table marks smokePassthrough (Gates/gate_table.cpp); the list is
                # generated from the table, never hand-kept here.
                **{k: v for k, v in os.environ.items() if k in _SMOKE_PASSTHROUGH},
            },
        )
        if args.lite:
            # W82: pan across cached props and abort if registry liveness regresses.
            cfg.env_extra.update(MC2_STATIC_STALE_DROP_FATAL="1",
                                 MC2_REGFLUSH_GUARD2="1", MC2_CAM_SMOOTH_TEST="1")
        if args.quiet_sample and e.stem != args.quiet_sample:
            cfg.env_extra.update(MC2_VULKAN_VALIDATION="1", MC2_DEBUG_STATE_DUMP="1", MC2_DIAG_TAGS="CONFIG,BUILD,DEVICE")
        # The runner adds the PERF_COUNTERS / CULL_PARITY diag tags (smoke_lib/runner.py); the default-build quiet sample mission keeps them off.
        cfg.quiet_default = bool(args.quiet_sample) and e.stem == args.quiet_sample
        if args.capture_bookmark:
            from run_visual_capture import smoke_capture
            cfg.env_extra.update(smoke_capture(args.capture_bookmark, e.stem, args.capture_out))
        # SMOKE-GATE-GUARD-1 / HARNESS-HYGIENE-3: ENV-DROP guard, corrected.
        #
        # THE OLD DIAGNOSIS WAS WRONG. This guard used to flag every MC2_* var
        # that was set in the shell but absent from the env_extra "allowlist",
        # on the stated grounds that it would be "silently dropped by the Popen
        # env-replacement". Reader source says otherwise: smoke_lib/runner.py
        # builds the child env with os.environ.copy() and then .update()s it,
        # so ambient MC2_* vars DO reach mc2.exe. Nothing is stripped. The
        # allowlist rows that copy os.environ values into env_extra are no-ops.
        #
        # The cost of the wrong diagnosis was real: the guard hard-stopped
        # legitimate A/B runs (an OFF arm setting MC2_GPU_DRIVEN_WATER=0 is
        # exactly the thing you want to be able to do) while explaining itself
        # with a mechanism that does not exist.
        #
        # The guard now distinguishes two cases:
        #   (a) UNDRIVEABLE -- the runner genuinely overwrites, deletes, or
        #       supersedes the ambient value (runner.FORCED_ENV / POPPED_ENV /
        #       a conflicting env_extra). Setting it does nothing, so a PASS
        #       would grade a configuration that never executed. FAIL CLOSED.
        #   (b) DELIBERATE -- the var passes through untouched. That is a
        #       legitimate run configuration, not an error. RECORD it (so the
        #       manifest says what was actually measured) and proceed.
        _undriveable = _smoke_runner.undriveable_ambient(os.environ, cfg.env_extra)
        # Harness-only knobs (MC2_CURSOR_NO_PARK, ...) and typos are not gates: the runner does not forward them
        # (the engine runs under MC2_CONFIG_STRICT=1) and says so here.
        _all_unregistered = _smoke_runner.unregistered_ambient(os.environ, cfg.env_extra)
        _unregistered = _smoke_runner.reportable_unregistered(os.environ, cfg.env_extra)  # harness plumbing is dropped silently
        if _unregistered:
            _env_manifest["dropped_unregistered_env"] = dict(_all_unregistered)  # full dropped set, harness names included
            print(
                f"[runner] [ENV-DROPPED] WARNING: {len(_unregistered)} ambient MC2_* name(s) are not gates in "
                f"Gates/gate_table.json and are NOT forwarded to mc2.exe (the run does NOT test them): "
                + ", ".join(f"{k}={v}" for k, v in sorted(_unregistered.items()))
                + ". Register the gate, or pass --strict-env to fail instead.",
                file=sys.stderr,
            )
            if getattr(args, "strict_env", False):
                print("[runner] [ENV-DROPPED] FATAL (--strict-env): refusing to run with dropped MC2_* names: "
                      + ", ".join(sorted(_unregistered)), file=sys.stderr)
                sys.exit(2)
        _ambient_gates = sorted(
            k for k in os.environ
            if k.startswith("MC2_") and k not in _undriveable and k not in _all_unregistered
        )
        if _ambient_gates:
            # Case (b). Not an error -- but never silent: an unrecorded ambient
            # var is how three scrubbed gates rode into dozens of captures
            # (see scripts/mc2_env_pin.py).
            _env_manifest["ambient_mc2_env"] = {
                k: os.environ[k] for k in _ambient_gates
            }
            print(
                f"[runner] [ENV-DECLARED] {len(_ambient_gates)} ambient MC2_* "
                f"var(s) will reach mc2.exe and are recorded in the run "
                f"manifest: "
                + ", ".join(f"{k}={os.environ[k]}" for k in _ambient_gates),
                file=sys.stderr,
            )
        for _dk, (_amb, _eff, _why) in sorted(_undriveable.items()):
            print(
                f"[runner] [ENV-DROP] WARNING: {_dk}={_amb!r} is set in your "
                f"shell but the harness cannot DRIVE it -- {_why}; the engine "
                f"will see {_eff!r}.",
                file=sys.stderr,
            )
        # DETERMINISM-RATCHET-2: a WARNING is not enough, and a prior session is
        # the proof. A tier1 command has printed "PASS (5/5)" alongside a
        # DEPLOY_FINGERPRINT MISMATCH for six different lanes -- a stderr line
        # nobody reads is indistinguishable from no line at all, and the run
        # still ends in a green verdict that gets cited as evidence.
        #
        # So for the UNDRIVEABLE set only, refuse to start. Costs nothing on a
        # normal run: this fires only when a var is ACTUALLY set AND actually
        # cannot be delivered.
        if _undriveable and not getattr(args, "allow_env_drop", False):
            print(
                f"\n[runner] [ENV-DROP] FATAL: {len(_undriveable)} MC2_* var(s) "
                f"set in the environment cannot be DRIVEN by this harness: "
                f"{', '.join(sorted(_undriveable))}.\n"
                f"[runner] Refusing to run -- a PASS here would grade a "
                f"configuration that was never applied.\n"
                f"[runner] Fix: these are overwritten/deleted by "
                f"scripts/smoke_lib/runner.py (FORCED_ENV / POPPED_ENV) or by "
                f"this run's env_extra. Unset them, drive them via env_extra, "
                f"or pass --allow-env-drop if you genuinely want them ignored.",
                file=sys.stderr,
            )
            # sys.exit, NOT `return`: main() terminates via sys.exit() and its
            # return value is discarded by the `main()` call at module scope, so
            # a bare `return 2` prints FATAL and then exits 0 -- a red message
            # with a green exit code, which is the precise failure this ratchet
            # exists to prevent. (Caught by checking the exit code instead of
            # trusting the message.)
            sys.exit(2)

        # Clear the file-sink probe log next to mc2.exe before each mission
        # so each run captures its own probe events.  See gos_terrain_indirect
        # PROBE_LOG / RING_SINK in the engine: ring-buffer / cmd-patch /
        # overshoot / near-clip-w / recipe-spread tripwires.
        ring_sink_path = Path(cfg.exe[0]).resolve().parent / "ring_trace.log"
        try:
            ring_sink_path.unlink(missing_ok=True)
        except Exception:
            pass

        print(f"[runner] running {label} (tier={tier} duration={duration})",
              file=sys.stderr)
        crash_watch = _crash_delta.Watch(Path(cfg.exe[0]).resolve().parent)
        _child_started_at = time.time()
        try:
            if args.runtime_bridge or args.runtime_bridge_script or os.environ.get("MC2_BRIDGE") == "1":
                from scripts.smoke_lib.runtime_bridge import RuntimeBridge
                bridge_output = Path(cfg.exe[0]).resolve().parent / "debug_state/latest_runtime_bridge.json"
                with RuntimeBridge(bridge_output, args.runtime_bridge_script) as bridge:
                    cfg.env_extra.update(bridge.environment)
                    result = run_one(cfg)
                print(f"[runner] runtime bridge: {bridge_output}", file=sys.stderr)
            else:
                # Normal harness launches cannot inherit a dev socket selector.
                cfg.env_extra.update(MC2_BRIDGE="0", MC2_BRIDGE_PORT="0", MC2_BRIDGE_SESSION="")
                result = run_one(cfg)
        except _host_lease.HostLeaseBusy as _busy:   # the last look before the launch: the card is gone, or the owner plays. No game ran.
            print(f"[runner] ERROR: {_busy}", file=sys.stderr)
            if _launch:
                _launch.end("ENV:lease-lost" if _host_lease.lost_lease() else "ENV:wait-limit", str(_busy))
            sys.exit(getattr(_busy, "rc", 4))
        _lost = _lost_card()
        # The game is gone, so the card goes to the next in line; only the report is left. --capture-bookmark starts a second game below.
        _holders = _smoke_stall.lease_holders() if _smoke_stall.is_stall(result.summary, result.killed_by_timeout) else ""
        if _launch:
            _ready_ms = result.summary.mission_ready_ms     # on the game's own clock, which starts with the game; None = the mission never became ready
            _launch.note(game_start=result.spawned_at, game_exit=result.exited_at, log=str(artifact_dir),
                         ready=result.spawned_at + _ready_ms / 1000 if _ready_ms is not None and result.spawned_at else None)
            _launch_results.append((_launch, result))
        if _queue_on and not (args.headless or args.capture_bookmark):
            _free_card()
            if mission_index == len(selected) - 1:
                _host_lease.game_over()      # a lane's group of games whose last one this was
        _changed = _changed_since_start()
        if _lost:
            _void, _void_as = f"the graphics card was taken from this run while {e.stem} ran: {_lost}", "ENV:lease-lost"
        elif _changed:
            _void = f"the install changed while {e.stem} ran ({_changed})"
        if args.require_gate:
            # Verify this child's own dump before the next mission overwrites it.
            _rg_failures.extend(f"{e.stem}: {_f}" for _f in _require_gate_failures(
                args.require_gate, _render_state_dir(args.exe), _child_started_at))
        for _bundle, _reason in crash_watch.new_real():
            print(f"[runner] [CRASH_BUNDLE] {label}: {_bundle} ({_reason})", file=sys.stderr)
            result.verdict.buckets.append("crash_bundle")
            result.verdict.details.append(f"{_bundle} ({_reason})")
            result.verdict.passed = False
        if e.stem == args.quiet_sample:
            (artifact_dir / "quiet_sample.json").write_text(json.dumps({
                "mission": e.stem, "env_extra": cfg.env_extra,
                "ambient": {k: v for k, v in os.environ.items() if k in (_smoke_runner.known_gate_names() or ())},
                "passed": result.verdict.passed,
            }), encoding="utf-8")
        if args.capture_bookmark:
            smoke_capture(args.capture_bookmark, e.stem, args.capture_out, verify=True, exe=cfg.exe[0])
            if not _void and _lost_card():
                _void, _void_as = f"the graphics card was taken from this run while it captured {e.stem}: {_lost_card()}", "ENV:lease-lost"

        # Deploy-fingerprint scan of the captured log. A mismatch/absence sets
        # _fp_hard_fail, which clears `passed` at the end of main() unless
        # MC2_SMOKE_REQUIRE_FINGERPRINT=0 (see the _fp_require site).
        if _fingerprint is not None:
            try:
                _fp = _fingerprint.parse_fingerprint(result.stdout_text)
                _fp_lines, _fp_bad = _fingerprint.check_fingerprint(
                    _fp, _fp_expected_sha, repo_root=ROOT,
                    reference=_fp_reference, exe_path=args.exe)
                _fp_checks.append({"mission": label, "hard_fail": _fp_bad,
                                   "lines": _fp_lines})
                _fp_hard_fail = _fp_hard_fail or _fp_bad
                for _l in _fp_lines:
                    print(f"[runner] {_l}", file=sys.stderr)
            except Exception as _fpe:
                # SMOKE-DEPLOY-TRAP-1: "check skipped" used to leave
                # _fp_hard_fail untouched, so a raising check produced a clean
                # PASS on an unverified exe -- the same lie as a silent
                # mismatch. An unverifiable exe is a failed verification.
                _fp_hard_fail = True
                _fp_checks.append({"mission": label, "hard_fail": True,
                                   "lines": [f"DEPLOY_FINGERPRINT: check FAILED: {_fpe!r}"]})
                print(f"[runner] [DEPLOY_FINGERPRINT] check FAILED (treated as "
                      f"mismatch): {_fpe!r}", file=sys.stderr)

        # SMOKE-CRASH-SILENT-EVIDENCE-1: on an external-termination / freeze
        # verdict, capture cheap environment evidence (exit code, event-log TDR /
        # AppError / WER hints, minidump presence, concurrent mc2.exe, GPU/driver,
        # phase, stdout+heartbeat tail) so the flake can be classified. Strictly
        # post-verdict and best-effort — never touches the verdict.
        if _crash_evidence is not None and (
                set(result.verdict.buckets) & _crash_evidence.EVIDENCE_BUCKETS):
            try:
                _crash_evidence.capture(
                    label, result, Path(cfg.exe[0]), artifact_dir,
                    enum_procs_fn=_enum_mc2_processes)
                print(f"[runner] [CRASH_EVIDENCE] {label}: wrote "
                      f"{label}.crash_evidence.json (exit={result.exit_code} "
                      f"buckets={','.join(result.verdict.buckets)})", file=sys.stderr)
            except Exception as _cee:
                print(f"[runner] [CRASH_EVIDENCE] capture skipped: {_cee}",
                      file=sys.stderr)

        key = baselines.key(cfg.profile, label, tier, duration)
        delta = baselines.destroys_delta(baseline_data, key, result.summary.destroys)

        _asked = render_resolution.asked_size(tier, e.resolution, cfg.env_extra)
        if _asked:
            # The size must have reached the engine: a clamped or ignored request would make this tier green without testing the size.
            _asked_w, _asked_h = _asked
            if f"[RESOLUTION] Pre-window: {_asked_w}x{_asked_h} (from MC2_WIDTH/MC2_HEIGHT env)" not in result.stdout_text:
                _resolution_failures.append(f"{label}: the engine log has no '[RESOLUTION] Pre-window: {_asked_w}x{_asked_h}' line")
        # The GPU the run asked for must be the one the engine logged ([VK_PROFILE] device): routing that does not reach the device pick is red.
        # --headless opens no GPU device, so there is no device line to route (W133 --sim: the routing HARD FAIL turned every headless
        # determinism row red; sim_determinism.headless_exit_ok refuses any HARD FAIL line).
        _gpu_msg = gpu_routing_failure(
            args.headless, {**os.environ, **cfg.env_extra}, bool(args.show_window or os.environ.get("MC2_SMOKE_VISIBLE")),
            [p.device for p in result.summary.vk_profile], result.stdout_text)
        if _gpu_msg:
            _gpu_failures.append(f"{label}: {_gpu_msg}")
        # A pak-default install must serve stock assets from the pak (deploy log OK, [VFS] mount eligible>0, fst_opens=0).
        _pak_failures += [f"{label}: {m}" for m in _pak_gate.pak_failures(Path(args.exe).resolve().parent, result.stdout_text)]
        # Non-default game rules change the sim: refuse the run unless the caller opted in (FABLE 1120d P1-a).
        if not (args.allow_nondefault_rules or os.environ.get("MC2_SMOKE_ALLOW_NONDEFAULT_RULES") == "1"):
            for _rd in _nondefault_rules(result.stdout_text):
                _rules_failures.append(f"{label}: [GAME_RULES] snapshot shows non-default rules: {_rd}")
        # The options the engine saw: the exe's options.cfg plus the MC2_OPTIONS_OVERRIDE of this run's environment (the runner passes the
        # ambient environment through and applies cfg.env_extra last).
        _options = render_options_pin.record(Path(args.exe).resolve().parent, {**os.environ, **cfg.env_extra})
        for _pw in result.verdict.warnings:
            print(f"[runner] [PERF_COUNTER_WARN] {label}: {_pw}", file=sys.stderr)
        if not result.verdict.passed and _smoke_stall.is_stall(result.summary, result.killed_by_timeout):
            print(_smoke_stall.line(label, _smoke_stall.last_stage(result.summary), result.walltime_s, _holders),
                  file=sys.stderr)
        rows.append(report.Row(stem=label, verdict=result.verdict, exit_code=result.exit_code,
                               summary=result.summary, destroys_delta=delta or 0,
                               render_options=_options["values"]))

        if not result.verdict.passed or args.keep_logs:
            _kept_log = (f"[runner] [DEPLOY_FINGERPRINT] reference: {_fp_reference_text}\n"
                         + result.stdout_text)
            if _fp_checks and _fp_checks[-1]["mission"] == label:
                _kept_log += "\n" + "\n".join(_fp_checks[-1]["lines"]) + "\n"
            (artifact_dir / f"{label}.log").write_text(_kept_log, encoding="utf-8", errors="replace")
            # Snapshot the probe file-sink alongside the regular log.  Survives
            # across runs (the per-mission unlink above resets it for next).
            try:
                if ring_sink_path.exists():
                    (artifact_dir / f"{label}.ring_trace.log").write_text(
                        ring_sink_path.read_text(encoding="utf-8", errors="replace"),
                        encoding="utf-8", errors="replace")
            except Exception as exc:
                print(f"[runner] could not snapshot ring_trace.log: {exc}", file=sys.stderr)
        if args.baseline_update and result.verdict.passed:
            baseline_data.setdefault(key, {})["destroys"] = {
                "mean": result.summary.destroys, "stddev": 0, "samples": 1,
                "updated": timestamp,
            }
            # An informational record for whoever reads tests/smoke/baselines.json (a perf comparison starts from these numbers): no grader reads it, so a
            # run is never red for being slower than this; only `destroys` above is compared.
            baseline_data[key]["perf"] = {
                "avg_fps": result.summary.perf.avg_fps,
                "p1low_fps": result.summary.perf.p1low_fps,
                "peak_ms": result.summary.perf.peak_ms,
                # The fps means this drawable size: a pinned tier is recorded at the pinned size, the others at whatever options.cfg said.
                "resolution": (lambda s: f"{s[0]}x{s[1]}" if s else "install options.cfg size")(render_resolution.asked_size(tier, e.resolution)),
            }

        # VEG-SMOKE-FLOOR-1: check vegetation output contract when gate is active.
        # Only fires when MC2_VEGETATION_CARDS=1; never affects non-veg smoke runs.
        if _veg_floor_active and _options["values"]["ShadowQuality"] != 0 and _options["values"].get("BaseQuality", 2) == 2:
            _veg = _parse_veg_summary(result.stdout_text)
            _veg_fails = _check_veg_floor(e.stem, _veg)
            for _vf in _veg_fails:
                print(f"[runner] {_vf}", file=sys.stderr)
                _veg_floor_failures.append(_vf)
            if _veg:
                print(
                    f"[runner] [VEG-SMOKE-FLOOR] {e.stem}: "
                    f"instance_count={_veg['instance_count']} "
                    f"draw_calls={_veg['draw_calls']} "
                    f"flush_reason={_veg['flush_reason']} "
                    f"{'PASS' if not _veg_fails else 'FAIL'}",
                    file=sys.stderr)
            else:
                print(f"[runner] [VEG-SMOKE-FLOOR] {e.stem}: VEG_SUMMARY absent",
                      file=sys.stderr)

        # META-FIX design F: order-liveness floor (fixture-armed runs only).
        if _order_liveness_active:
            _ol = _parse_order_liveness_summary(result.stdout_text)
            _ol_fails = _check_order_liveness_floor(e.stem, _ol)
            for _of in _ol_fails:
                print(f"[runner] {_of}", file=sys.stderr)
                _order_liveness_failures.append(_of)
            if _ol:
                print(
                    f"[runner] [ORDER-LIVENESS] {e.stem}: "
                    f"issued_move={_ol['issued_move']} moved={_ol['moved']} "
                    f"refused={_ol['refused']} stalled={_ol['stalled']} "
                    f"verdict={_ol['verdict']} "
                    f"{'PASS' if not _ol_fails else 'FAIL'}",
                    file=sys.stderr)
            else:
                print(f"[runner] [ORDER-LIVENESS] {e.stem}: "
                      f"ORDER_LIVENESS_SUMMARY absent", file=sys.stderr)

        # META-FIX design A: advisory liveness scan — when the coherence audit
        # was armed for this mission (tier force-set or operator env), the
        # process-exit summary line must appear; its absence means the audit
        # never ran (mission died pre-first-tick, or the gate was dropped).
        # WARN only — never touches the verdict (the VIOLATION marker bucket
        # is the red path).
        _coh_armed = bool(args.tier) or (
            os.environ.get("MC2_MOVER_COHERENCE_AUDIT") not in (None, "", "0"))
        if _coh_armed:
            if "[MOVER_COHERENCE] summary" in result.stdout_text:
                _coh_m = re.search(
                    r"\[MOVER_COHERENCE\] summary checked=(\d+) violations=(\d+) "
                    r"advisories=(\d+) audits=(\d+)", result.stdout_text)
                if _coh_m:
                    print(f"[runner] [MOVER-COHERENCE] {e.stem}: "
                          f"checked={_coh_m.group(1)} "
                          f"violations={_coh_m.group(2)} "
                          f"advisories={_coh_m.group(3)} "
                          f"audits={_coh_m.group(4)}", file=sys.stderr)
            else:
                print(f"[runner] [MOVER-COHERENCE] WARN {e.stem}: audit armed "
                      f"but no [MOVER_COHERENCE] summary line — audit never "
                      f"ran (advisory)", file=sys.stderr)

        if args.fail_fast and not result.verdict.passed:
            print(f"[runner] --fail-fast: stopping at {e.stem}", file=sys.stderr)
            break

        if _void:
            break

        # 2s grace for PDB lock release before next spawn.
        if e is not selected[-1]:
            import time as _t; _t.sleep(2)

    # SMOKE-DEPLOY-TRAP-1: collect RUN-LEVEL failures BEFORE rendering. The
    # report used to be written here, ahead of the fingerprint verdict below,
    # so report.md/report.json (and the get_latest_smoke_report() MCP tool that
    # serves them) recorded "result=PASS (5/5 passed)" for a run that exited 1
    # because it had smoked the wrong binary. The exit code was honest; the
    # artifact people actually quote was not -- and quoting the artifact is
    # exactly what the eight trapped lanes did.
    _run_failures: list[str] = []
    if _fp_require and _fp_hard_fail:
        _run_failures.append(
            f"DEPLOY_FINGERPRINT: the smoked exe failed verification against "
            f"{_fp_reference_text}. The mission results do not verify that reference.")

    if _void:
        _run_failures.append(f"VOID: {_void}. This is no verdict: run it again.")
    if _resolution_failures:
        _run_failures.append("RESOLUTION: " + "; ".join(_resolution_failures))
    if _gpu_failures:
        _run_failures.append("GPU: " + "; ".join(_gpu_failures))
    if _pak_failures:
        _run_failures.append("PAK: " + "; ".join(_pak_failures))
    if _rules_failures:
        _run_failures.append("RULES: " + "; ".join(_rules_failures))
    if args.require_gate and not _rg_failures and not rows:
        _rg_failures.append("no mission ran, so no child dump was checked")

    _diag_failure = ""
    _diag_summary = ""
    # Diag-state check: verify V2 schema + shutdown dump + CONFIG trace event.
    # Advisory by default; MC2_SMOKE_REQUIRE_DIAG_STATE=1 = hard fail on any
    # failed check. Only runs when MC2_DEBUG_STATE_DUMP=1 was active.
    try:
        _diag_require = os.environ.get("MC2_SMOKE_REQUIRE_DIAG_STATE") == "1"
        _diag_dump_active = os.environ.get("MC2_DEBUG_STATE_DUMP") == "1" or bool(args.quiet_sample)
        if _diag_dump_active:
            _diag_state_dir_env = os.environ.get("MC2_DEBUG_STATE_DUMP_DIR", "")
            _diag_state_dir = (Path(_diag_state_dir_env)
                               if _diag_state_dir_env
                               else Path(args.exe).resolve().parent / "debug_state")
            _diag_latest = _diag_state_dir / "latest_render_state.json"

            _diag_checks: list[str] = []  # one line per check: PASS/FAIL + detail
            _diag_ok = True

            # --- schema check ---
            if not _diag_latest.exists():
                _diag_checks.append("FAIL latest_render_state.json not found")
                _diag_ok = False
            else:
                try:
                    _ds = json.loads(_diag_latest.read_text(encoding="utf-8"))
                    _sv = _ds.get("schema_version")
                    _dk = _ds.get("dump_kind")
                    _sid = _ds.get("session_id", "")
                    _pid = _ds.get("pid")
                    _wat = _ds.get("written_at_epoch")
                    if _sv != 2:
                        _diag_checks.append(
                            f"FAIL schema_version={_sv!r} (expected 2)")
                        _diag_ok = False
                    else:
                        _diag_checks.append("PASS schema_version==2")
                    if _dk != "shutdown":
                        _diag_checks.append(
                            f"FAIL dump_kind={_dk!r} (expected 'shutdown' after exit)")
                        _diag_ok = False
                    else:
                        _diag_checks.append("PASS dump_kind=shutdown")
                    for _field, _val in (("session_id", _sid), ("pid", _pid),
                                         ("written_at_epoch", _wat)):
                        if _val is None or _val == "":
                            _diag_checks.append(f"FAIL {_field} missing/empty")
                            _diag_ok = False
                        else:
                            _diag_checks.append(f"PASS {_field} present")
                except Exception as _je:
                    _diag_checks.append(f"FAIL cannot parse latest_render_state.json: {_je}")
                    _diag_ok = False
                    _sid = ""

            # --- CONFIG event check (diagnostic_trace.jsonl) ---
            # Relative MC2_DIAGNOSTIC_TRACE_FILE resolves from the exe dir
            # (engine CWD), not the runner CWD.  Absolute paths pass through.
            _trace_env = os.environ.get("MC2_DIAGNOSTIC_TRACE_FILE", "")
            if _trace_env:
                _tp = Path(_trace_env)
                _trace_path = _tp if _tp.is_absolute() else Path(args.exe).resolve().parent / _tp
            else:
                _trace_path = _diag_state_dir / "diagnostic_trace.jsonl"
            if _trace_path.exists():
                try:
                    _trace_lines = _trace_path.read_text(
                        encoding="utf-8-sig", errors="replace").splitlines()
                    # utf-8-sig strips a leading BOM if present (guards against
                    # stale trace files written by the now-fixed _wfopen bug).
                    # Scan last 200 lines for a CONFIG startup event.
                    _cfg_found = False
                    for _tline in _trace_lines[-200:]:
                        try:
                            _te = json.loads(_tline)
                            if _te.get("tag") == "CONFIG" and "diagnostic_trace_initialized" in str(_te.get("data", {})):
                                _cfg_found = True
                            elif _te.get("tag") == "DEVICE":
                                _dev = _te.get("data", {})
                                _dev = _dev.get("device") if isinstance(_dev, dict) else str(_dev)
                                _diag_checks[:] = [c for c in _diag_checks if not c.startswith("INFO gpu=")]  # trace may span runs: keep the last
                                _diag_checks.append(f"INFO gpu={_dev}")
                        except Exception:
                            continue
                    if _cfg_found:
                        _diag_checks.append("PASS diagnostic_trace.jsonl has CONFIG startup event")
                    else:
                        _diag_checks.append("FAIL no CONFIG startup event in diagnostic_trace.jsonl")
                        _diag_ok = False
                except Exception as _te:
                    _diag_checks.append(f"FAIL cannot read diagnostic_trace.jsonl: {_te}")
                    _diag_ok = False
            else:
                _diag_checks.append(
                    f"WARN diagnostic_trace.jsonl not found at {_trace_path} "
                    f"(set MC2_DIAGNOSTIC_TRACE_FILE or MC2_DIAG_TAGS to enable)")

            _diag_verdict = "PASS" if _diag_ok else "FAIL"
            _diag_lines = [f"# Diag-state check: {_diag_verdict}",
                           ""] + [f"- {c}" for c in _diag_checks]
            _diag_report_text = "\n".join(_diag_lines) + "\n"
            (artifact_dir / "diag_state_report.md").write_text(
                _diag_report_text, encoding="utf-8")

            _diag_summary = (f"[diag-state] {_diag_verdict}: "
                             + "; ".join(_diag_checks))
            if _diag_require and not _diag_ok:
                _diag_failure = ("schema/trace check failed and MC2_SMOKE_REQUIRE_DIAG_STATE=1: "
                                 + "; ".join(c for c in _diag_checks if c.startswith("FAIL")))
            print(_diag_summary, file=sys.stderr)
    except Exception as _diag_exc:  # noqa: BLE001  advisory must never break the gate
        print(f"[runner] [diag-state] skipped ({_diag_exc})", file=sys.stderr)

    _run_failures.extend(_late_run_failures(
        veg_active=_veg_floor_active, veg_failures=_veg_floor_failures,
        order_active=_order_liveness_active, order_failures=_order_liveness_failures,
        gate_failures=_rg_failures, diag_failure=_diag_failure))
    _fp_record = {"reference": _fp_reference, "description": _fp_reference_text,
                  "required": _fp_require, "hard_fail": _fp_hard_fail,
                  "checks": _fp_checks}
    md = report.render_markdown(rows, tier=args.tier or "adhoc",
                                 profile=args.profile, timestamp=timestamp,
                                 show_window=args.show_window,
                                 run_failures=_run_failures, fingerprint=_fp_record,
                                 host_wait=_host_wait)
    (artifact_dir / "report.md").write_text(md, encoding="utf-8")
    _report_json = report.render_json(rows, tier=args.tier or "adhoc",
                                      profile=args.profile, timestamp=timestamp,
                                      show_window=args.show_window,
                                      run_failures=_run_failures, fingerprint=_fp_record,
                                 host_wait=_host_wait)
    # HARNESS-HYGIENE-3: record the env the run actually executed under, so a
    # deliberate ambient gate is auditable after the fact instead of refused
    # up front. Always present (empty dict = shipped default configuration).
    if isinstance(_report_json, dict):
        _report_json["env_manifest"] = dict(_env_manifest)
        _report_json["outcome"] = "VOID" if _void else _report_json["overall_result"]
    (artifact_dir / "report.json").write_text(
        json.dumps(_report_json, indent=2), encoding="utf-8")

    if args.baseline_update and not _void:
        baselines.save(BASELINE_PATH, baseline_data)

    sys.stdout.buffer.write(md.encode("utf-8"))
    sys.stdout.buffer.write(b"\n")
    sys.stdout.buffer.flush()
    if _diag_summary:
        with open(artifact_dir / "report.md", "a", encoding="utf-8") as _rf:
            _rf.write("\n" + _diag_summary + "\n")
    # One verdict: the same _run_failures that went into report.md/report.json decide the exit code.
    passed = all(r.verdict.passed for r in rows) and (menu_canary_rc in (None, 0)) and not _run_failures

    for _label, _items in (("VEG-SMOKE-FLOOR", _veg_floor_failures if _veg_floor_active else []),
                           ("ORDER-LIVENESS", _order_liveness_failures if _order_liveness_active else []),
                           ("REQUIRE_GATE", _rg_failures),
                           ("DIAG_STATE", [_diag_failure] if _diag_failure else [])):
        if _items:
            print(f"[runner] [{_label}] HARD FAIL: {len(_items)} check(s) failed", file=sys.stderr)
            for _item in _items:
                print(f"[runner]   {_item}", file=sys.stderr)

    # Fingerprint mismatch/absence => hard failure. This is ON BY DEFAULT
    # (DEPLOY-FINGERPRINT-DEFAULT-ON-1); MC2_SMOKE_REQUIRE_FINGERPRINT=0 opts
    # out for the narrow case of deliberately smoking an external prebuilt exe.
    # Enforced by scripts/check-smoke-fingerprint-honesty.py -- do not weaken
    # the default without updating that contract check.
    if _fp_require and _fp_hard_fail:
        print("[runner] [DEPLOY_FINGERPRINT] HARD FAIL: smoke ran an exe whose "
              f"identity failed verification against {_fp_reference_text}.", file=sys.stderr)
        passed = False

    if _resolution_failures:
        print(f"[runner] [RESOLUTION] HARD FAIL: {'; '.join(_resolution_failures)}", file=sys.stderr)
        passed = False

    # GPU routing mismatch (run_smoke "RUN INVALID (GPU routing)"): report.md already says FAIL; the exit code must too
    # (W131/W132: the laptop forced AMD on a 1050 Ti, the report said FAIL, the exit was 0 and merge_gate recorded PASS).
    if _gpu_failures:
        print(f"[runner] [GPU] HARD FAIL: {'; '.join(_gpu_failures)}", file=sys.stderr)
        passed = False

    if _pak_failures:
        print(f"[runner] [PAK] HARD FAIL: {'; '.join(_pak_failures)}", file=sys.stderr)
        passed = False

    if _rules_failures:
        print(f"[runner] [RULES] HARD FAIL: {'; '.join(_rules_failures)}; pass --allow-nondefault-rules to run on purpose "
              f"(sim_determinism: --allow-nondefault-rules)", file=sys.stderr)
        passed = False

    # Post-verdict cockpit hook (S2).  Verdict is already frozen above.
    # Any exception here is swallowed by cockpit.write_cockpit_artifacts;
    # it never changes the exit code.
    if _cockpit is not None:
        _cockpit.write_cockpit_artifacts(
            artifact_dir,
            exe_path=args.exe,
            tier=args.tier or "adhoc",
            profile=args.profile,
            missions=[r.stem for r in rows],
            durations={r.stem: (args.duration or DEFAULT_DURATION_S) for r in rows},
            result="PASS" if passed else "FAIL",
            source="smoke",
        )

    for _row, _result in _launch_results:
        _row.end(_void_as if _void else "PASS" if _result.verdict.passed and not _run_failures else "FAIL",
                 _void or ",".join(_result.verdict.buckets) or "; ".join(_run_failures))
    if _void:
        print(f"[runner] VOID: {_void}; this run has no verdict, run it again", file=sys.stderr, flush=True)
        sys.exit(RC_VOID)
    sys.exit(0 if passed else 1)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Game-owned process and data helpers the merge gate needs (decouple 12-17, C-0 item 5).

WHY: scripts/merge_gate.py (game) imported git_bash, run_logged and data_fingerprint_check from tools/lane_merge.py, which
moves to the orchestration repo (A:/Games/mc2-orch-src). That was the only game->orch import. The three helpers (and the
fingerprint helpers they use) now live here; lane_merge re-exports them, so its callers and tests are unchanged.
Nothing here may import an orchestration module (tools/lane_*, tools/ops/*): scripts/tests/test_gate_proc.py enforces it.
"""
from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import re
import time
from collections import deque
from contextlib import nullcontext

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
_TOOLS = os.path.normpath(os.path.join(HERE, "..", "tools"))
if _TOOLS not in sys.path:
    sys.path.append(_TOOLS)   # sim_determinism (game); appended so it never shadows a caller's own tools tree
import console_child  # noqa: E402  (windowless console children)
from smoke_lib.paths import MERGE_GATE_INSTALL  # noqa: E402


def failure_line(line):
    """Keep pytest/doctest names and source locations even before a long tail (same rule as tools/lane_precheck.failure_line)."""
    return bool(re.search(r"FAILED|FAIL:|ERROR|VIOLATION|PERF_COUNTER_WARN|test case:|TEST CASE:|\.(?:py|cpp|h)[:(]\d+", line))


def run_logged(root, cmd, env=None, log_path=None, full_output=False, row=None, silent_s=None, tick_s=10.0):
    """Stream merged child output to the console and optional persistent log; retain a short failure tail.
    A child silent for row_watchdog's limit (no output, no CPU, no process churn) is killed and returns rc 125 with a HANG report
    (owner 12-17 12:18: contracts checks fail/hang loudly; merge-1217-115639 sat 600 s silent)."""
    import threading
    import row_watchdog  # noqa: PLC0415  (scripts/, on sys.path above)
    if log_path:
        os.makedirs(os.path.dirname(os.path.abspath(log_path)), exist_ok=True)
    row = row or os.path.basename(str(cmd[1] if len(cmd) > 1 else cmd[0]))
    env = dict(env if env is not None else os.environ, PYTHONUNBUFFERED="1")
    with open(log_path, "a", encoding="utf-8") if log_path else nullcontext() as log:
        with console_child.run_console(subprocess.Popen, cmd, cwd=root, env=env,
                                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                       text=True, encoding="utf-8", errors="replace") as child:
            stopped = threading.Event()
            started = time.monotonic()
            silence = row_watchdog.Silence(child.pid, silent_s)
            last = deque(maxlen=row_watchdog.TAIL_LINES)
            hung = []
            def heartbeat():
                beat = started
                while not stopped.wait(tick_s):
                    quiet = silence.poll()
                    if quiet is not None:
                        report = row_watchdog.hang_report(row, child.pid, quiet, [ln.rstrip("\n") for ln in last], silence.limit)
                        hung.append(report)
                        row_watchdog.record(row, quiet, log_path or "", "run_logged")
                        row_watchdog.kill_tree(child.pid)
                        return
                    if time.monotonic() - beat >= 30:
                        beat = time.monotonic()
                        print(f"lane_merge: pid={child.pid} running secs={beat - started:.1f} silent={silence.silent_for():.0f}s", flush=True)
            threading.Thread(target=heartbeat, daemon=True).start()
            tail = deque(maxlen=None if full_output else 8)
            failures = []
            try:
                for line in child.stdout:
                    silence.output()
                    print(line, end="", flush=True)
                    if log:
                        log.write(line)
                        log.flush()
                    tail.append(line)
                    last.append(line)
                    if failure_line(line):
                        failures.append(line)
            finally:
                stopped.set()
            output = "".join(tail) if full_output else "".join(dict.fromkeys(failures + list(tail)))
            rc = child.wait()
            if hung:
                print(hung[0], flush=True)
                if log:
                    log.write(hung[0] + "\n")
                return subprocess.CompletedProcess(cmd, row_watchdog.RC_HANG, hung[0] + "\n" + output)
            return subprocess.CompletedProcess(cmd, rc, output)


def git_bash(which=shutil.which, exists=os.path.exists, environ=None) -> str:
    """The bash that runs the verify .sh scripts. WHY: CreateProcess searches System32 before PATH, so a bare
    "bash" from a Python child is the WSL launcher (fails with an HCS error on a host without a distro); the
    Git for Windows bash next to the git on PATH is the one the scripts are written for. MC2_BASH overrides."""
    env = os.environ if environ is None else environ
    if env.get("MC2_BASH"):
        return env["MC2_BASH"]
    git = which("git")
    if git:
        gitroot = os.path.dirname(os.path.dirname(os.path.normpath(git)))   # <Git>/cmd/git.exe or <Git>/bin/git.exe
        for cand in (os.path.join(gitroot, "usr", "bin", "bash.exe"), os.path.join(gitroot, "bin", "bash.exe")):
            if exists(cand):
                return cand
    found = which("bash")
    if found and "system32" not in found.lower() and "windowsapps" not in found.lower():
        return found
    return "bash"


FINGERPRINT_MISSIONS = ("mc2_01", "mc2_03", "mc2_10", "mc2_16", "mc2_24")


def recorded_data_fingerprint(root: str) -> dict | None:
    """The data_fingerprint the determinism/saveload baselines pin (the recorded baseline), or None when none records one
    or they disagree (a baseline-regeneration problem, not a pre-gate verdict)."""
    import sim_determinism as sd
    seen = {}
    for mission in FINGERPRINT_MISSIONS:
        try:
            with open(sd.baseline_path(mission), encoding="utf-8") as fh:
                fp = json.load(fh).get("data_fingerprint")
        except (OSError, ValueError):
            continue
        if fp and fp.get("digest"):
            seen.setdefault(fp["digest"], fp)
    return next(iter(seen.values())) if len(seen) == 1 else None


def candidate_data_fingerprint(root: str, install: str | None = None) -> tuple[dict | None, str]:
    """The data fingerprint for the selected install (default D:/mc2-installs/merge-gate)
    read with the candidate tree's declared overlay manifest (its tests/smoke/sim_determinism/
    data_overlay.json). -> (fingerprint, skip_reason): fingerprint is None, with a one-line reason, when there is no stock
    install to read. Read-only: it walks and hashes the install but never writes to it. The stock parts are gitignored and
    absent from a source tree, so the source tree itself can never be fingerprinted -- only the install the gate deploys to."""
    import sim_determinism as sd
    default_install = not install
    install = install or MERGE_GATE_INSTALL
    if not os.path.isdir(install):
        if default_install:
            print(f"WARN: default pre-gate install missing: {install}; data fingerprint unchecked. "
                  "Pass --install <lane-owned install> to --pre-gate.", flush=True)
        return None, f"no stock reference install at {install} to fingerprint"
    manifest = sd.load_overlay_manifest(os.path.join(root, "tests", "smoke", "sim_determinism", "data_overlay.json"))
    return sd.data_fingerprint(install, manifest), ""


def differing_stock_parts(fp: dict, base: dict) -> str:
    """The stock parts that differ between the candidate fingerprint and the baseline (the FAIL detail)."""
    got, want = set(fp.get("inputs") or []), set(base.get("inputs") or [])
    parts = []
    if (fp.get("stock_digest") or "") != (base.get("stock_digest") or ""):
        parts.append(f"stock_digest {fp.get('stock_digest')} is not the baseline's {base.get('stock_digest')}")
    parts += [f"stock part {p} is absent from the install" for p in sorted(want - got)]
    parts += [f"stock part {p} is not in the baseline" for p in sorted(got - want)]
    parts += fp.get("problems") or []
    return "; ".join(parts) or "the data fingerprint digest differs"


def data_fingerprint_check(root: str, fingerprint=None, baseline=None, install=None) -> tuple[str, str]:
    """The gate's sim data fingerprint (stock reference install + the candidate tree's declared overlay) vs the recorded
    baseline the determinism/saveload rows pin. -> (verdict, detail): 'OK' when it matches, 'FAIL' when it does not (the
    gate would go red), 'SKIPPED' when there is no recorded baseline or no stock install to read. W138h: this red only
    showed on the laptop gate, costing two extra runs (52 min)."""
    fp, skip = fingerprint(root) if fingerprint else candidate_data_fingerprint(root, install)
    if fp is None:
        return "SKIPPED", skip
    base = (baseline or recorded_data_fingerprint)(root)
    if not base:
        return "SKIPPED", "no recorded baseline data fingerprint"
    if fp["digest"] != base["digest"]:
        return "FAIL", differing_stock_parts(fp, base)
    return "OK", ""

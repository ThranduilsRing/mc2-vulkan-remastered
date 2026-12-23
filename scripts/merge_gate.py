#!/usr/bin/env python3
"""Orchestrator merge-window gate; --dry-run prints the plan without any launches.

Run after lane_merge verification. Deploy consumes that build64-ninja tree;
this gate never builds the engine a second time. Real runs require mc2-main
on claude/nifty-mendeleev, or an explicit lane-owned install for rehearsal.
Use --base for change selection, --full for the daily full sweep.

CALLERS MUST WAIT AT LEAST 10800 s (3 h) for a full gate (W113 ran 90 min); a shorter caller timeout kills it mid-stage. A first
SIGINT/SIGTERM/SIGBREAK is held until the running stage ends (finished stages stay recorded for reuse), then the gate stops.
"""
from __future__ import annotations

import argparse
import json
from contextlib import contextmanager, nullcontext, redirect_stdout, redirect_stderr
import os
from pathlib import Path
import subprocess
import shlex
import sys
import time
import shutil
import shlex
import tempfile
import hashlib
import threading
import re
import math
from concurrent.futures import ThreadPoolExecutor

import console_child
import gate_reuse
import seed_restamp

ROOT = Path(__file__).resolve().parents[1]
#: Drive holding installs and proofs. The laptop gate overrides this with a local folder.
from smoke_lib.paths import ASSET_STORE_ROOT, LANE_INSTALL_ROOTS, PROOF_ROOT, WRITE_DRIVE
from smoke_lib import crash_delta
from smoke_lib import timed_row
EROOT = os.environ.get("MC2_GATE_EROOT", WRITE_DRIVE).rstrip("/\\")


def install_parents(eroot: str | None = None) -> set:
    """Folders a gate --install may sit directly under: EROOT/mc2-installs and the lean seed's REAL parent (F-FLOOR-1217: the standing merge
    install moved next to the seed on A:/mc2-seed so make-isolated-deploy hardlinks it instead of copying 17 GB onto F:)."""
    base = Path((eroot or EROOT) + "/mc2-installs")
    out = {base.resolve()}
    try:
        out.add((base / "_lean-seed").resolve().parent)
        if eroot is None:
            out.update(Path(r).resolve() for r in LANE_INSTALL_ROOTS)
    except OSError:
        pass
    return out


#: The one determinism row that keeps a window and a GPU (a guard for the windowed path); the others run headless.
WINDOWED_DETERMINISM = "mc2_10"
HEADLESS_SAVELOAD = ("mc2_16", "mc2_24")
sys.path.insert(0, str(ROOT / "tools"))
from gate_proc import git_bash, run_logged  # noqa: E402  (game-owned; was lane_merge, decouple C-0 item 5)


# Only the visual captures need a quiet host; everything else shares the two game slots.
# The gate takes and drops the exclusive hold per stage, so a window never holds it for more than a stage (TTL 1200 s).
EXCLUSIVE_PREFIXES = ("capture-before", "capture-after")
EXCLUSIVE_TTL_S = 1200
NIGHTLY_ROOT = Path(os.environ.get("MC2_NIGHTLY_ROOT", "A:/Games/mc2-nightly"))   # scripts/nightly_gate.py runs the gate here, detached at nifty
EXCLUSIVE_SECONDS = []
FAILED_STAGES = []
ACTIVE_STATE = None
ROW_RESULTS = {}      # name -> {status, seconds, wait, device}: execute() fills it; the durable verdict reads it
TIMINGS = {}          # preparation / queue_wait / execution / cache / cleanup seconds for the verdict (promotion: lane_merge --promote)
CLEANUP_ERRORS = []   # cleanup failures: recorded beside the verdict, never change it
CRASHES = []          # real crash bundles the runtime rows left behind: {row, dir, reason}; the verdict carries them (`crashes`)
CRASH_STATUS = "FAIL: crash bundle "
VERDICT_FILE = "build64-ninja/gate-verdict.json"
PREREQUISITE = "tier1"   # the validation-enabled tier1 smoke: first game row after deploy, fail-fast


#: Gate tiers (owner 2026-11-06). 0 = every merge (--full); 1 = --nightly adds these; 2 = --weekly adds these. A tier-excluded stage is not in the
#: plan, so it is never PARTIAL; only an operator --stages/--skip filter is.
WEEKLY_SAVE_MAPS = ("mc2_03", "mc2_16", "mc2_24")   # mc2_01 (day) and mc2_10 (night) saves stay nightly


#: Owner 2026-11-08: "a SLIM mod check ... at night, but they are not critical. I'd rather let them break and do a dedicated fix."
#: mods-slim = one short load per mod, nightly only (the weekly tier runs the full `mods` battery instead). Non-blocking: its
#: per-mod PASS/FAIL is reported in the summary and the verdict's `executed` row, but it never fails the gate, never enters
#: `failed`, and promotion (lane_merge_stage.nightly_unmet) does not require it. A red row gets a dedicated fix lane.
NON_BLOCKING_STAGES = ("mods-slim", "editor", "capture-before")
MOD_BATTERY_STAGES = ("mods", "mods-slim")


def stage_tier(name):
    if name.startswith(("capture-", "compare-captures", "compare-noise")):
        return 1
    if name in NON_BLOCKING_STAGES or name in ("editor", "pytest", "unit-msvc-build"):
        return 1
    if name in ("mods", "video-decode", "mission-load-all"):
        return 2
    if name in ("tier1-full", "quiet", *("saveload-" + m for m in WEEKLY_SAVE_MAPS)):
        return 2   # p29 cuts 4 and 6: five-map breadth, the extra save maps and the quiet smoke are weekly
    return 1 if name.startswith(("determinism-", "saveload-")) or name in ("playpath", "player-path", "mission-load-13", "mission-load-all") else 0


def tier_includes(name, tier):
    """True when a scheduled `tier` run (0 per merge, 1 nightly, 2 weekly) plans `name`. The weekly tier drops mods-slim: it runs the full battery."""
    return (stage_tier(name) <= tier and not (name == "mods-slim" and tier >= 2)
            and not (name == "mission-load" and tier >= 1)
            and not (name == "mission-load-13" and tier >= 2))


def merge_visuals(scheduled, before_dir=None):
    """Declared tier-0 views never shoot a before set: capture-after plus compare-captures against --before-dir (plan() already
    aimed the compare row at it) or, without one, against automatic reuse. That compare row is only marked here; whether a stored
    set exists is decided by settle_capture_reference() on the final plan."""
    mark = {} if before_dir is not None else {"MC2_GATE_CAPTURE_REFERENCE": "1"}
    return [(n, c, dict(e, MC2_GATE_TIER="0", **(mark if n == "compare-captures" else {})))
            for n, c, e in scheduled if n in ("capture-after", "compare-captures")]


def capture_env(name, overrides, device=None):
    """The environment capture reuse keys a capture row on. Store, lookup and restore all build it here."""
    return dict(os.environ, **overrides, **gate_env(name, device))


def capture_reference(steps):
    """(command, env) naming the stored set an automatic tier-0 compare row needs, or None when the plan has no such row.
    It is the plan's FINAL capture-after row (what execute() stores under) aimed at the published install and the compare row's
    before folder, so no later plan edit (affected_plan's --env-declare, install_plan) can split the lookup from the store."""
    after = next(((c, e) for n, c, e in steps if n == "capture-after"), None)
    compare = next((c for n, c, e in steps if n == "compare-captures" and e.get("MC2_GATE_CAPTURE_REFERENCE")), None)
    if not after or not compare:
        return None
    command = list(after[0])
    command[command.index("--install") + 1] = PUBLISHED.as_posix()
    command[command.index("--out") + 1] = compare[compare.index("--compare-only") + 1]
    return command, capture_env("capture-after", after[1])


def settle_capture_reference(steps, restore=False):
    """Keep the automatic compare row only when its reference set is stored and verifies; otherwise drop it and say after-only.
    Planning (restore=False) only reads; execution (restore=True) copies the set into the before folder and clears the mark."""
    if not any(e.get("MC2_GATE_CAPTURE_REFERENCE") for _, _, e in steps):
        return steps
    import capture_reuse
    try:
        reference = capture_reference(steps)
        found = reference and (capture_reuse.restore if restore else capture_reuse.available)(reference[0], ROOT, env=reference[1])
    except (OSError, ValueError):
        found = None
    if not found:
        after = next((c[c.index("--out") + 1] for n, c, _ in steps if n == "capture-after"), "no capture-after row")
        print(f"VISUAL after-only: {after} (no reusable before set)")
        return [s for s in steps if not s[2].get("MC2_GATE_CAPTURE_REFERENCE")]
    if not restore:
        return steps
    print(f"[merge_gate] {found}")
    return [(n, c, {k: v for k, v in e.items() if k != "MC2_GATE_CAPTURE_REFERENCE"}) for n, c, e in steps]


#: mod_smoke's closing table row: | mod | mission | result | health | content / budget | note |
_MOD_RESULT_RE = re.compile(r"^(PASS|FAIL|CONTENT-FAIL|HEALTH-FAIL|INFRA)")


def mod_battery_results(output):
    """mod -> result word from tools/mod_smoke.py output (a mod passes only when every row it ran passed; a planned mod with no
    row is 'NO RESULT'). Reporting only: the stage status still comes from the child's exit code."""
    per = {m: "NO RESULT" for m in re.findall(r"^\[mod_smoke\] (\S+): mission plan", output or "", re.M)}
    for line in (output or "").splitlines():
        cells = [c.strip() for c in line.strip().strip("|").split("|")] if line.startswith("| ") else []
        if len(cells) != 6 or not _MOD_RESULT_RE.match(cells[2]):
            continue
        if per.get(cells[0]) in (None, "NO RESULT", "PASS"):
            per[cells[0]] = cells[2]
    return per


#: Nightly 03/16 determinism is one pinned run (`check --single`, p29 L23); weekly and sim-sensitive diffs keep the a/b pair.
SINGLE_RUN_DETERMINISM = ("mc2_03", "mc2_16")
#: Front end, logistics and comm video: only player-path drives them (every other smoke boots --mission under SmokeMode).
PLAYER_PATH_GLOBS = ("code/mainmenu*", "code/mc2movie*", "code/loadscreen*", "code/logisticsmainmenu*", "code/logisticssave*", "code/logisticsdata*", "code/logisticsload*",
                     "code/mechlab*", "code/mechbay*", "code/pilotready*",
                     "code/campaign*", "code/missionbegin*", "code/missionselect*", "code/*video*", "code/*movie*", "code/*menu*",
                     "code/*campaign*", "code/*mod*", "code/*logistics*", "guiruntime/*", "mods/*", "data/campaign*",
                     "code/*launcher*", "code/*options*", "launcher/*", "scripts/*launcher*",
                     "gameos/gameos/*video*", "gameos/gameos/*movie*", "scripts/run_player_path.py")


#: Diffs that can break the Mission Editor build (nightly otherwise): its sources, shared engine headers, the platform layer and CMake.
# gameos_editor compiles most of GameOS/gameos (minus gos_render.cpp), so a new cross-file reference there breaks EditRel's link (be97f8ad3).
EDITOR_BUILD_GLOBS = ("editor/*", "gameos/gameos/*")


def editor_build_required(paths):
    import fnmatch
    return any(fnmatch.fnmatchcase(p.replace("\\", "/").lower(), g)
               for p in paths for g in EDITOR_BUILD_GLOBS)


def sim_sensitive(paths):
    """Changed paths matching tools/sim_sensitive_paths.json (the lane precheck's own sim/save list; '*' crosses '/')."""
    import fnmatch
    # the gate's own data file: resolved from this script, not ROOT (tests and the laptop gate point ROOT at a throwaway tree)
    pats = json.loads((Path(__file__).resolve().parents[1] / "tools/sim_sensitive_paths.json").read_text(encoding="utf-8"))["patterns"]
    return sorted(p for p in paths if any(fnmatch.fnmatchcase(p.replace("\\", "/"), g) for g in pats))


def promoted_stages(paths):
    """Per-merge sim pair/save and the real front-end/video witness; breadth stays nightly."""
    import fnmatch
    norm = [p.replace("\\", "/") for p in paths]
    want = set()
    if sim_sensitive(norm):
        want |= {"determinism-mc2_24", "saveload-mc2_01"}
    if any(fnmatch.fnmatchcase(p.lower(), g) for p in norm for g in PLAYER_PATH_GLOBS):
        want.add("playpath")
    return want


def laptop_sim_rows(paths):
    """Per-merge headless determinism pair and day save."""
    return ["determinism-mc2_24", "saveload-mc2_01"] if sim_sensitive(paths) else []


def promote_for_diff(steps, scheduled, planned, paths, asked, weekly):
    """-> (steps, promoted names). Re-adds the tier-filtered rows promoted_stages(paths) needs, in plan order (never over an
    operator --stages/--skip choice), and returns 03/16 determinism to the a/b pair on --weekly or a sim-sensitive diff."""
    tiered = {s[0] for s in planned}
    want = set() if asked else {n for n in promoted_stages(paths) if n not in tiered}
    promoted = {n for n, _, _ in scheduled if n in want}
    order = {s[0]: i for i, s in enumerate(scheduled)}
    keep = sorted(list(steps) + [s for s in scheduled if s[0] in promoted], key=lambda s: order.get(s[0], len(order)))
    if weekly or sim_sensitive(paths):
        keep = [(n, [a for a in c if a != "--single"] if n.startswith("determinism-") else c, e) for n, c, e in keep]
    return keep, promoted


OFFLINE_STAGES = ("contracts", "harnesses", "pytest", "unit-msvc-build", "editor")


def gate_scratch():
    """Scratch root for gate child runs: the caller's MC2_LANE_SCRATCH, else a private dir in the build tree (never C: Temp)."""
    given = os.environ.get("MC2_LANE_SCRATCH")
    if given:
        return given
    return str(ROOT / "build64-ninja" / "gate-scratch")


def gate_env(name, device=None):
    if name in OFFLINE_STAGES or name == "deploy" or name.startswith("compare-captures"):
        return {}
    return {"MC2_IN_GATE": "1", "MC2_LANE_SCRATCH": gate_scratch(), "MC2_VK_DEVICE": gate_gpu_selector()}


GATE_GPU = {}   # {"selector", "name"} of the detected gate card; write_verdict records it


def gate_gpu_selector():
    """MC2_VK_DEVICE for gate game rows: detected per host (host_lease.gate_device); an unreadable or failing detection keeps the PC default."""
    from smoke_lib import host_lease
    try:
        return host_lease.gate_device()[0]
    except RuntimeError:
        return host_lease.GATE_DEFAULT_GPU


def require_gate_gpu():
    from smoke_lib import host_lease
    selector, name = host_lease.gate_device()   # raises with the adapter list when the host has no usable / the requested GPU
    if name is None:
        raise RuntimeError("host gate GPU could not be verified (adapter list unreadable)")
    GATE_GPU.update(selector=selector, name=name)


# Last-measured stage seconds (W112) for worker balancing when no journal exists yet.
DEFAULT_STAGE_SECONDS = {"deploy": 120, "contracts": 110, "harnesses": 50, "saveload-mc2_01": 85,
                         "mods": 876, "mods-slim": 900,"tier1": 150, "tier1-full": 304, "capture-after": 70, "player-path": 180, "playpath": 200, "video-decode": 250,
                         "determinism-mc2_03": 55, "determinism-mc2_10": 120, "determinism-mc2_16": 104, "determinism-mc2_24": 95,
                         "mission-load": 160, "mission-load-13": 505}

#: Anti-regrowth charter (speed-paredown-1, owner 11-29 "We do this every week"): every gate row names its wall cost (s, merge Q
#: 11-29 or the last measured run) and the defect class it catches. A new row without an entry fails test_gate_row_charter: a
#: row that cannot name a defect class it catches does not join the gate. Keys ending in "-" cover a row family.
OWNER_CRITICAL = {"deploy", "tier1", "mission-load", "saveload-mc2_01"}
ROW_CHARTER = {
    "deploy": (120, "payload/packaging: missing, stale or unpacked assets; exe/shader provenance"),
    "contracts": (110, "static contracts: shader/layout ABI, gate registry, ratchets", "2026-11-30, 1130s pins"),
    "harnesses": (50, "C++ doctest + contract harness regressions", "2026-11-30, 1130s stubs"),
    "editor": (200, "Mission Editor build/test break (non-blocking; promoted on editor paths)"),
    "pytest": (120, "tooling regressions in the scripts/tools suite"),
    "unit-msvc-build": (300, "MSVC-only unit build break"),
    "tier1": (150, "runtime: day/night mission crash, Vulkan core+sync validation, perf counters", "2026-11-28, 1128g"),
    "tier1-full": (304, "runtime: five-map breadth (weekly)"),
    "mission-load": (160, "mission load crash/timeout on four canary maps"),
    "mission-load-13": (505, "mission load crash/timeout on the 13 slowest maps (nightly)"),
    "mission-load-all": (1200, "mission load crash on every map (nightly)"),
    "quiet": (90, "default-build log spam (weekly)"),
    "player-path": (180, "front-end walk: new campaign, logistics, load game (promoted on front-end paths)"),
    "playpath": (200, "front-end and mods_switch campaign routing", "2026-11-30, 1130t mods_switch"),
    "video-decode": (250, "video decode (weekly)"),
    "capture-": (70, "owner-sheet captures (nightly)"),
    "compare-": (30, "capture A/B drift (nightly)"),
    "determinism-": (91, "sim determinism drift (promoted on sim paths)"),
    "saveload-": (85, "save/load round trip heap corruption", "2026-11-27, 1127e"),
    "mods": (876, "full mod battery (weekly)"),
    "mods-slim": (900, "one short load per mod (nightly, non-blocking)"),
}
ROW_CHARTER = {name: entry if len(entry) == 3 else (*entry, None) for name, entry in ROW_CHARTER.items()}


#: Read-only game rows that may run on worker B's install clone (second GPU) beside the stock chain, like determinism:
#: mission-load only boots maps (--exe is remapped to the clone), so it no longer serialises 452 s behind tier1 on worker A.
CLONE_SAFE_ROWS = ()


def row_charter(name):
    """(seconds, defect class, last real catch) for a gate row, or None when undeclared."""
    return ROW_CHARTER.get(name) or next((v for k, v in ROW_CHARTER.items() if k.endswith("-") and name.startswith(k)), None)


def stage_seconds(name):
    """Seconds of `name` at the last gate that ran it (build64-ninja/gate-durations.json), else the W112 default."""
    if ACTIVE_STATE is not None:
        try:
            value = json.loads(ACTIVE_STATE.path.with_name("gate-durations.json").read_text(encoding="utf-8")).get(name)
            if isinstance(value, (int, float)) and value > 0:
                return float(value)
        except (OSError, ValueError):
            pass
    return float(DEFAULT_STAGE_SECONDS.get(name, 100 if name.startswith("saveload-") else 60))


def balance_movable(movable, load_a, load_b, seconds=None):
    """Longest-first split of rows that may run on either worker. -> (rows for A, rows for B), original order kept."""
    seconds = seconds or stage_seconds
    to_a, to_b = [], []
    for step in sorted(movable, key=lambda s: -seconds(s[0])):
        if load_a < load_b:
            to_a.append(step)
            load_a += seconds(step[0])
        else:
            to_b.append(step)
            load_b += seconds(step[0])
    return [s for s in movable if s in to_a], [s for s in movable if s in to_b]


# A red row whose child output names one of these failed on the host, not in the product: no suspect range.
INFRA_RE = re.compile(r"WinError (?:32|5|112)\b|No space left on device|not enough space on the disk"
                      r"|REFUSED: a merge gate is running|host[- ]lease[^\n]*(?:timed out|timeout)|BOX_INFRA"
                      r"|gave up after \d+ s:[^\n]*(?:host game lease|game this process did not start|timing reservation|no lease record)"
                      r"|\[runner\] VOID: "   # run_smoke exit 8: the install changed during the run, so the row has no verdict
                      r"|last_stage=lease_wait", re.I)   # GUARD lease-hog: a row that never got the lease ran nothing: a load condition


SMOKE_BAD_RE = re.compile(r"^# Smoke run .*\bresult=(?:FAIL|INVALID)\b|^> \*\*RUN INVALID", re.M)


def smoke_report_status(output):
    """'FAIL: smoke report ...' when run_smoke printed a FAIL/INVALID verdict (whatever its exit code), else None."""
    match = SMOKE_BAD_RE.search(output or "")
    return "FAIL: run_smoke reported " + match.group(0).lstrip("# >*").strip()[-60:].replace("|", "/") if match else None


def infra_status(returncode, output):
    """'INFRA (rc): <marker>' for a red child whose output carries a host/infra marker, else None."""
    match = INFRA_RE.search(output or "")
    return f"INFRA ({returncode}): {match.group(0)}" if returncode and match else None


# Owner ruling 2026-11-08: mods are not critical; a red or INFRA mods row is reported (ADVISORY: <original status>), never blocks, never reads PASS.
# mods-slim (NON_BLOCKING_STAGES above) keeps its own "ADVISORY <status> (non-blocking ...)" path; this covers the full battery.
ADVISORY_STAGES = ("mods",)
ADVISORY_PREFIX = "ADVISORY: "


def advisory_status(name, status, tier=1):
    """'ADVISORY: <status>' for a non-passing row of a non-blocking stage, else the status unchanged."""
    advisory = name in ADVISORY_STAGES or (tier == 0 and name in ("capture-after", "compare-captures"))  # GATE DIET: advisory at tier 0
    return ADVISORY_PREFIX + status if advisory and not stage_passed(status) and not status.startswith(("DRY-RUN", "SKIP")) else status


def host_infra_status(output, status):
    """A green contracts stage that printed [HOST_INFRA_ROWS] (check-contracts.sh, MC2_HOST_INFRA_OK=1 on the farm laptop) names those rows:
    'PASS (host-INFRA rows: ...)'. The rows were NOT run; the stage is green only because the host genuinely cannot run them."""
    for line in (output or "").splitlines():
        if line.startswith("[HOST_INFRA_ROWS]"):
            return "PASS (host-INFRA rows: " + line.split("]", 1)[1].strip().replace("|", "/") + ")" if status == "PASS" else status
    return status


ROWS_LINE_RE = re.compile(r"^\s*(\d+) passed, (\d+) failed, (\d+) known-correct-failure", re.M)
EXPECTED_ROWS_RE = re.compile(r"^\[CONTRACTS_EXPECTED_ROWS\] (\d+)", re.M)


def zero_rows_status(output, status, nightly=False):
    """A green contracts stage whose table counts 0 passed + 0 failed + 0 known rows checked nothing: INFRA (NOT RUN), never PASS.
    Applies when rows were expected (--nightly, or run_contracts scoped >= 1 row and tagged the output [CONTRACTS_EXPECTED_ROWS] n).
    Laptop nightly 2026-12-11: box unreachable, the PC fallback on the laptop ran 0 rows and the stage read PASS."""
    if status != "PASS":
        return status
    out = output or ""
    counts = ROWS_LINE_RE.findall(out)
    if not counts or any(int(x) for x in counts[-1]) or "[HOST_INFRA_ROWS]" in out:
        return status
    expected = sum(int(x) for x in EXPECTED_ROWS_RE.findall(out))
    if not nightly and not expected:
        return status
    return f"INFRA (0): contracts ran 0 rows (expected {expected or 'all nightly'}): NOT RUN, not a pass"


def stage_passed(status):
    return status == "PASS" or status.startswith(("REUSED:", "PASS (perf_counter-only WARN", "PASS (host-INFRA rows", ADVISORY_PREFIX,
                                                  LOAD_TIMING_PREFIX))


# owner 12-17 ("valid except for a dumbass test, is valid"): a row whose ONLY failure is a load-timing check is a WARN, not a FAIL.
# Load-timing: SLOW_LOAD, MAIN_STALL, a post-load hitch, and a hang-watchdog bundle (Crash.cpp hang_dump_body: a live-process dump; the game
# kept running). A crash bundle, a missing EXIT_REASON, a harness failure, wrong output and every other row's own FAIL stay FAIL; a game
# that never ends is still killed at its row cap and fails there.
LOAD_TIMING_PREFIX = "PASS (load-timing WARN: "
LOAD_TIMING_PROBLEM_RE = re.compile(r"^(?:SLOW_LOAD \d+ ms > \d+ ms|MAIN_STALL begin gap_ms=|frame \d+ ms > \d+ ms after load)")
HANG_BUNDLE_REASON = "main-thread hang watchdog"
PP_CASE_RE = re.compile(r"^\[PLAYER_PATH\] (\S+): (PASS|FAIL PRODUCT|FAIL HARNESS|FAIL) wall=\S+ videos=\d+ ?(.*)$", re.M)
SMOKE_HEAD_RE = re.compile(r"^# Smoke run \S+\s+tier=\S+\s+profile=\S+\s+result=(PASS|FAIL) \((\d+)/(\d+) passed\)", re.M)
SMOKE_ROW_RE = re.compile(r"^\| (\S+)\s*\| (PASS|FAIL)\s*\| ([^|]*?)\s*\|", re.M)


def smoke_hang_only(status, output, new_crashes):
    """True when a run_smoke row (scripts/smoke_lib/report.py table) failed ONLY because missions left hang-watchdog bundles: plain
    'FAIL (rc)', the last smoke run is not RUN INVALID, every mission row parsed, and every failing row's sole bucket is crash_bundle.
    The caller has already refused any non-hang bundle; a game that never recovers adds timeout/heartbeat buckets and stays FAIL."""
    if not new_crashes or not re.fullmatch(r"FAIL \(\d+\)", status or ""):
        return False
    heads = list(SMOKE_HEAD_RE.finditer(output or ""))
    if not heads or heads[-1].group(1) != "FAIL":
        return False
    tail = output[heads[-1].end():]
    if "RUN INVALID" in tail:
        return False
    rows = SMOKE_ROW_RE.findall(tail)[:int(heads[-1].group(3))]
    failing = [bucket.strip() for _, verdict, bucket in rows if verdict == "FAIL"]
    return len(rows) == int(heads[-1].group(3)) and bool(failing) and all(b == "crash_bundle" for b in failing)


def load_timing_status(name, status, output, new_crashes, read_reason=crash_delta.real):
    """(status, crashes still to red the row). A row failing only on load-timing checks reads LOAD_TIMING_PREFIX + its notes; hang-watchdog
    bundles are absorbed into that WARN only when the row is otherwise green or load-timing-only and no real crash bundle appeared."""
    if any(not r.startswith(HANG_BUNDLE_REASON) for _, r in new_crashes):
        return status, new_crashes
    notes = [f"hang-watchdog bundle {d}" for d, _ in new_crashes]
    # merge-1217-162512: tier1 mc2_10 froze 15 s on a loaded PC (pf_delta 23351, the watchdog itself 14.8 s late), then ran clean to exit.
    if not stage_passed(status) and not smoke_hang_only(status, output, new_crashes):
        last ={case: (verdict, text) for case, verdict, text in PP_CASE_RE.findall(output or "")} if name == "playpath" else {}
        failing = [text for verdict, text in last.values() if verdict != "PASS"]
        if (status != "FAIL PRODUCT" or not failing or any(verdict not in ("PASS", "FAIL PRODUCT") for verdict, _ in last.values())):
            return status, new_crashes
        problems = [p.strip() for text in failing for p in text.split("; ") if p.strip()]
        for p in problems:
            hang = p.startswith("crash bundle ") and (read_reason(Path(p[len("crash bundle "):].strip())) or "").startswith(HANG_BUNDLE_REASON)
            if not (hang or LOAD_TIMING_PROBLEM_RE.match(p)):
                return status, new_crashes
        notes = problems + [n for n in notes if not any(n.split()[-1] in p for p in problems)]
    if not notes:
        return status, new_crashes
    warn = LOAD_TIMING_PREFIX + "; ".join(notes).replace("|", "/")[:600] + ")"
    print(f"[merge_gate] {name}: {warn} (owner 12-17: a load-timing-only failure warns)", flush=True)
    return warn, []


def farm_key(command):
    """Command identity for the farm runner table; execute() swaps the --out value for a fresh directory on resume, so the key leaves it out."""
    command = list(command)
    if "--out" in command:
        i = command.index("--out") + 1
        del command[i:i + 1]
    return tuple(command)


def perf_warn_status(output):
    """'PASS (perf_counter-only WARN: ...)' when a green child printed [PERF_COUNTER_WARN] lines (scripts/run_smoke.py), else 'PASS'.

    A perf_counter-only smoke verdict (no pixel/SIMID/save/validation/content bucket) never fails a row; the numbers ride in the status."""
    notes = [l.split("[PERF_COUNTER_WARN]", 1)[1].strip() for l in (output or "").splitlines() if "[PERF_COUNTER_WARN]" in l]
    return "PASS (perf_counter-only WARN: " + "; ".join(dict.fromkeys(notes)).replace("|", "/") + ")" if notes else "PASS"


def clean_failed_outputs(state, proof):
    """Explicit preflight cleanup; receipts and passing evidence are retained."""
    root = Path(proof).resolve()
    rows = state.data['stages']
    protected = [Path(row['artefact_dir']).resolve() for row in rows.values()
                 if stage_passed(row.get('status', '')) and row.get('artefact_dir')]
    for name, row in rows.items():
        if not name.startswith('determinism-') or not row.get('status', '').startswith('FAIL'):
            continue
        source = Path(row['artefact_dir'])
        target = source.resolve()
        if target.parent != root or not target.name.startswith(name) or source.is_symlink() or source.is_junction():
            raise ValueError(f'refusing output cleanup outside proof root: {target}')
        if any(p == target or p.is_relative_to(target) for p in protected):
            raise ValueError(f'refusing cleanup of passing evidence: {target}')
        if target.exists():
            shutil.rmtree(target)
            print(f'[merge_gate] CLEAN failed output {name}: {target}; receipt retained', flush=True)


def verify_seed_bytes(target, candidate, seed, head):
    from deploy_payload import staleness_report
    def current():
        report = staleness_report(str(target), full=True)
        return report['has_manifest'] and report['version_ok'] and not report['stale'] and not report['missing']
    if current():
        return
    raise ValueError('published seed bytes differ from its manifest; deploy explicitly before preflight')


def deploy_reuse_target(name, command, install=None):
    """The install the deploy row may reuse when it already matches HEAD, else None. One rule for preflight and execute()."""
    if name != 'deploy' or '--allow-new-target' not in command:
        return None
    target = Path(command[command.index('--allow-new-target') - 1])
    return target if install is None or os.path.normcase(target) == os.path.normcase(Path(install)) else None


#: The seed whose checks preflight left out because the deploy row reuses the install; execute() runs them if that row deploys after all.
SEED_UNCHECKED = None


def seed_problems(seed, head):
    """Both seed checks (parity snapshot, manifest bytes). -> list of problems; [] = the seed may be deployed from."""
    import seed_parity
    bad = []
    try:
        seed_parity.require_seed(Path(seed))
    except (OSError, ValueError, SystemExit) as exc:
        bad.append(f'seed parity: {exc}; fix: refresh the lane seed')
    try:
        verify_seed_bytes(seed, seed, seed, head)
    except (OSError, ValueError, KeyError) as exc:
        bad.append(f'published identity {seed}: {exc}; fix: refresh the lane seed')
    return bad


def unchecked_seed_problems(head):
    """seed_problems() of the seed preflight skipped, once; [] when nothing was skipped."""
    global SEED_UNCHECKED
    seed, SEED_UNCHECKED = SEED_UNCHECKED, None
    return seed_problems(seed, head) if seed else []


PREFLIGHT_PARTS = {}          # part -> seconds of this process's preflight; gate_budget prints and alarms them
PREFLIGHT_BUDGET_SECONDS = 90


@contextmanager
def preflight_part(name):
    t0 = time.monotonic()
    try:
        yield
    finally:
        PREFLIGHT_PARTS[name] = PREFLIGHT_PARTS.get(name, 0.0) + time.monotonic() - t0


# Viewer-only compiled inputs beyond scripts/build_inputs.txt (tools/asset_viewer/CMakeLists.txt pulls Platform/, tools/common/, ui_editor/).
VIEWER_INPUT_PATHS = ("tools/asset_viewer", "tools/common", "Platform", "ui_editor")


def stale_exe(exe, head, inputs_unchanged_ok=False):
    """None when exe is current. mc2.exe must embed HEAD exactly. A side tool (asset viewer) is not relinked by a
    tooling-only commit, so with inputs_unchanged_ok an older clean sha passes when no build input
    (scripts/build_inputs.txt) and nothing under VIEWER_INPUT_PATHS changed since it."""
    from exe_fingerprint import extract, sha_agrees, build_current

    fp = extract(exe)
    bad = f"{exe} stale or dirty vs HEAD {head} (embedded sha={fp.get('sha', 'absent')})"
    if not fp.get("present") or fp.get("dirty"):
        return bad
    if sha_agrees(fp.get("sha"), head):
        return None
    if inputs_unchanged_ok and build_current(fp.get("sha"), head, ROOT, False):
        r = subprocess.run(["git", "-C", str(ROOT), "diff", "--quiet", fp["sha"], head, "--", *VIEWER_INPUT_PATHS], **console_child.child_kwargs())  # background-launch: allow windowless via console_child.child_kwargs; git viewer-input diff, never the game
        if r.returncode == 0:
            return None
    return bad


def preflight(head, install, window, steps, seed=Path(EROOT + "/mc2-installs/_lean-seed"), reuse_ok=True):
    """Offline, fail before any lease, copy, build or deployment. When the deploy row will reuse the install (it already matches HEAD, and
    reuse_ok: not --fresh), the seed is not read by this gate, so its ~9 GB are not hashed; the install's own bytes always are."""
    global SEED_UNCHECKED
    from deploy_payload import verify_published_identity, intentional_payload
    import saveload_roundtrip as saves
    import sim_determinism as sim

    SEED_UNCHECKED = None
    PREFLIGHT_PARTS.clear()
    started = time.monotonic()
    errors = []
    rebuild = f"cd {ROOT.as_posix()} && py -3 scripts/ninja_build.py"   # the gate never builds; deploy refuses a stale exe ~10 min in
    install = Path(install)
    candidate = install
    scheduled_deploy = any(n == 'deploy' and not e.get('MC2_GATE_SKIP_REASON') for n, _, e in steps)
    # An offline-only partial gate (e.g. merge_run's `--stages contracts` beside the stack's build) never runs the exe or the install, and its
    # PARTIAL verdict can never push: the exe/install identity checks belong to the full gate, which still runs them (merge-1216-162930).
    active = [n for n, _, e in steps if not e.get('MC2_GATE_SKIP_REASON')]
    offline_only = bool(active) and all(n in OFFLINE_STAGES for n in active)
    fresh = scheduled_deploy and not (install / '.deployed_manifest.csv').is_file()
    if fresh:
        # Validate the bytes that will seed the candidate; deployment owns its HEAD identity.
        install = Path(seed)
    if not install.is_dir() and not offline_only:
        print(f'[merge_gate] preflight FAIL: gate install missing: {install}; fix: '
              f'py -3 scripts/make-isolated-deploy.py --from "{Path(seed).as_posix()}" --to "{install.as_posix()}"', flush=True)
        return 1
    # merge-1217-001055: the window's build creates the standing install; the offline-only contracts gate beside it never reads it.
    if install.is_dir():
        try:
            with preflight_part('declared assets'):
                intentional_payload(ROOT, install, os.environ.get('MC2_ASSET_STORE', ASSET_STORE_ROOT), dry_run=True)
        except (OSError, ValueError, SystemExit) as exc:
            errors.append(f'intentional assets unresolved: {exc}; fix: restore the declared sha256 bytes in the checkout, '
                          'MC2_ASSET_STORE, or selected install')
    fingerprint = None
    # install_current hashes every manifested byte of the install against HEAD's build, so a hit is also the install's own identity check.
    reused = False
    if (scheduled_deploy and reuse_ok and not fresh and not offline_only and Path(seed) != install
            and any(deploy_reuse_target(n, c, install) for n, c, e in steps if not e.get('MC2_GATE_SKIP_REASON'))):
        with preflight_part('install bytes'):
            reused = gate_reuse.install_current(install, ROOT, head)
    if reused:
        SEED_UNCHECKED = Path(seed)
        print(f'[merge_gate] preflight: {install} already matches HEAD, the deploy row reuses it: seed {seed} not read, not hashed', flush=True)
    elif scheduled_deploy:
        import seed_parity
        try:
            with preflight_part('seed parity'):
                seed_parity.require_seed(Path(seed))
        except (OSError, ValueError, SystemExit) as exc:
            errors.append(f'seed parity: {exc}; fix: refresh the lane seed')
    for name, command, env in steps:
        if name != 'playpath' or env.get('MC2_GATE_SKIP_REASON'):
            continue
        for mod in CANDIDATE_MODS:
            if not ((CANDIDATE_MODS_SOURCE / mod) if fresh else (install / 'mods' / mod)).is_dir():
                errors.append(f'playpath missing mods/{mod}; fix: copy it from {CANDIDATE_MODS_SOURCE} into {install}/mods')
        from run_player_path import parse_scenario
        scenarios = command[command.index('--scenario') + 1].split(',')
        directory = ROOT / command[command.index('--scenario-dir') + 1]
        for scenario in scenarios:
            try:
                for rel in parse_scenario(directory / (scenario + '.pp'))['needs']:
                    required = CANDIDATE_MODS_SOURCE / rel.removeprefix('mods/') if fresh and rel.startswith('mods/') else install / rel
                    if not required.exists():
                        errors.append(f'playpath missing {rel}; fix: stage the required mod in {install}')
            except OSError as exc:
                errors.append(f'playpath scenario: {exc}; fix: restore the scenario inputs')
    for name, command, env in steps:
        if env.get('MC2_GATE_SKIP_REASON') or not name.startswith(('determinism-', 'saveload-')):
            continue
        mission = command[command.index('--mission') + 1] if '--mission' in command else name.split('-', 1)[1]
        baseline = (ROOT / ('tests/saveload/baselines' if name.startswith('saveload-') else 'tests/smoke/sim_determinism')
                    / (mission + '.json'))
        try:
            pinned = json.loads(baseline.read_text(encoding='utf-8')).get('data_fingerprint')
            if not pinned:
                continue
            if fingerprint is None:
                with preflight_part('data fingerprint'):
                    fingerprint = sim.data_fingerprint(str(install), sim.load_overlay_manifest(
                        str(ROOT / 'tests/smoke/sim_determinism/data_overlay.json')))
            if fingerprint.get('problems') or fingerprint['digest'] != pinned['digest']:
                errors.append(f'{name} install data fingerprint differs from {baseline}: '
                              f'{fingerprint["digest"]} != {pinned["digest"]}; fix: '
                              'deploy the declared payload to the selected install before checking pinned data')
        except (OSError, ValueError, KeyError) as exc:
            errors.append(f'{name} pinned data: {exc}; fix: git restore --source={head} -- "{baseline.relative_to(ROOT).as_posix()}"')
    for name in () if offline_only else ("mc2.exe", "out/tools/asset_viewer/mc2_asset_viewer.exe"):
        if error := stale_exe(ROOT / "build64-ninja" / name, head, inputs_unchanged_ok=name != "mc2.exe"):
            errors.append(f"{error}; fix: {rebuild}")
    bookmarks = set()
    for name, command, env in steps:
        if name.startswith('capture-') and '--bookmarks' in command and not env.get('MC2_GATE_SKIP_REASON'):
            bookmarks.update(command[command.index('--bookmarks') + 1].split(','))
    for target in () if offline_only else dict.fromkeys((Path(install), Path(seed))):
        try:
            # reused: the install was hashed above and the seed is not read; the camera fixtures below still are
            with nullcontext() if reused else preflight_part('install bytes' if target == Path(install) else 'seed bytes'):
                if reused:
                    pass
                elif scheduled_deploy:
                    # Before captures use the published build; the candidate is
                    # checked against HEAD after deployment, before runtime proofs.
                    verify_seed_bytes(target, candidate, seed, head)
                else:
                    verify_published_identity(target, ROOT, head)
        except (OSError, ValueError, KeyError) as exc:
            errors.append(f"published identity {target}: {exc}; fix: deploy clean HEAD with {rebuild}, then refresh this seed/install")
        for bookmark in sorted(bookmarks):
            path = target / 'saved_bookmarks' / (bookmark + '.json')
            try:
                doc = json.loads(path.read_text(encoding='utf-8'))
                poses = set()
                for pose in doc.get('bookmarks', []):
                    values = tuple(float(v) for v in (*pose['pos'], float(pose['rot']) % 360, pose['proj'], pose['alt']))
                    if len(values) != 6 or not all(math.isfinite(v) for v in values):
                        raise ValueError('invalid camera pose')
                    poses.add(values)
                if not doc.get('mission') or len(poses) < 2:
                    raise ValueError('requires mission and at least two distinct camera poses')
            except (OSError, ValueError, TypeError, KeyError) as exc:
                source = ROOT / 'tests/visual/bookmarks' / path.name
                errors.append(f"camera fixture {path}: {exc}; fix: New-Item -ItemType Directory -Force '{path.parent}'; Copy-Item -LiteralPath '{source}' -Destination '{path}'")
    for name, command, env in steps:
        if not name.startswith('saveload-') or env.get('MC2_GATE_SKIP_REASON'):
            continue
        mission = command[command.index('--mission') + 1]
        mask = ROOT / command[command.index('--mask') + 1]
        try:
            record = json.loads((ROOT / 'tests/saveload/baselines' / (mission + '.json')).read_text())
            if (json.dumps(record.get('comparison'), sort_keys=True) != json.dumps(saves.mask_policy(str(mask)), sort_keys=True)
                    or record.get('judged') not in ('first-save-only', 'first-save-and-resave')
                    or not record.get('overall') or not record.get('runs')
                    or not record.get('packets') or record.get('save_at') is None or record.get('load_at') is None):
                raise ValueError('reference is missing evidence or has stale comparison policy')
        except (OSError, ValueError, TypeError) as exc:
            errors.append(f"{mission} first-save reference: {exc}; fix: py -3 tools/saveload_roundtrip.py --baseline --mission {mission} --install {install} --mask tools/save_noise_mask.json --first-save-only")
    for error in errors:
        print('[merge_gate] preflight FAIL: ' + error, flush=True)
    total = time.monotonic() - started
    parts = ", ".join(f"{n}={s:.0f}s" for n, s in sorted(PREFLIGHT_PARTS.items(), key=lambda p: -p[1]))
    PREFLIGHT_PARTS['total'] = total
    print(f"[merge_gate] preflight {'FAIL' if errors else 'PASS'} seconds={total:.2f} ({parts})", flush=True)
    return int(bool(errors))


class GateState:
    """Crash-safe stage journal with an OS lock (released even after a crash)."""
    def __init__(self, path, head, exe, proof, steps, resume=False, read_only=False, fresh=False):
        self.path, self.head, self.exe = Path(path), head, Path(exe)
        self.mutex = threading.Lock()
        self.lock = None
        self.data = dict(pid=os.getpid(), head=head, artefact_dir=str(proof),
                         order=[n for n, _, _ in steps], stages={})
        self.resume = resume
        self.fresh = fresh   # --fresh: no stage verdict is reused, whatever the journal holds
        self.read_only = read_only
        self.reused = []
        self.started_signatures = {}
        self.started_reports = {}
        self.specs = {n: (c, e) for n, c, e in steps}
        self.runtime_tree = runtime_input_tree(head)

    def __enter__(self):
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.lock = self.path.with_suffix(".lock").open("a+b")
        self.lock.seek(0)
        if os.fstat(self.lock.fileno()).st_size == 0:
            self.lock.write(b"0")
            self.lock.flush()
        self.lock.seek(0)
        try:
            if os.name == "nt":
                import msvcrt
                msvcrt.locking(self.lock.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(self.lock.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as exc:
            self.lock.close()
            raise RuntimeError(f"gate-state held by a live PID: {self.path}") from exc
        try:
            if self.path.exists():
                previous = json.loads(self.path.read_text(encoding="utf-8"))
                if self.read_only:
                    self.data = previous
                    return self
                self.data = {**previous, **self.data, "stages": previous.get("stages", {})}
            self.data["exe_sha"] = self.exe_sha()
            self.write()
        except BaseException:
            self.__exit__(None, None, None)
            raise
        return self

    def __exit__(self, *exc):
        self.lock.seek(0)
        if os.name == "nt":
            import msvcrt
            msvcrt.locking(self.lock.fileno(), msvcrt.LK_UNLCK, 1)
        else:
            import fcntl
            fcntl.flock(self.lock.fileno(), fcntl.LOCK_UN)
        self.lock.close()

    def write(self):
        from kit_payload import replace_retry
        pending = self.path.with_suffix(".tmp")
        pending.write_text(json.dumps(self.data, indent=2) + "\n", encoding="utf-8")
        if not replace_retry(pending, self.path):   # a gate that reads this journal (adopt_beside) holds it open for a moment
            pending.replace(self.path)

    def exe_sha(self):
        if not self.exe.is_file():
            return None  # missing exe evidence can never be resumed
        try:
            with self.exe.open("rb") as source:
                return hashlib.file_digest(source, "sha256").hexdigest()
        except OSError:   # the merge builds beside its contracts row: the linker holds the file. Not proven, so no exe row resumes on it.
            return None

    def signature(self, command, overrides):
        # HEAD pins clean tracked sources. Also hash file inputs: commands and
        # policy/data receipts can change without a new source commit.
        inputs = {ROOT / 'tools/save_noise_mask.json', ROOT / 'tools/mod_known_failures.json',
                  ROOT / 'Gates/gate_table.json', ROOT / 'scripts/merge_gate.py',
                  ROOT / 'build64-ninja/CMakeCache.txt'}
        inputs.update((ROOT / 'tests/saveload/baselines').glob('*.json'))
        inputs.update((ROOT / 'tests/smoke/sim_determinism').glob('*.json'))
        mod_battery = any(Path(arg).name == 'mod_smoke.py' for arg in command)
        base = None
        if mod_battery:
            import mod_smoke as mods
            def option(flag, default):
                return Path(command[command.index(flag) + 1] if flag in command else default).resolve()
            base = option('--base-install', mods.DEFAULT_BASE_INSTALL)
            mod_root = option('--install-root', mods.DEFAULT_INSTALL_ROOT)
            build = option('--build-dir', ROOT / 'build64-ninja')
            inputs.update(p for p, _ in mods.engine_payload_items(build, build))
            inputs.add(mods.WARNING_BUDGET)
            inputs.add(ROOT / 'res' / 'system.cfg')
            for directory in ('scripts', 'tools'):
                inputs.update(p for p in (ROOT / directory).rglob('*.py')
                              if change_domains([p.relative_to(ROOT).as_posix()]) != {'tooling'})
            # Hash bytes, including cached recipes; size/mtime is never proof.
            # Candidate directories have random names; key their contents relatively.
            inputs.update(p for p in base.rglob('*') if p.is_file()
                          and p.relative_to(base).parts[0] not in ('debug_state', 'crashes', 'logs')
                          and p.suffix.lower() not in ('.log', '.dmp', '.tmp', '.pdb'))
            for _, folder, parent in mods.BATTERY:
                for layer in mods.mod_layers(mod_root, folder, parent):
                    if not layer.is_dir():
                        raise FileNotFoundError(f'mod receipt input missing: {layer}')
                    inputs.update(p for p in layer.rglob('*') if p.is_file())
        exe_tree = None
        for arg in command:
            path = Path(arg)
            if not path.is_absolute():
                path = ROOT / path
            if path.is_file():
                if self.runtime_tree and path.name == self.exe.name and sha256_path(path) == self.exe_sha():
                    exe_tree = self.runtime_tree   # exe bytes embed HEAD; key it by its engine input tree
                    continue
                inputs.add(path)
            elif path.is_dir() and '--install' in command and arg == command[command.index('--install') + 1]:
                inputs.add(path / '.deployed_manifest.csv')
        hashes = {'{EXE_TREE}': exe_tree} if exe_tree else {}
        for path in sorted(inputs, key=str):
            key = str(path)
            if base is not None and path.is_relative_to(base):
                key = '{INSTALL}/' + path.relative_to(base).as_posix()
            if path.is_file():
                if self.runtime_tree and path.name == self.exe.name and sha256_path(path) == self.exe_sha():
                    hashes[key] = self.runtime_tree
                    continue
                if path.name == '.deployed_manifest.csv':
                    import csv
                    with path.open(encoding='utf-8-sig', newline='') as source:
                        if next(csv.reader(source), [])[:2] != ['manifest_version', 'v1']:
                            hashes[key] = sha256_path(path)
                            continue
                        rows = [{k: row[k] for k in ('relpath', 'sha256', 'bytes')}
                                for row in csv.DictReader(source)
                                if not row['relpath'].lower().endswith('.pdb')
                                and row['relpath'].lower() != 'mission editor.exe']
                    for row in rows:
                        binary = path.parent / row['relpath']
                        if (self.runtime_tree and binary.name == self.exe.name and binary.is_file()
                                and row['sha256'] == sha256_path(binary) == self.exe_sha()):
                            row['sha256'] = self.runtime_tree
                    hashes[key] = hashlib.sha256(json.dumps(sorted(rows, key=lambda r: r['relpath']), sort_keys=True).encode()).hexdigest()
                    continue
                with path.open('rb') as source:
                    hashes[key] = hashlib.file_digest(source, 'sha256').hexdigest()
            else:
                hashes[key] = None
        if base is not None:
            command = [arg.replace(str(base), '{INSTALL}').replace(base.as_posix(), '{INSTALL}') for arg in command]
        ambient = {k: v for k, v in os.environ.items() if k.startswith('MC2_') or k == 'PYTHONPATH'}
        if mod_battery:
            overrides = dict(overrides)
            for env in (overrides, ambient):
                if 'MC2_SMOKE_ARTIFACT_ROOT' in env:
                    env['MC2_SMOKE_ARTIFACT_ROOT'] = '{PROOF}/smokes'
        return hashlib.sha256(json.dumps([command, overrides, hashes, ambient], sort_keys=True).encode()).hexdigest()

    def reusable(self, name, command, overrides):
        def refuse(clause):
            print(f'[merge_gate] {name}: reuse refused: {clause}; rerunning', flush=True)
            return False
        if self.fresh:
            return refuse('--fresh requested')
        row = self.data["stages"].get(name, {})
        sha = self.exe_sha()
        offline = name in OFFLINE_STAGES
        same_runtime = bool(self.runtime_tree and row.get('runtime_tree') == self.runtime_tree)
        exe_ok = sha is not None and row.get('exe_sha') == sha
        if not offline and row and not row.get('exe_sha'):   # it ended while the exe was missing or being linked: today's fingerprint says nothing about it
            return refuse('no recorded executable hash')
        if not offline and not exe_ok and same_runtime and sha is not None and name != 'deploy':
            from exe_fingerprint import extract
            try:
                fp = extract(self.exe)
                exe_ok = bool(fp.get('present') and not fp.get('dirty') and runtime_input_tree(fp.get('sha')) == self.runtime_tree)
            except (OSError, ValueError):
                exe_ok = False
        if not (row.get('head') == self.head or (not offline and (same_runtime or head_delta_nonruntime(row.get('head'), self.head, name)))):
            return refuse('HEAD/runtime inputs changed')
        if not offline and not exe_ok:
            return refuse('executable missing or changed')
        if not stage_passed(row.get('status', '')) or row.get('status', '').startswith(ADVISORY_PREFIX):
            return refuse('prior status ' + row.get('status', 'missing'))
        specs = (command, overrides) if name == 'mods' else self.specs.get(name, (command, overrides))
        evidence = row.get('evidence', {})
        if not offline and name != 'deploy':
            # Every runtime row is reused only on the evidence it recorded: a missing or edited file refuses it.
            if (name == 'mods' and not row.get('signature')) or not evidence:
                return refuse('no recorded evidence hash')
            try:
                signature = self.signature(*specs)
                if not all(Path(p).is_file() and hashlib.sha256(Path(p).read_bytes()).hexdigest() == sha
                           for p, sha in evidence.items()):
                    return refuse('recorded evidence missing or changed')
            except (OSError, ValueError, KeyError) as exc:
                return refuse(f'input/evidence unreadable: {exc}')
        else:
            signature = self.signature(*specs)
        if row.get("signature") != signature:
            return refuse('command/environment/input signature changed')
        if name == 'deploy' and 'scripts/deploy_payload.py' in command:
            from deploy_payload import verify_published_identity
            target = (Path(command[command.index('--allow-new-target') - 1])
                      if '--allow-new-target' in command else Path('A:/Games/mc2-opengl/mc2-win64-v0.4'))
            try:
                verify_published_identity(target, ROOT, self.head)
            except (OSError, ValueError, RuntimeError):
                return refuse(f'cached proof requires current payload in {target}')
        return True

    def record(self, name, command, overrides, status, seconds, scheduler_wait=0.0):
        with self.mutex:
            specs = (command, overrides) if name == 'mods' else self.specs.get(name, (command, overrides))
            try:
                signature = None if name == 'mods' and status != 'PASS' else self.signature(*specs)
            except (OSError, ValueError, KeyError):
                if name != 'mods':
                    raise
                signature = None
            evidence = {}
            if name == 'mods' and status == 'PASS' and '--stage-root' in command:
                stage_root = Path(command[command.index('--stage-root') + 1])
                reports = list(stage_root.glob('*/battery.json'))
                report = max(reports, key=lambda p: p.stat().st_mtime_ns) if reports else None
                if (report and signature and signature == self.started_signatures.get(name)
                        and report not in self.started_reports.get(name, set())):
                    roots = [report.parent]
                    if overrides.get('MC2_SMOKE_ARTIFACT_ROOT'):
                        roots.append(Path(overrides['MC2_SMOKE_ARTIFACT_ROOT']))
                    evidence = {str(p): hashlib.sha256(p.read_bytes()).hexdigest()
                                for root in roots for p in root.rglob('*')
                                if p.is_file() and p.suffix in ('.json', '.log')}
            elif name not in ('contracts', 'harnesses', 'pytest', 'deploy', 'mods') and stage_passed(status) \
                    and not status.startswith('REUSED'):
                try:
                    evidence = row_evidence(command, overrides)
                except OSError:
                    evidence = {}
            artefact = overrides.get("MC2_SMOKE_ARTIFACT_ROOT", self.data["artefact_dir"])
            for option in ("--out", "--out-root"):
                if option in command:
                    artefact = command[command.index(option) + 1]
            if status == "PASS" and seconds > 0 and not self.read_only:
                durations = self.path.with_name("gate-durations.json")
                try:
                    known = json.loads(durations.read_text(encoding="utf-8"))
                except (OSError, ValueError):
                    known = {}
                known[name] = round(seconds, 1)
                try:
                    durations.write_text(json.dumps(known, sort_keys=True), encoding="utf-8")
                except OSError:
                    pass
            self.data["stages"][name] = dict(
                head=self.head, exe_sha=self.exe_sha(), runtime_tree=self.runtime_tree, status=status, seconds=seconds,
                artefact_dir=artefact, scheduler_wait_seconds=scheduler_wait,
                signature=signature, evidence=evidence)
            self.write()


#: The merge runs the contracts and the harness build in a partial gate beside the stack's build (--beside-build), the full gate after the build. Both
#: used one journal, so the full gate had to wait for the partial one to end: 365 and 465 s with the card idle in the windows 052731 and 025823 of
#: 12-22. The partial gate now keeps a journal of its own; the full gate starts at once and takes the two rows when they are there (--await-beside).
BESIDE_JOURNAL = "gate-state-beside.json"
BESIDE_STAGES = ("contracts", "harnesses")
BESIDE = None   # beside_process() of the partial gate, in a full gate that was told to take its rows


class EndedGate:
    @staticmethod
    def is_running():
        return False


def beside_process(pid):
    """The process of the partial gate. A pid that is gone, or belongs to another program by now, is a gate that has ended: its journal still counts."""
    import psutil
    try:
        process = psutil.Process(pid)
        return process if "--beside-build" in process.cmdline() else EndedGate
    except (psutil.Error, OSError, ValueError):
        return EndedGate


def adopt_beside(state, name, beside, poll_s=1.0, say_s=60.0):
    """Wait until the gate beside the build has passed stage `name` or has ended, and take its row into this journal. The row is only offered:
    GateState.reusable() judges it like any row of this journal (head, status, command, environment, inputs). Without one the stage runs here."""
    path = state.path.with_name(BESIDE_JOURNAL)
    started = said = time.monotonic()
    seen = None
    while True:
        alive = beside.is_running()   # asked before the journal is read: its last write must not fall in between
        try:
            mark = path.stat().st_mtime_ns
            if mark != seen:
                row = json.loads(path.read_text(encoding="utf-8")).get("stages", {}).get(name) or {}
                seen = mark
                if row.get("head") == state.head and stage_passed(row.get("status", "")):
                    with state.mutex:
                        state.data["stages"][name] = row
                        state.write()
                    print(f"[merge_gate] {name}: passed in the gate beside the build, waited {time.monotonic() - started:.0f}s for it", flush=True)
                    return True
        except (OSError, ValueError):
            pass   # not there yet, or being replaced
        if not alive or STOP_REQUESTED.is_set():
            print(f"[merge_gate] {name}: no passed row from the gate beside the build ({'it has ended' if not alive else 'gate interrupted'})", flush=True)
            return False
        if time.monotonic() - said >= say_s:   # a silent row is ended as hung
            said = time.monotonic()
            print(f"[merge_gate] {name}: still running in the gate beside the build, waited {said - started:.0f}s", flush=True)
        time.sleep(poll_s)


def should_auto_resume(previous, head, args):
    """A failed or interrupted merge gate rerun at the SAME head resumes instead of redoing the stages that passed (the measured det and deploy stages alone
    are 30 min per retry). Only the merge's own runs: not nightly (--install / --isolated-verdict), preflight or dry runs. Safe because every reused stage is
    still checked by GateState.reusable (head, exe sha, recorded evidence hashes, command/environment/input signature): a changed input reruns its stage."""
    return bool(previous and previous.get("head") == head and not (getattr(args, 'fresh', False) or args.resume or args.install or args.isolated_verdict or args.dry_run or args.preflight))


@contextmanager
def gate_journal(path, head, exe, proof, steps, resume, dry_run, fresh=False):
    global ACTIVE_STATE
    if dry_run:
        yield None
        return
    with GateState(path, head, exe, proof, steps, resume, fresh=fresh) as state:
        ACTIVE_STATE = state
        try:
            yield state
        finally:
            ACTIVE_STATE = None


def plan(jobs, proof_dir=None, capture_before_runs=1, before_dir=None):
    if capture_before_runs < 1:
        raise ValueError("--capture-before-runs must be positive")
    py = sys.executable
    install = "A:/Games/mc2-opengl/mc2-win64-v0.4"
    proof = Path(proof_dir or PROOF_ROOT + "/merge-gate")
    capture = [py, "tools/visual_verify/capture.py", "--install", install,
               "--bookmarks", "mc2_01_saved_205644,mc2_10_saved_204523", "--clean"]
    steps = [
        ("capture-before", capture + ["--out", str(proof / "before")], {}),
        ("deploy", [py, "scripts/deploy_payload.py", "--target", "game", "--ninja", "--require-clean"], {}),
        ("capture-after", capture + ["--out", str(proof / "after")], {}),
        # --allow-data-delta: after descends from before, so a data difference is the window's payload (listed, not refused)
        ("compare-captures", [py, "tools/visual_verify/ab.py", "--compare-only", str(proof / "before"),
                              str(proof / "after"), "--allow-data-delta", "--out-root", str(proof / "ab")], {}),
        ("editor", [py, "scripts/merge_gate_editor.py", str(jobs)], {}),
        ("contracts", [git_bash(), "scripts/check-contracts.sh", "-j" + str(jobs)], {}),
        ("harnesses", [py, "tools/build_contract_harnesses.py", "--compile-cache", "--run", "--unit", "-j", str(jobs)], {}),
        ("mission-load", [py, "scripts/run_smoke.py", "--duration", "0",
                          *[arg for stem in ("mc2_03", "mc2_m08", "mc2_06", "mc2_18") for arg in ("--mission", stem)],
                          "--keep-logs", "--exe", install + "/mc2.exe", "--wait-timeout", "600"], {}),
        # Twelve slowest loads in the 36-map receipt, plus the mc2_03 crash canary.
        ("mission-load-13", [py, "scripts/run_smoke.py", "--duration", "0",
                          *[arg for stem in ("mc2_03", "mc2_m08", "mc2_06", "mc2_18", "mc2_19", "mc2_15", "mc2_16",
                                             "mc2_10", "mc2_m09", "mc2_01", "mc2_24", "mc2_08", "mc2_14") for arg in ("--mission", stem)],
                          "--keep-logs", "--exe", install + "/mc2.exe", "--wait-timeout", "600"], {}),
        ("mission-load-all", [py, "scripts/run_smoke.py", "--tier", "tier2", "--duration", "0",
                          "--keep-logs", "--exe", install + "/mc2.exe", "--wait-timeout", "600"], {}),
        # Per window: day (mc2_01) + night (mc2_10) only (p29 cut 4); the five-map breadth is the weekly tier1-full row below.
        ("tier1", [py, "scripts/run_smoke.py", "--tier", "tier1", "--mission", "mc2_01", "--mission", "mc2_10", "--keep-logs", "--deploy", "0.4"],
         # sync = core validation plus synchronization validation (it caught the SpatialAA hazard fixed in c5cffa88f); no separate syncval launch.
         {"MC2_DEBUG_STATE_DUMP": "1", "MC2_DIAG_TAGS": "CONFIG,BUILD,DEVICE", "MC2_VULKAN_VALIDATION": "sync"}),
        ("tier1-full", [py, "scripts/run_smoke.py", "--tier", "tier1", "--keep-logs", "--deploy", "0.4"],
         {"MC2_DEBUG_STATE_DUMP": "1", "MC2_DIAG_TAGS": "CONFIG,BUILD,DEVICE", "MC2_VULKAN_VALIDATION": "sync"}),
        # Nightly: default-output quietness (caught the unconditional STATIC_LIGHT_ROW spam fixed in 449a54c0e).
        ("quiet", [py, "scripts/check-default-build-quiet.py", "--fresh-smoke", "--exe", install + "/mc2.exe"], {}),
        # What a player does: scripted menu input (MC2_INPUT_SCRIPT) -> New Campaign mission 1 past the first comm video, and Load Game.
        # Real video decode and the real front end; every other smoke boots --mission under SmokeMode and skips both.
        ("player-path", [py, "scripts/run_player_path.py", "--install", install, "--fresh-options", "--out", str(proof / "player-path")], {}),
        # The owner's first minutes, every merge (1127c passed the gate and still hung): cold start -> game rules/mods ACCEPT (relaunch) ->
        # campaign mission 1 (quickstart, the stock lance) with the owner's mods -> alt-tab x3 -> save/load -> quit. Needs the owner's mod set in
        # the gate install (docs/merge-queue-v2.md); FAILS on a MAIN_STALL, an unclean exit, a crash bundle, a blank screen or a frame over 250 ms.
        ("playpath", [py, "scripts/run_player_path.py", "--install", install, "--scenario-dir", "tests/player_path_mods", "--scenario", "playpath", "--fresh-options",
                      "--env", "MC2_LAUNCHER_ENV_JSON=1", "--out", str(proof / "playpath")], {}),
        # Real comm-video decode with the sim overlap worker ON (smoke mode skips the movie): red on a SIM_OVERLAP violation or no decode.
        ("video-decode", [py, "scripts/video_decode_smoke.py", "--exe", install + "/mc2.exe", "--out", str(proof / "video-decode")], {}),
    ]
    # Preserve the original stage names and paths for existing --stages callers.
    noise = []
    for run in range(2, capture_before_runs + 1):
        before = proof / f"before-{run}"
        noise.extend([
            (f"capture-before-{run}", capture + ["--out", str(before)], {}),
            (f"compare-noise-{run}", [py, "tools/visual_verify/ab.py", "--compare-only",
                                     str(proof / "before"), str(before), "--out-root",
                                     str(proof / f"noise-{run}")], {}),
        ])
    steps[1:1] = noise
    if before_dir is not None:
        before = str(proof / "before")
        steps = [(name, [str(before_dir) if arg == before else arg for arg in cmd], env)
                 for name, cmd, env in steps if name != "capture-before"]
    # Only mc2_10 retains the GPU path (it also covers the windowed overlap audit). The mc2_24 finale
    # spawns infantry after tick 2404: --ticks is a required SIMID length (zero
    # tolerance), so the baseline prefix alone cannot satisfy this audit.
    # mc2_01 (day) runs headless like 03/16, a proper row since the laptop --sim step needed it (W132 ran it by hand)
    for mission in ("mc2_01", "mc2_03", "mc2_10", "mc2_10-stock", "mc2_16", "mc2_24"):
        steps.append(("determinism-" + mission,
                      [py, "tools/sim_determinism.py", "check", mission, "--install", install, "--allow-owner-install", "--out", str(proof / ("determinism-" + mission)),
                       # mc2_10 reaches only ~650 of the 800 sim frames in 20 s under load; 2x gets there in half the host time (both runs of a pair share the speed)
                       *(["--sim-speed", "2"] if mission == WINDOWED_DETERMINISM else
                         (["--headless-both", "--ticks", "2600"] if mission == "mc2_24" else ["--headless-both"])),
                       *(["--single"] if mission in SINGLE_RUN_DETERMINISM else [])], {}))
    for mission in ("mc2_01", "mc2_03", "mc2_10", "mc2_16", "mc2_24"):
        steps.append(("saveload-" + mission,
                      [py, "tools/saveload_roundtrip.py", "check", "--mission", mission,
                       "--install", install, "--mask", "tools/save_noise_mask.json", "--first-save-only", "--out", str(proof / ("saveload-" + mission)),
                       # private save dir (engine MC2_SAVE_DIR): saveload overlaps the mods battery with no shared quicksave names
                       "--save-dir", str(proof / ("saveload-" + mission) / "savegame"),
                       # headless first save is byte-identical to the windowed baseline on these (mc2_01: no faster; mc2_03: camera-time bytes; mc2_10: MSVC canary)
                       *(["--headless"] if mission in HEADLESS_SAVELOAD else [])], {}))
    # Staging has one cache writer; two isolated smoke children lease their own slots.
    steps.append(("mods", [py, "tools/mod_smoke.py", "--battery", "--workers", "2", "--exe", install + "/mc2.exe", "--build-dir", "build64-ninja"], {}))
    # Nightly slim check (non-blocking): under MC2_IN_GATE the battery samples one mission per mod; 10 s, no front-end walk.
    # --grace-s 480: each stage cooks its mod's models cold (CVE-G/REAP3 cook 140-280 models; 2026-11-08 they hit run_smoke's
    # ~258 s cap before frame 0); a timeout is reported INFRA, not a mod FAIL. --ref-exe: the fingerprint reference is the exe
    # under test, not mc2-main's HEAD (which may sit on a stage branch).
    steps.append(("mods-slim", [py, "tools/mod_smoke.py", "--battery", "--workers", "2", "--exe", install + "/mc2.exe", "--build-dir", "build64-ninja",
                                "--duration", "10", "--no-front-end", "--grace-s", "480", "--ref-exe", install + "/mc2.exe"], {}))
    return steps


# Unknown inputs deliberately retain every stage. Only proven independent domains
# can waive game proofs; generators/build configuration retain full coverage.
EVIDENCE_SUFFIXES = ('.json', '.log', '.png', '.md', '.csv', '.txt')


def evidence_roots(command, overrides):
    """Where a runtime row writes or reads its proof: --out/--out-root, both --compare-only inputs, MC2_SMOKE_ARTIFACT_ROOT."""
    roots = []
    for option, count in (('--out', 1), ('--out-root', 1), ('--compare-only', 2)):
        if option in command:
            i = command.index(option)
            roots += [Path(arg) for arg in command[i + 1:i + 1 + count]]
    if overrides.get('MC2_SMOKE_ARTIFACT_ROOT'):
        roots.append(Path(overrides['MC2_SMOKE_ARTIFACT_ROOT']))
    return [root if root.is_absolute() else ROOT / root for root in roots]


def row_evidence(command, overrides):
    """sha256 of every evidence file under the row's roots (empty = the row left nothing to reuse)."""
    files = set()
    for root in evidence_roots(command, overrides):
        if root.is_file():
            files.add(root)
        elif root.is_dir():
            files.update(p for p in root.rglob('*') if p.is_file() and p.suffix.lower() in EVIDENCE_SUFFIXES)
    return {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(files)}


# Proof inputs read by one row family only (stage-name prefixes). A commit that touches just these (e.g. a re-frozen
# quiet baseline) reruns those rows and keeps every other row's evidence for the same exe.
ROW_PROOF_INPUTS = {
    "tools/save_noise_mask.json": ("saveload-",),
    "tools/saveload_roundtrip.py": ("saveload-",),
    "tests/saveload/": ("saveload-",),
    "tests/smoke/sim_determinism/": ("determinism-",),
    "tools/mod_smoke.py": ("mods",),
}


def row_scoped_input(path):
    """The row prefixes a row-scoped proof input belongs to, or None for an ordinary path."""
    p = path.replace("\\", "/").lower()
    return next((rows for prefix, rows in ROW_PROOF_INPUTS.items() if p.startswith(prefix)), None)


def head_delta_nonruntime(old, new, row=None):
    """True when old..new touches only docs/tooling paths (change_domains; unknown paths count as engine). A runtime stage
    that passed at `old` with the same exe sha and the same signature inputs is then still valid at `new`. With row (a
    stage name), a row-scoped proof input (ROW_PROOF_INPUTS) of another row is ignored and one of this row's is a change."""
    if not old or not new:
        return False
    try:
        out = console_child.run_console(subprocess.run, ['git', 'diff', '--name-only', f'{old}..{new}'], cwd=ROOT, capture_output=True, text=True,
                             check=True).stdout.split()
    except (OSError, subprocess.CalledProcessError):
        return False
    if row is not None:
        scoped = {p: row_scoped_input(p) for p in out}
        if any(rows and row.startswith(rows) for rows in scoped.values()):
            return False
        rest = [p for p, rows in scoped.items() if not rows]
        return bool(out) and change_domains(rest) <= {'docs', 'tooling'}
    return bool(out) and change_domains(out) <= {'docs', 'tooling'}


def runtime_input_tree(ref):
    """Hash the runtime-input Git entries (engine, shader and art domains; unclassified paths count as engine), so a
    shader-only or art-only follow-up never reuses a runtime row recorded before it."""
    if not ref:
        return None
    try:
        entries = git("ls-tree", "-rz", ref).split("\0")
        engine = [entry for entry in entries if entry and "\t" in entry
                  and change_domains([entry.split("\t", 1)[1]]) & {"engine", "shaders", "art"}]
        return hashlib.sha256("\0".join(engine).encode()).hexdigest() if engine else None
    except (OSError, subprocess.CalledProcessError):
        return None


def change_domains(paths):
    domains = set()
    for raw in paths:
        p = raw.replace("\\", "/").lower()
        suffix = Path(p).suffix
        if p.startswith(("docs/", ".claude/")) or suffix in (".md", ".rst"):
            domains.add("docs")
        elif p.startswith(("tests/unit/", "scripts/tests/", "tools/ops/", "tools/claudewatch/")) \
                or (p.startswith("tools/") and Path(p).name.startswith("test_")):
            # tools/ops (merge_run, dispatch, watchdog) and tools/claudewatch run the queue, never the game or its proofs: a base that moved
            # only by them keeps every runtime receipt (owner 12-17 14:38; merge-1217-143145 reran everything after two tools/ops pushes)
            domains.add("tooling")
        elif p.startswith(("scripts/merge_gate.py", "scripts/deploy_payload.py", "scripts/kit", "scripts/run_smoke.py",
                           "scripts/smoke_lib/", "scripts/run_visual_capture.py", "scripts/check-default-build-quiet.py",
                           "scripts/cc_launcher.py", "scripts/ninja_build.py", "scripts/run-unit-tests.sh",
                           "tools/sim_determinism.py", "tools/saveload_roundtrip.py", "tools/mod_smoke.py",
                           "tools/visual_verify/", "tools/build_all_targets.py", "tools/build_contract_harnesses.py",
                           "tests/saveload/", "tests/smoke/sim_determinism/", "tests/smoke/baselines.json",
                           "tests/contract/default_build_quiet_baseline.json", "tools/save_noise_mask.json")):
            domains.add("engine")  # Packaging and game-proof tools can affect every runtime check.
        elif p.startswith(("tools/blender_pipeline/", "tools/content_pipeline/", "tools/mc2data/", "tools/ase_to_glb.py", "release_assets_src/", "mods/")) or suffix in (".blend", ".glb", ".ktx2", ".png", ".tga", ".dds", ".jpg"):
            domains.add("art")
        elif p.startswith("shaders/") or suffix in (".slang", ".frag", ".vert", ".comp", ".glsl"):
            domains.add("shaders")
        elif p.startswith(("rendercore/", "gameos/")) and suffix in (".cpp", ".h", ".hpp", ".inc"):
            # Renderer and OS headers may affect simulation timing/serialization too.
            domains.add("engine")
        elif ((suffix == ".py" and (p.startswith(("scripts/tests/", "tests/")) or "/tests/" in p or Path(p).name.startswith("test_")))
              or p.startswith(("tools/lane_merge.py", "tools/file_size_ratchet", "tools/cxx17_ratchet/",
                               "tools/dup_check", "tools/axis_swizzle_ratchet", "tests/callers",
                               "scripts/run_tools_tests.py", "scripts/run_scripts_tests.py", "scripts/module_test_cache.py",
                               "scripts/check-contracts.sh", "scripts/test_audit_site/"))):
            domains.add("tooling")
        else:
            domains.add("engine")
    return domains


def affected_plan(steps, paths, full=False):
    import gate_hosts
    editor = editor_build_required(paths)
    domains = change_domains(paths)
    # Save paths retain serialization coverage; asset names alone do not imply it.
    classic_saves = full or any(any(token in p.replace("\\", "/").lower() for token in (
        "save", "serializ", "mission_load", "msl_load")) for p in paths
        if change_domains([p]) & {"engine", "art", "shaders"})
    art = full or bool(domains & {"art"}) or any(
        any(token in p.replace("\\", "/").lower() for token in
            ("kit", "building", "bdactor", "model_override", "loose_asset", "mc2texcook", "content_pipeline", "content_ir",
             "appearance", "texture", "material", "gltf", "deploy_payload", "render_options"))
        for p in paths)
    # Unknown runtime inputs may change asset routing; only recognized C++
    # domains can use the reduced non-art serialization pair.
    art |= any("engine" in change_domains([p]) and not (
        p.replace("\\", "/").lower().startswith(("code/", "mclib/", "rendercore/", "gameos/"))
        and Path(p).suffix.lower() in (".cpp", ".h", ".hpp", ".inc")) for p in paths)
    game = bool(domains & {"engine", "shaders", "art"})
    sim = "engine" in domains
    # C++ test sources (tests/unit, tests/contract) are what the harnesses row builds and runs, though they are tooling
    # for every runtime row (merge-1218-183746: a tests/unit-only tip SKIPped harnesses and ended PARTIAL).
    harness = sim or any(p.replace("\\", "/").lower().startswith("tests/") and (
        Path(p).suffix.lower() in (".cpp", ".h", ".hpp", ".inc") or Path(p).name.lower() == "cmakelists.txt") for p in paths)
    selected = []
    names = {step[0] for step in steps}
    shared_smokes = {"determinism-" + WINDOWED_DETERMINISM}
    batch_tier = (sim or full) and shared_smokes <= names
    for name, cmd, env in steps:
        env = dict(env)
        cmd = list(cmd)
        reason = None
        if not full:
            if (name.startswith("determinism-") and not sim) or (name.startswith("saveload-") and not (sim or "art" in domains or classic_saves)):
                reason = "diff has no engine/simulation inputs (" + ", ".join(sorted(domains)) + ")"
                if not game:
                    env["MC2_GATE_NA"] = "1"   # no runtime input at all: N/A, never PARTIAL
            elif name not in ("contracts", "pytest", "harnesses") and not game:
                reason = "docs/tooling-only diff has no runtime inputs"
                env["MC2_GATE_NA"] = "1"   # a game row cannot judge a diff with no runtime inputs: N/A, never PARTIAL
            elif name == "harnesses" and not harness:
                reason = "diff has no C++ harness inputs"
                env["MC2_GATE_NA"] = "1"   # not applicable: N/A for the verdict (verdict_of), never PARTIAL
        if name == "editor":
            verdict, detail = gate_hosts.editor_stage()
            reason = detail if verdict != "RUN" else (None if editor else "diff has no editor build inputs")
        if name == "tier1-full":
            if batch_tier:
                cmd += ["--mission", "mc2_01", "--mission", "mc2_03", "--mission", "mc2_17", "--mission", "mc2_24"]
                env["MC2_GATE_COVERAGE"] = "tier1 mc2_10 assigned to the windowed determinism smoke; the headless determinism rows run no GPU, so this stage runs mc2_01/03/17/24"
        if name.startswith("saveload-") and not art and not full:
            if name not in ("saveload-mc2_01", "saveload-mc2_10"):
                reason = "no kit/art inputs: day/night save/load pair covers shared serialization"
        if name.startswith("saveload-") and not full and name not in ("saveload-mc2_10", "saveload-mc2_24"):
            # Keep 1x save ticks; night's slower remastered arms retain 28s.
            cmd += ["--duration", "20"]
        if name in shared_smokes and batch_tier:
            env.update(MC2_VULKAN_VALIDATION="1", MC2_MOVER_COHERENCE_AUDIT="1",
                       MC2_DEBUG_STATE_DUMP="1", MC2_DIAG_TAGS="CONFIG,BUILD,DEVICE")
            if not full:
                cmd += ["--sim-speed", "2"]
                env["MC2_GATE_COVERAGE"] = "2 fixed sim ticks per drawn frame; exact pinned chains still required; daily --full retains 1x"
        if reason:
            env["MC2_GATE_SKIP_REASON"] = reason
        selected.append((name, cmd, env))
        if name.startswith("saveload-") and (sim or "art" in domains or classic_saves or full):
            env["MC2_OPTIONS_OVERRIDE"] = "RemasteredBuildings=TRUE"
    for name, cmd, env in selected:
        if name.startswith("capture-") and not name.endswith("-classic"):
            cmd += ["--env-declare", "MC2_OPTIONS_OVERRIDE=RemasteredBuildings=TRUE"]
    # Offline failures must appear before taking a game lease or copying payloads.
    offline = set(OFFLINE_STAGES)
    return [s for s in selected if s[0] in offline] + [s for s in selected if s[0] not in offline]


MCO_MOD = "MechCommanderOmnitech"
MCO_PLAYPATHS = ("mods_save", "mods_load", "mods_switch")   # tests/player_path_mods; save before load (load uses the save's fixture)


def install_plan(steps, install):
    old = "A:/Games/mc2-opengl/mc2-win64-v0.4"
    result = []
    for name, command, env in steps:
        command = [arg.replace(old, str(install).replace("\\", "/")) for arg in command]
        if name == "deploy":
            command += [str(install), "--allow-new-target"]
        if name in ("tier1", "tier1-full"):
            idx = command.index("--deploy")
            command[idx:idx + 2] = ["--exe", str(install / "mc2.exe")]
        if name == "playpath" and (Path(install) / "mods" / MCO_MOD).is_dir():
            # Save/load breadth is nightly; mods_switch catches campaign routing per merge.
            idx = command.index("--scenario") + 1
            nightly = env.get("MC2_GATE_NIGHTLY", os.environ.get("MC2_GATE_NIGHTLY")) == "1"
            command[idx] += "," + ",".join(MCO_PLAYPATHS if nightly else ("mods_switch",))
        if name in MOD_BATTERY_STAGES:
            # Candidate names are random and their siblings are deleted at exit.
            # Keep the existing incremental payload cache across windows, scoped
            # to this worktree; battery() still removes every disposable install.
            # mods and mods-slim never share a scheduled plan (tier_includes), so they do not use the stage root at once.
            stage_root = Path(install).parent / (ROOT.name + '-mods-stage')  # persistent; gate_reuse seals/verifies _cache; beside the base install (same volume: hardlinks, not copies)
            if name == "mods-slim":   # keeps its own --duration from plan()
                command += ["--base-install", str(install), "--stage-root", str(stage_root)]
            else:
                command += ["--base-install", str(install), "--stage-root", str(stage_root), "--duration", "15"]
        result.append((name, command, env))
    return result


#: The sim-proof rows tools/laptop_gate.py --sim runs against the deployed candidate (determinism 01/03/10/24, saveload 03/10).
SIM_STAGES = ("determinism-mc2_01", "determinism-mc2_03", "determinism-mc2_10", "determinism-mc2_10-stock", "determinism-mc2_24", "saveload-mc2_01", "saveload-mc2_03", "saveload-mc2_10")


def sim_plan(install, proof_dir, rows=None, pair=False):
    """The determinism/saveload rows of plan() (same args, --mask and tick ranges), pointed at `install` with each row's own
    MC2_SMOKE_ARTIFACT_ROOT under proof_dir, as main() builds them. pair: a/b pair for 03 as on --weekly or a sim-sensitive diff."""
    wanted = tuple(rows or SIM_STAGES)
    unknown = sorted(set(wanted) - set(SIM_STAGES))
    if unknown:
        raise ValueError(f"not a sim row: {', '.join(unknown)} (choose from {', '.join(SIM_STAGES)})")
    steps = [s for s in plan(1, proof_dir) if s[0] in wanted]
    if pair:
        steps = [(n, [a for a in c if a != "--single"] if n.startswith("determinism-") else c, e) for n, c, e in steps]
    steps = install_plan(steps, Path(install))
    return [(n, c, dict(e, MC2_SMOKE_ARTIFACT_ROOT=str(Path(proof_dir) / "smokes" / n))) for n, c, e in steps]


def git(*args):
    return console_child.run_console(subprocess.check_output, ["git", *args], cwd=ROOT, text=True).strip()


NO_BASELINE_REASON = "published executable equals HEAD; no historical baseline payload available (--base selects changes only)"


def nightly_capture_baseline(steps, head):
    """A published HEAD cannot supply a before set; --base selects changes, not a runtime payload."""
    if not any(n.startswith("capture-before") and not e.get("MC2_GATE_SKIP_REASON") for n, _, e in steps):
        return steps
    from exe_fingerprint import extract, sha_agrees
    fp = extract(PUBLISHED / "mc2.exe")
    if not fp.get("present") or sha_agrees(fp.get("sha"), head) is not True:
        return steps  # Unknown provenance still fails closed in check_capture_commit.
    return [(n, c, dict(e, MC2_GATE_SKIP_REASON=e.get("MC2_GATE_SKIP_REASON") or NO_BASELINE_REASON)
             if n.startswith(("capture-before", "compare-captures", "compare-noise")) else e)
            for n, c, e in steps]


#: Commands whose whole output is the verdict: mad_flags reads every ab.py --compare-only row (an 8-line tail lost the first bookmark).
FULL_OUTPUT_COMMANDS = frozenset({"box_run.py", "check-contracts.sh", "ab.py"})


def run_child(command, cwd, env):
    return run_logged(cwd, command, env=env,
                      full_output=any(Path(arg).name in FULL_OUTPUT_COMMANDS for arg in command[:2]))


@contextmanager
def stock_copy(install, parent=None, keep=False):
    """Share read-only data and copy mutable outputs with the isolation guard."""
    install = Path(install).resolve()
    # Lane rehearsals live on E:; hardlinks require the install's volume.
    parent = Path(parent or install.parent).resolve()
    parent.mkdir(parents=True, exist_ok=True)
    prefix = install.name + "-stock-"
    target = Path(tempfile.mkdtemp(prefix=prefix, dir=parent)).resolve()
    started = time.monotonic()
    try:
        subprocess.run([sys.executable, str(ROOT / "scripts/make-isolated-deploy.py"),
                        "--from", str(install), "--to", str(target), '--snapshot'], check=True,
                       **console_child.child_kwargs())
        for child in target.iterdir():
            if child.is_dir() and (child.name.startswith(".gate-stock-") or child.name.endswith("-mods-stage") or child.name in
                                  ("mod_smoke-stage", "debug_state", "dev_shell_out")):
                shutil.rmtree(child)
        print(f"| stock-copy | PASS | {time.monotonic() - started:.1f} |", flush=True)
        yield target
    finally:
        if not keep:  # keep: the caller moves it to the candidate path (keep_stock_copy)
            if target.parent != parent or not target.name.startswith(prefix):
                raise RuntimeError(f"refusing cleanup outside lane install: {target}")
            mod_stage = target.with_name(target.name + "-mods-stage")
            if mod_stage.exists():
                if mod_stage.resolve().parent != parent:
                    raise RuntimeError(f"refusing cleanup outside lane install: {mod_stage}")
                _rmtree_retry(mod_stage)
            _rmtree_retry(target)
            print(f"[merge_gate] removed {target}", flush=True)
            seed_restamp.restamp(gone=target)  # our install delete bumped the seed's ChangeTime: re-stamp so the next deploy does not re-hash 18 GB


def _rmtree_retry(path: Path, attempts: int = 20) -> None:
    """rmtree that waits out a game process still releasing a hardlinked asset (W121: WinError 5 on data/hdr/*.exr
    right after the last row killed the gate before its verdict). A tree that stays locked is reported, not raised."""
    for attempt in range(attempts):
        try:
            shutil.rmtree(path)
            return
        except FileNotFoundError:
            return
        except PermissionError as exc:
            if attempt + 1 == attempts:
                print(f"[merge_gate] WARN: could not remove {path} ({exc}); delete it by hand", flush=True)
                return
            time.sleep(0.5)


# Queue depth does not prove a live worker (W98/W99 lost 20 min per row to an unclaimed job): the farm is opt-in
# (--farm-determinism) and a job nobody claims within this window is cancelled and run locally.
FARM_CLAIM_SECONDS = 30       # W113: 120 s on every determinism row; a live worker claims within its 1 s poll
FARM_HEARTBEAT_MAX_AGE_S = 60  # runner.py rewrites C:/mc2farm/heartbeat.json every poll; `host.py alive` reports its age

STOP_REQUESTED = threading.Event()


def install_stage_watchdog():
    """Hold the first SIGINT/SIGTERM/SIGBREAK until the running stage finishes (execute() then stops before the next stage);
    a second one restores the default so an operator can still abort. Main thread only."""
    import signal

    def handler(signum, _frame):
        if STOP_REQUESTED.is_set():
            signal.signal(signum, signal.SIG_DFL)
            signal.raise_signal(signum)
            return
        STOP_REQUESTED.set()
        print(f"[merge_gate] signal {signum}: finishing the running stage, then stopping (send again to abort now)", flush=True)
    for name in ("SIGINT", "SIGTERM", "SIGBREAK"):
        if hasattr(signal, name):
            try:
                signal.signal(getattr(signal, name), handler)
            except (ValueError, OSError):
                pass


INSTALL_LOCKS = {}
INSTALL_LOCKS_MUTEX = threading.Lock()


def install_lock(command):
    """One lock per game install a row launches from (--install, --base-install or --exe's folder). run_smoke refuses
    a second mc2.exe on the same exe path, so local game rows on one install take turns; a clone has its own lock."""
    for option in ("--install", "--base-install", "--exe"):
        if option in command and command.index(option) + 1 < len(command):
            path = Path(command[command.index(option) + 1])
            key = os.path.normcase(str((path.parent if option == "--exe" else path).resolve()))
            with INSTALL_LOCKS_MUTEX:
                return INSTALL_LOCKS.setdefault(key, threading.RLock())
    return nullcontext()


def farm_stage(command, overrides, runner=None, local_env=None):
    """Submit one unchanged determinism check, wait, and fetch its evidence. local_env is the stage env execute()
    built (MC2_IN_GATE / lease batch included); a local fallback runs with it so GATE QUIET treats it as the gate's own."""
    runner = run_child if runner is None else runner
    local_env = dict(os.environ, **overrides) if local_env is None else local_env
    out = Path(command[command.index("--out") + 1])
    out.parent.mkdir(parents=True, exist_ok=True)
    remote = list(command)
    remote[0] = "python"
    remote[1] = "C:/mc2farm/harness/tools/sim_determinism.py"
    remote[remote.index("--install") + 1] = "{ROOT}"
    remote = [a for a in remote if a != "--allow-owner-install"]  # the farm install is not the owner's; its harness copy may predate the flag
    remote[remote.index("--out") + 1] = "{RESULT}/determinism"
    remote += ["--ref-exe", "{EXE}"]
    env = {k: v for k, v in overrides.items() if not k.startswith("MC2_GATE_")}
    env.update(MC2_SMOKE_ARTIFACT_ROOT="{RESULT}/smokes",
               MC2_HOST_LEASE_PATH="C:/mc2farm/host_game_lease.json",
               MC2_DEPLOY_LEASE_PATH="C:/mc2farm/deploy_leases.json",
               MC2_CHILD_REGISTRY_DIR="C:/mc2farm/children", MC2_HOST_GAME_SLOTS="1",
               MC2_HARNESS_GPU="any")
    job = out.parent / (out.name + "-farm-job.json")
    job.write_text(json.dumps(dict(argv=remote, cwd="C:/mc2farm/harness", timeout=900, env=env)), encoding="utf-8")
    host = [sys.executable, "tools/farm/host.py"]
    def local(reason):
        print(f'[merge_gate] farm {reason}; repeating locally', flush=True)
        print(f'[merge_gate] determinism row host={os.environ.get("COMPUTERNAME", "local-pc")} (local PC, farm fallback)', flush=True)
        with install_lock(command):  # never beside the mods battery or a stock row on the same exe
            return runner(command, cwd=ROOT, env=local_env)

    try:
        alive = runner(host + ["alive", "--max-age", str(FARM_HEARTBEAT_MAX_AGE_S)], cwd=ROOT, env=os.environ.copy())
    except (OSError, subprocess.SubprocessError) as exc:
        return local(f'heartbeat check unavailable: {exc}')
    if alive.returncode:
        return local('no live worker heartbeat (skipping the claim wait)')
    try:
        submitted = runner(host + ["submit", str(job), "--exe", str(ROOT / "build64-ninja/mc2.exe")], cwd=ROOT, env=os.environ.copy())
    except (OSError, subprocess.SubprocessError) as exc:
        return local(f'submit unavailable: {exc}')
    if submitted.returncode:
        return local('submit failed')
    ids = [line.strip() for line in submitted.stdout.splitlines() if re.fullmatch(r"[0-9a-f]{32}", line.strip())]
    if len(ids) != 1:
        return local('submit returned no unique job ID')
    job_id = ids[0]
    waited = runner(host + ["wait", job_id, "--timeout", "2160", "--queue-timeout", str(FARM_CLAIM_SECONDS)], cwd=ROOT, env=os.environ.copy())
    if 'queue_timeout:' in waited.stdout:
        reason = [l for l in waited.stdout.splitlines() if l.startswith('queue_timeout:')][-1][:160]
        print(f'[merge_gate] WARNING farm determinism did not run ({reason}); no worker claimed the job in '
              f'{FARM_CLAIM_SECONDS}s or the farm was unreachable; RUNNING LOCALLY', flush=True)
        print(f'[merge_gate] determinism row host={os.environ.get("COMPUTERNAME", "local-pc")} (local PC, farm fallback)', flush=True)
        with install_lock(command):  # never beside the mods battery or a stock row on the same exe
            return runner(command, cwd=ROOT, env=local_env)
    if "job remains owned" in waited.stdout:
        return waited  # never delete the payload of a still-running farm job
    try:
        fetched = runner(host + ["fetch", job_id, str(out)], cwd=ROOT, env=os.environ.copy())
    except (OSError, subprocess.SubprocessError) as exc:
        return local(f'fetch unavailable: {exc}')
    if fetched.returncode:
        return local('fetch failed')
    print(f'[merge_gate] determinism row host=farm job={job_id}', flush=True)
    return subprocess.CompletedProcess(command, waited.returncode or fetched.returncode, waited.stdout + fetched.stdout)


def box_command(root, *args):
    return [sys.executable, str(Path(root, "tools/box_run.py")), "--repo", str(root), "--gpu", "auto", *args]


def box_retired():
    """The remote box is retired (A:/Games/mc2-ops/BOX retired=1): every box row runs on the PC, and no probe is spent finding that out."""
    try:
        import box_run
    except ImportError:
        return False
    return box_run.box_retired()


def box_available(root, env, runner):
    if box_retired():
        return False
    return runner(box_command(root, "--probe"), cwd=root, env=env).returncode == 0


def box_mission_load(command, cwd, env, runner):
    missions = [command[i + 1] for i, arg in enumerate(command) if arg == "--mission"]
    if not 1 <= len(missions) <= 4 or not all(re.fullmatch(r"mc2_[a-z0-9]+", m) for m in missions):
        return None
    if not box_available(cwd, env, runner):
        return None
    return runner(box_command(cwd, "--capture-any-gpu", "mission-load:" + ",".join(missions)),
                  cwd=cwd, env=env)


def tag_expected(result, count):
    """Append [CONTRACTS_EXPECTED_ROWS] n to a contracts child's stdout so zero_rows_status can tell 'nothing to run' from 'ran nothing'."""
    if count and getattr(result, "stdout", None) is not None:
        try:
            result.stdout = (result.stdout or "") + f"\n[CONTRACTS_EXPECTED_ROWS] {count}\n"
        except AttributeError:
            pass
    return result


def run_contracts(command, cwd, env, runner=None):
    """Keep host-bound checks local and run the portable rows on the committed box checkout."""
    import contracts_cache as cc

    runner = runner or run_child
    base = env.get("MC2_GATE_BASE")
    head = cc.clean_tip(str(cwd)) if base else None
    if not head:
        return runner(command, cwd=cwd, env=env)
    def git_output(*args):
        return console_child.run_console(subprocess.check_output, ["git", *args], cwd=cwd, text=True).strip()

    base = git_output("rev-parse", base)
    board = Path(cwd, "scripts/check-contracts.sh").read_text(encoding="utf-8")
    nightly = "--nightly" in command
    row_pattern = r'^run_(?:check(?:_tri)?|nightly)\s+"([^"]+)"' if nightly else r'^run_check(?:_tri)?\s+"([^"]+)"'
    if nightly:
        scope = set(re.findall(row_pattern, board, re.M))
    elif "--rows" in command:
        scope = {r for r in re.findall(row_pattern, board, re.M)
                 if re.search(command[command.index("--rows") + 1], r)}
    else:
        paths = [p for p in git_output("diff", "--name-only", "-z", base, head).split("\0") if p]   # an empty diff splits to [""], which matches wildcard declarations and invented "expected 2" rows (nightly 2026-12-12)
        scope = cc.affected_rows(str(cwd), paths) & set(re.findall(row_pattern, board, re.M))
    pc_file = Path(cwd, "scripts/box_contracts_pc_only.txt")
    pc = scope & {line.strip() for line in pc_file.read_text(encoding="utf-8").splitlines()}
    portable = scope - pc
    if not portable or "--skip-rows" in command:
        return tag_expected(runner(command, cwd=cwd, env=env), len(scope))
    key = "box-contracts-" + hashlib.sha256(repr((base, nightly, sorted(portable))).encode()).hexdigest()
    cached = "--no-cache" not in command and env.get("CONTRACTS_NO_CACHE") != "1" and cc.tip_passed(str(cwd), key)
    if not cached and not box_available(cwd, env, runner):
        print("[merge_gate] box unreachable; running contracts on PC", flush=True)
        return tag_expected(runner(command, cwd=cwd, env=env), len(scope))

    def rows(labels):
        return "^(" + "|".join(sorted(labels)) + ")$"

    local = list(command)
    if "--rows" in local:
        i = local.index("--rows")
        del local[i:i + 2]
    local += ["--rows", rows(pc)]
    remote = ["env", "MC2_GATE_BASE=" + base, "bash", "scripts/box_contracts.sh",
              "--rows", rows(portable), *(["--nightly"] if nightly else [])]
    with ThreadPoolExecutor(max_workers=1) as pool:
        pc_result = pool.submit(runner, local, cwd=cwd, env=env) if pc else None
        if cached:
            box = subprocess.CompletedProcess(command, 0, "[merge_gate] reusing exact-tip box contracts\n")
        else:
            box = runner(box_command(cwd, "cpu:" + shlex.join(remote)), cwd=cwd, env=env)
            cc.record_tip_pass(str(cwd), key, head, box.returncode == 0 and "INFRA" not in box.stdout)
    local_result = pc_result.result() if pc_result else subprocess.CompletedProcess(command, 0, "")
    return subprocess.CompletedProcess(command, box.returncode or local_result.returncode, box.stdout + local_result.stdout)


PUBLISHED = Path("A:/Games/mc2-opengl/mc2-win64-v0.4")


def stage_published(install, published=PUBLISHED, swap_payload=True):
    """Make the private candidate the pixel row's single install.

    The lean seed has no data/textures/*.burnin.* (W99: before ran on v0.4 with the 6144 burn-in colormap, after on the seed with 1536,
    a constant false MAD of 1.4/0.9). Give the candidate the burn-in files so every row exercises the path the owner plays, and put the
    published exe and shaders on it so capture-before runs the OLD build on the SAME data; the deploy row then replaces them.
    swap_payload=False (no capture-before will run): the frozen candidate payload stays intact, so a cached deployment is not downgraded
    and the deploy row's reuse check still hits (r7 finding 2)."""
    install, published = Path(install), Path(published)
    if not swap_payload:
        # Warm snapshots include unowned retired shaders from the seed. Only prune the private candidate;
        # manifest-owned files still go through deploy's hash-checked retirement.
        from deploy_payload import read_manifest
        owned = read_manifest(str(install))
        for shader in (install / "shaders").rglob("*"):
            if shader.is_file() and shader.relative_to(install).as_posix() not in owned:
                shader.unlink()
    if swap_payload:
        shutil.copy2(published / "mc2.exe", install / "mc2.exe")
    for name in ("shaders", "shaders_vk", "paks") if swap_payload else ():
        if (published / name).is_dir():
            shutil.rmtree(install / name, ignore_errors=True)
            shutil.copytree(published / name, install / name)
    if swap_payload:
        # Capture-before needs the published runtime and declared example mods, including stale seed files.
        pack_manifest = published / 'paks/pack-manifest.json'
        if pack_manifest.is_file():
            for rel, digest in json.loads(pack_manifest.read_text(encoding='utf-8')).get('remove', {}).items():
                loose = install / rel
                if loose.is_file() and sha256_path(loose) == digest:
                    loose.unlink()
        sources = list(published.glob("*.dll"))
        handler = published / "crashpad_handler.exe"
        if handler.is_file():
            sources.append(handler)
        manifest = published / ".deployed_manifest.csv"
        if manifest.is_file():
            import csv
            with manifest.open(newline="", encoding="utf-8") as stream:
                sources += [published / r[0] for r in list(csv.reader(stream))[2:]
                            if r and r[0].startswith("mods/")]
        for src in sources:
            dst = install / src.relative_to(published)
            if not dst.is_file() or hashlib.sha256(dst.read_bytes()).digest() != hashlib.sha256(src.read_bytes()).digest():
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src, dst)
        _forget_swapped_rows(install, published)
    textures = install / "data" / "textures"
    textures.mkdir(parents=True, exist_ok=True)
    for src in (published / "data" / "textures").glob("*.burnin.*"):
        if not (textures / src.name).exists():
            shutil.copy2(src, textures / src.name)
    # The deploy row cooks the BC7 detail-normal sidecars into the target; without them capture-before imports the TGAs and
    # capture-after reads the sidecars, a real pixel difference (W100: MAD 0.40 / 0.14 with an identical rendering path).
    from deploy_payload import ensure_engine_normal_cooks
    ensure_engine_normal_cooks(str(install))
    # A packed install carries the sidecars and their TGAs in the pack: a layer with no loose TGA has nothing to cook from.
    absent = [n for n in [f"mat{i}_normal.ktx2" for i in range(6)] + ["engine_normals.cookver"]
              if not (textures / n).is_file() and (n.endswith(".cookver") or (textures / n.replace(".ktx2", ".tga")).is_file())]
    if absent:  # ensure_engine_normal_cooks only logs a WARN on failure; a candidate without them gives a false pixel diff
        raise RuntimeError(f"stage_published: detail-normal cook left {', '.join(absent)} missing in {textures}")


def _forget_swapped_rows(install, published=PUBLISHED):
    """Replace swapped rows with the published payload's identity for capture-before and the next deploy."""
    import csv
    path = Path(install) / ".deployed_manifest.csv"
    if not path.is_file():
        return
    with path.open(newline="", encoding="utf-8") as stream:
        rows = list(csv.reader(stream))
    from asset_parity import packed_superseded
    superseded = packed_superseded(published)
    def swapped(rel):
        rel = rel.casefold()
        return (rel in ("mc2.exe", "crashpad_handler.exe") or
                rel in superseded or
                ("/" not in rel and rel.endswith(".dll")) or
                rel.startswith(("shaders/", "shaders_vk/", "mods/", "paks/")))

    keep = rows[:2] + [r for r in rows[2:] if r and not swapped(r[0])]
    with (Path(published) / ".deployed_manifest.csv").open(newline="", encoding="utf-8") as stream:
        published_rows = list(csv.reader(stream))
    # Candidate-only swapped files (a DLL or mod file the published install lacks) would stay loadable with no row:
    # delete them so capture-before runs exactly the published runtime (Astra 1117a P2).
    published_names = {r[0].casefold() for r in published_rows[2:] if r}
    for r in rows[2:]:
        if r and swapped(r[0]) and r[0].casefold() not in published_names and not (Path(published) / r[0]).exists():
            (Path(install) / r[0]).unlink(missing_ok=True)
    keep += [r for r in published_rows[2:] if r and swapped(r[0])]
    with path.open("w", newline="", encoding="utf-8") as stream:
        csv.writer(stream).writerows(keep)


CANDIDATE = Path(EROOT + "/mc2-installs/merge-gate-candidate")
CANDIDATE_MARK = "build64-ninja/kept-candidate.json"
# One required set for fresh-install preflight and candidate staging; source is read-only.
CANDIDATE_MODS = ("MechCommanderOmnitech", "mco-compat", "bt2018_mechs", "exodus-dca4afc8", "mw5_mechs", "mw5-vehicles")
CANDIDATE_MODS_SOURCE = Path(os.environ.get("MC2_GATE_MODS_SOURCE") or (Path(EROOT + "/mc2-installs/_lean-seed").resolve().parent / "gate-mods"))   # tools/ops/merge_install.gate_mods_source: beside the seed (merge-gate/ vanished 12-17)
CANDIDATE_SEED = Path(EROOT + "/mc2-installs/_lean-seed")
CANDIDATE_ERRORS = []


def stage_candidate_mods(install, source=None, names=CANDIDATE_MODS):
    """Copy required mods into <install>/mods without sharing writable bytes with the source."""
    source, mods = Path(source or CANDIDATE_MODS_SOURCE), Path(install) / "mods"
    for name in names:
        if not (source / name).is_dir():
            raise RuntimeError(f"keep-candidate: mod {name} missing under {source}")
        shutil.rmtree(mods / name, ignore_errors=True)
        shutil.copytree(source / name, mods / name, copy_function=shutil.copy2)
    return [str(mods / n) for n in names]


def drop_candidate(candidate=None, root=None):
    """Remove the kept candidate install and its record."""
    candidate = Path(candidate or CANDIDATE)
    shutil.rmtree(candidate, ignore_errors=True)
    (Path(root or ROOT) / CANDIDATE_MARK).unlink(missing_ok=True)
    print(f"[merge_gate] candidate dropped: {candidate}", flush=True)


def candidate_identity(install, head, root=None):
    """What the candidate actually runs: its mc2.exe must be the gate's build (same bytes as build64-ninja/mc2.exe) and that
    build must be clean and current for head. Raises RuntimeError otherwise (e.g. the deploy failed and the copy still holds
    the published exe). Returns the exe sha256 and the commit the exe was built from, which may be an ancestor of head."""
    import exe_fingerprint
    root = Path(root or ROOT)
    exe, build = Path(install) / "mc2.exe", root / "build64-ninja" / "mc2.exe"
    try:
        digest, built = sha256_path(exe), sha256_path(build)
    except OSError as exc:
        raise RuntimeError(f"keep-candidate: cannot hash the candidate exe: {exc}") from exc
    if digest != built:
        raise RuntimeError(f"keep-candidate: {exe} is not the gate build {build} (deploy did not land); previous candidate kept")
    fp = exe_fingerprint.extract(exe)
    if not fp.get("present") or not exe_fingerprint.build_current(fp.get("sha"), head, root, bool(fp.get("dirty"))):
        raise RuntimeError(f"keep-candidate: {exe} fingerprint sha={fp.get('sha', 'absent')} dirty={fp.get('dirty')} "
                           f"is not a clean build of {head[:12]}; previous candidate kept")
    return dict(exe_sha256=digest, exe_commit=fp["sha"])


def sha256_path(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def keep_stock_copy(install, head, candidate=None, root=None):
    """Verify the deployed exe, stage campaign mods on the kept stock copy, move it to the fixed candidate path and record
    it. The previous candidate and its record survive any verification or staging failure."""
    candidate = Path(candidate or CANDIDATE)
    identity = candidate_identity(install, head, root)
    stage_candidate_mods(install)
    if candidate.exists():
        shutil.rmtree(candidate)
    os.replace(install, candidate)
    # head = the commit the gate proved; exe_commit = what the exe embeds (an ancestor after data-only commits).
    (Path(root or ROOT) / CANDIDATE_MARK).write_text(json.dumps(dict(path=str(candidate), head=head, created=time.time(),
                                                                     **identity)))
    return candidate


def execute_window(steps, head, dry_run=False, keep_going=False, farm_determinism=False, keep_candidate=False, on_result=None, install=None):
    """Prove a private candidate. Publishing to v0.4 is a separate step (--publish) that runs after the montage has been viewed.
    on_result(rc) runs before the candidate cleanup, so the durable verdict exists even if cleanup fails or hangs."""
    # Fail pins before staging or any runtime work, including under --keep-going.
    pre_gate = [s for s in steps if s[0] in ('harnesses', 'contracts')]
    if pre_gate:
        print('[merge_gate] PRE-GATE harnesses + scoped contracts', flush=True)
        rc = execute(pre_gate, head, dry_run, **({} if dry_run else dict(runner=run_child)))
        if rc:
            if on_result:
                on_result(rc)
            return rc
        steps = [s for s in steps if s not in pre_gate]
    if not dry_run and install is not None and all(e.get("MC2_GATE_SKIP_REASON") for _, _, e in steps):
        # Only skipped stages remain (an offline-only partial gate, e.g. merge_run's `--stages contracts` beside the build): nothing will
        # run on the install, so it is not staged (stage_published cooks/prunes into it while the window's full gate may be using it).
        if on_result:
            on_result(0)
        return 0
    if not dry_run:
        steps = settle_capture_reference(steps, restore=True)
    if install is not None:
        if not dry_run:
            if (any(n == 'deploy' and not e.get('MC2_GATE_SKIP_REASON') for n, _, e in steps)
                    and not (Path(install) / '.deployed_manifest.csv').is_file()):
                rc = run_child([sys.executable, str(ROOT / 'scripts/make-isolated-deploy.py'),
                                '--from', str(CANDIDATE_SEED), '--to', str(install)], cwd=ROOT, env=os.environ.copy())
                if rc.returncode:
                    return rc.returncode
                if any(n == 'playpath' and not e.get('MC2_GATE_SKIP_REASON') for n, _, e in steps):
                    stage_candidate_mods(install)
            swap = any(n.startswith("capture-before") and not e.get("MC2_GATE_SKIP_REASON") for n, _, e in steps)
            if not any(e.get("MC2_GATE_NIGHTLY") == "1" for _, _, e in steps):
                stage_published(install, swap_payload=swap)
        rc = execute_parallel(steps, head, dry_run, keep_going, farm_determinism=farm_determinism)
        if on_result:
            on_result(rc)
        return rc
    deploy = next((s for s in steps if s[0] == "deploy"), None)
    scheduling = dict(farm_determinism=True) if farm_determinism else {}
    if not deploy or deploy[2].get("MC2_GATE_SKIP_REASON"):
        rc = execute_parallel(steps, head, dry_run, keep_going, **scheduling)
        if on_result:
            on_result(rc)
        return rc
    candidate = CANDIDATE
    # Only an active capture-before needs the published exe on the candidate; otherwise keep the frozen payload (r7 finding 2).
    swap = any(n.startswith("capture-before") and not e.get("MC2_GATE_SKIP_REASON") for n, _, e in steps)
    def prove(install):
        # capture-before and capture-after both run on the candidate: before with the published exe, after with the new one.
        if not dry_run:
            stage_published(install, swap_payload=swap)
        return execute_parallel(install_plan(steps, install), head, dry_run, keep_going, **scheduling)
    if dry_run:
        return prove(candidate)
    cache_started = time.monotonic()
    seed = gate_reuse.deployed_seed(ROOT, head) or CANDIDATE_SEED
    TIMINGS["cache"] = TIMINGS.get("cache", 0.0) + time.monotonic() - cache_started
    context = stock_copy(seed, parent=CANDIDATE_SEED.parent, **(dict(keep=True) if keep_candidate else {}))
    install = context.__enter__()
    rc = 1
    try:
        rc = prove(install)
        return rc
    finally:
        if on_result:
            on_result(rc)
        cleanup_started = time.monotonic()
        try:
            context.__exit__(None, None, None)
        except Exception as exc:  # noqa: BLE001 - recorded beside the verdict, never alters it
            CLEANUP_ERRORS.append(f"candidate {install}: {exc}")
            print(f"[merge_gate] cleanup error (verdict unchanged): {exc}", flush=True)
        TIMINGS["cleanup"] = TIMINGS.get("cleanup", 0.0) + time.monotonic() - cleanup_started
        if keep_candidate:
            try:
                kept = keep_stock_copy(install, head)
            except Exception as exc:  # never mask the gate verdict; main() reports this after it
                shutil.rmtree(install, ignore_errors=True)  # keep=True skipped stock_copy's cleanup
                CANDIDATE_ERRORS.append(f"{type(exc).__name__}: {exc}")
            else:
                print(f"[merge_gate] CANDIDATE_KEPT path={kept} head={head[:12]} (walks: sweep_campaign stock|MechCommanderOmnitech <secs> {kept}; "
                      "remove with --drop-candidate)", flush=True)


GREEN_MARK = "build64-ninja/last-green-gate.json"
#: --isolated-verdict runs (nightly) leave GREEN_MARK alone but record their verdict here; a newer non-PASS verdict at the
#: marked HEAD revokes publication (Sol P1: a red nightly at the same HEAD must not leave publish authorised).
ISOLATED_MARK = "build64-ninja/last-isolated-verdict.json"


def record_isolated_verdict(head, verdict):
    (ROOT / ISOLATED_MARK).write_text(json.dumps(dict(head=head, verdict=verdict, finished=time.time())))


def publish_revoked(head, mark):
    """The reason a green marker no longer authorises publishing HEAD (a newer isolated non-PASS verdict at that HEAD), or ''."""
    try:
        iso = json.loads((ROOT / ISOLATED_MARK).read_text())
    except FileNotFoundError:
        return ""
    except (OSError, ValueError) as exc:  # unreadable/torn marker: fail closed (p31)
        return f"the isolated verdict marker is unreadable ({ISOLATED_MARK}: {exc})"
    if not isinstance(iso, dict):
        return f"the isolated verdict marker is malformed ({ISOLATED_MARK})"
    if iso.get("head") == head and iso.get("verdict") != "PASS" and iso.get("finished", 0) >= mark.get("finished", 0):
        return f"a newer isolated gate run at this HEAD ended {iso.get('verdict')} ({ISOLATED_MARK})"
    return ""


def verdict_of(result, steps, failed=None):
    """(verdict, skipped): PASS only when every row ran green; a skipped required row is PARTIAL, host-only reds are INFRA."""
    failed = FAILED_STAGES if failed is None else failed
    na = {n for n, _, e in steps if e.get("MC2_GATE_NA")}   # diff-not-applicable rows: N/A, not skipped
    skipped = [n for n, _, e in steps if e.get("MC2_GATE_SKIP_REASON") and not e.get("MC2_GATE_REUSE_STAGE") and n not in na]
    skipped += [n for n, row in ROW_RESULTS.items() if row["status"].startswith("SKIP") and n not in skipped and n not in na]
    infra_only = bool(result and failed and all(s.startswith("INFRA") for _, s in failed))
    return ("INFRA" if infra_only else "FAIL" if result else ("PARTIAL" if skipped else "PASS")), skipped


def archive_prior_verdict(proof):
    """A resumed gate reuses its proof dir: keep the earlier run's verdict as gate-verdict-<n>.json (first free n) before the
    new run writes gate-verdict.json, so a 3-run window keeps all three (meta-0220 P1#5)."""
    proof = Path(proof)
    prior = proof / "gate-verdict.json"
    if not prior.is_file():
        return None
    n = 1
    while (proof / f"gate-verdict-{n}.json").exists():
        n += 1
    target = proof / f"gate-verdict-{n}.json"
    os.replace(prior, target)
    return target


def write_verdict(paths, *, head, branch, verdict, steps, skipped, artifacts, timings, cleanup_errors, tier=0, window=None):
    """The durable structured verdict (schema 1). Written atomically; written BEFORE cleanup and again after it with the same verdict."""
    reasons = {n: e["MC2_GATE_SKIP_REASON"] for n, _, e in steps if e.get("MC2_GATE_SKIP_REASON")}
    reasons.update({n: r["status"][len("SKIP: "):] for n, r in ROW_RESULTS.items() if r["status"].startswith("SKIP: ")})
    data = dict(schema=1, head=head, branch=branch, window=window, tier=tier, verdict=verdict, complete=verdict == "PASS",
                gate_gpu=dict(GATE_GPU) or None,
                wall_s=round(timings.get("wall", 0.0), 1),
                host_lease_wait_s=round(timings.get("host_lease_wait", 0.0), 1),
                stage_reasons={n: e.get("MC2_GATE_REASON", "scheduled tier") for n, _, e in steps},
                required=[n for n, _, _ in steps],
                executed={n: r for n, r in ROW_RESULTS.items() if not r["status"].startswith(("SKIP", "DRY-RUN"))},
                skipped={n: reasons.get(n, "not run") for n in skipped},
                stage_table=[dict(name=n, status=r["status"], seconds=round(r.get("seconds", 0.0), 1),
                                  scheduler_wait_s=round(r.get("scheduler_wait_seconds", 0.0), 1))
                             for n, r in sorted(ROW_RESULTS.items(), key=lambda kv: -kv[1].get("seconds", 0.0))],
                # N/A rows (MC2_GATE_NA: the diff has no inputs for them) are recorded apart, never as not_run: the push guard
                # (main_red_alarm) refuses any not_run, so a test-only tip passed and was still refused (merge-1218-185750).
                not_applicable=[n for n, _, e in steps if e.get("MC2_GATE_NA") and n not in ROW_RESULTS],
                not_run=[n for n, _, e in steps if n not in ROW_RESULTS and n not in skipped and not e.get("MC2_GATE_NA")],
                failed=[dict(name=n, status=s) for n, s in FAILED_STAGES],
                crashes=list(CRASHES),
                advisory=[dict(name=n, status=r["status"]) for n, r in ROW_RESULTS.items() if r["status"].startswith(ADVISORY_PREFIX)],
                artifacts=artifacts, timings={k: round(v, 1) for k, v in timings.items()},
                cleanup_errors=list(cleanup_errors), written=time.time())
    data["failure_summary"] = "; ".join(
        [f"{n}: {s} (see gate.log)" for n, s in FAILED_STAGES]
        + [f"{n}: NOT RUN ({data['skipped'].get(n, 'execution stopped before stage')})"
           for n in dict.fromkeys([*skipped, *data["not_run"]])]) or "none"
    try:   # a --hotfix direct nifty merge is named in the verdict
        window = json.loads((ROOT / "build64-ninja/merge-window.json").read_text())
        if window.get("hotfix") and window.get("head") == head:
            data["hotfix"] = True
    except (OSError, ValueError):
        pass
    text = json.dumps(data, indent=2)
    for path in paths:
        path = Path(path)
        path.parent.mkdir(parents=True, exist_ok=True)
        tmp = path.with_name(path.name + ".tmp")
        tmp.write_text(text, encoding="utf-8")
        os.replace(tmp, path)
    return data


#: Per-merge gate wall budget, excluding host lease wait (11-30 pare-down).
GATE_BUDGET_SECONDS = 12 * 60
#: Read by the orchestrator tick: an over-budget gate names its slowest rows here, so the next pare-down starts from data.
GATE_OVERRUN_FILE = Path(os.environ.get("MC2_GATE_OVERRUN_FILE", "A:/Games/mc2-ops/gate-time-overrun.txt"))


def gate_budget(tier, wall, lease_wait, head="", out=None):
    """Every gate prints its per-stage seconds; a per-merge (tier 0) gate over GATE_BUDGET_SECONDS appends its slowest rows to
    GATE_OVERRUN_FILE. Returns True when over budget."""
    rows = sorted(ROW_RESULTS, key=lambda n: ROW_RESULTS[n].get("seconds", 0) or 0, reverse=True)
    pre = PREFLIGHT_PARTS.get('total', 0.0)   # runs before the first row and was in no line: it grew from 85 to 203 s and nothing said so (12-21)
    print("[GATE_TIME] " + ", ".join([f"preflight={pre:.0f}s"] * bool(pre) + [f"{n}={ROW_RESULTS[n].get('seconds', 0) or 0:.0f}s" for n in rows]),
          flush=True)
    stamp = f"{time.strftime('%Y-%m-%d %H:%M')} head={head[:12]}"

    def over(line):
        print("[GATE_BUDGET] OVER: " + line, flush=True)
        try:
            with Path(out or GATE_OVERRUN_FILE).open("a", encoding="utf-8") as f:
                f.write(line + "\n")
        except OSError as exc:
            print(f"[GATE_BUDGET] WARNING: could not write {out or GATE_OVERRUN_FILE}: {exc}", flush=True)
    if tier == 0 and pre > PREFLIGHT_BUDGET_SECONDS:
        over(f"{stamp} preflight {pre:.0f}s > budget {PREFLIGHT_BUDGET_SECONDS}s; parts: "
             + ", ".join(f"{n}={s:.0f}s" for n, s in sorted(PREFLIGHT_PARTS.items(), key=lambda p: -p[1]) if n != 'total'))
    if tier != 0 or wall - lease_wait <= GATE_BUDGET_SECONDS:
        return False
    over(f"{stamp} gate {wall - lease_wait:.0f}s > budget {GATE_BUDGET_SECONDS}s "
         f"(host lease wait {lease_wait:.0f}s excluded); slowest: "
         + ", ".join(f"{n}={ROW_RESULTS[n].get('seconds', 0) or 0:.0f}s" for n in rows[:5]))
    return True


MAD_LIMIT = 0.05
DECLARED_VIEWS = {}
DECLARED_MAD_BOUND = 0.5


COMPARE_BOOKMARKS = ("mc2_01_saved_205644", "mc2_10_saved_204523")


def raw_mads(output):
    """{bookmark: unrounded MAD} from the summary.json that ab.py names on its '[ab] wrote <dir>' line (the printed table is rounded)."""
    raw = {}
    for line in (output or "").splitlines():
        if line.startswith("[ab] wrote "):
            try:
                rows = json.loads((Path(line[len("[ab] wrote "):].strip()) / "summary.json").read_text()).get("rows", [])
                raw.update({(r["bookmark"] if r.get("pose", r["bookmark"]) == r["bookmark"] else f"{r['bookmark']}/{r['pose']}"): float(r["mad"])
                            for r in rows})
            except (OSError, ValueError, KeyError, TypeError):
                pass
    return raw


def parse_declared_views(items):
    """['name', 'name=maxMAD'] -> {name: bound}; a bare name gets DECLARED_MAD_BOUND."""
    out = {}
    for item in items or ():
        name, sep, bound = item.partition("=")
        try:
            out[name.strip()] = float(bound) if sep else DECLARED_MAD_BOUND
        except ValueError:
            raise argparse.ArgumentTypeError("--declared-view %r: bound %r is not a number (expected NAME or NAME=maxMAD)" % (item, bound))
    return out


POST_SCOPE_RE = re.compile(r"VKIsl\.Post\.\w+")


def capture_post_scopes(capture_dir):
    """Set of VKIsl.Post.* scope names in every per-bookmark *_capture.log under a capture dir (the pipeline signature)."""
    scopes = set()
    for log in Path(capture_dir).glob("*/*_capture.log"):
        scopes.update(POST_SCOPE_RE.findall(log.read_text(encoding="utf-8", errors="replace")))
    return scopes


#: Captures whose engine log must show GPU vegetation. mc2_01 (day) has vegetation on every tier1 run (smoke's vegetation_floor_missing
#: rule in scripts/smoke_lib/logparse.py lists more maps); the mission sidecars do not say whether a map has vegetation, so this is a
#: small explicit table. W138c: the first capture-before lacked vegetation (a base red) and nobody noticed until the montage.
VEGETATION_CAPTURE_STEMS = ("mc2_01",)
VEGETATION_LINE_RE = re.compile(r"native_geometry kind=vegetation\b")


def capture_vegetation_problem(capture_dir, stems=VEGETATION_CAPTURE_STEMS):
    """None, or why a capture under `capture_dir` has no vegetation: a *_capture.log of a stem in `stems` with no
    `native_geometry kind=vegetation` line. A stem with no log at all is not judged here (the capture row reports that)."""
    bad = []
    for stem in stems:
        for log in sorted(Path(capture_dir).glob(f"*/{stem}*_capture.log")):
            if not VEGETATION_LINE_RE.search(log.read_text(encoding="utf-8", errors="replace")):
                bad.append(log.name)
    return (f"no `native_geometry kind=vegetation` line in {', '.join(bad)}: the capture ran without vegetation (a base red or a "
            "refused vegetation population), so its montage cannot be a baseline") if bad else None


def capture_pipeline_mismatch(before_dir, after_dir):
    """None when the before/after captures ran the same post pipeline (or a side has no log evidence), else (infra, reason).

    infra is True ONLY for a proven environment mismatch: the before capture recorded AT CAPTURE TIME (capture_run.log
    fsr_dll=missing) that its install lacked amd_fidelityfx_vk.dll, and the only difference is the FSR scopes the after side
    adds (W126: no FSR AA from a bad seed). The install's current state is never evidence (p31: a deleted old install looked
    like a missing DLL). Any other scope difference, or no capture-time record, is an unexplained pipeline change: the caller
    reports FAIL and still evaluates MAD, because a product regression can look exactly like this."""
    before, after = capture_post_scopes(before_dir), capture_post_scopes(after_dir)
    if not before or not after or before == after:
        return None  # no log evidence on a side: stay with the pixel verdict
    install = recorded = ""
    try:
        text = (Path(before_dir) / "capture_run.log").read_text(encoding="utf-8", errors="replace")
        match = re.search(r"install=(\S+)", text)
        install = match.group(1) if match else ""
        match = re.search(r"\bfsr_dll=(present|missing)\b", text)
        recorded = match.group(1) if match else ""
    except OSError:
        pass
    miss = recorded == "missing"
    infra = miss and not (before - after) and (after - before) <= FSR_SCOPES
    return infra, ("capture pipelines differ%s: only before has %s, only after has %s; seed %s%s"
                   % (", not a pixel result" if infra else " without a proven environment cause",
                      sorted(before - after) or "-", sorted(after - before) or "-",
                      "MISSed amd_fidelityfx_vk.dll" if miss else
                      "has amd_fidelityfx_vk.dll" if recorded else "has no capture-time DLL record",
                      f" ({install})" if install else ""))


#: The scopes a missing amd_fidelityfx_vk.dll removes; no other scope difference is explained by that environment.
FSR_SCOPES = frozenset({"VKIsl.Post.FsrAA", "VKIsl.Post.MotionVectors"})


def mad_flags(output, declared=(), expected=()):
    """Bookmarks in ab.py --compare-only output ('name | MAD | ...') whose MAD exceeds MAD_LIMIT, or, for a declared view, its declared bound.
    declared is {name: maxMAD} (a plain set/list means DECLARED_MAD_BOUND each). A declared view still needs a row (when expected) with a numeric MAD under its bound.
    Fail closed: an expected bookmark with no row (crashed capture), a 'missing png' line, or a size mismatch is a flag too."""
    if not isinstance(declared, dict):
        declared = {name: DECLARED_MAD_BOUND for name in declared}
    bad, seen, col = [], set(), 1  # ab.py's header names the MAD column ('bookmark | FLIP mean | FLIP p99 | MAD | %>24')
    raw = raw_mads(output)
    for line in (output or "").splitlines():
        if "missing png" in line or "missing or empty png" in line or "size mismatch" in line:
            bad.append(line.strip().replace("[ab] ", "")[:80])
            continue
        if line.startswith("[pixel_hist] "):
            continue  # informational, not a MAD row (its own text contains '|')
        cells = [c.strip() for c in line.split("|")]
        if len(cells) < 2:
            continue
        if cells[0] == "bookmark":
            col = cells.index("MAD") if "MAD" in cells else 1
            continue  # table header
        cell = cells[col] if col < len(cells) else ""
        try:
            mad = float(cell)
        except ValueError:
            mad = float("nan")
        if math.isnan(mad):
            bad.append(f"{cells[0]}=non-numeric MAD '{cell[:20]}'")  # a nan/n-a row is never a pass, declared or not
            continue
        seen.add(cells[0])
        seen.add(cells[0].split("/")[0])   # a per-pose row 'bm/pose' also counts as a row for 'bm'
        mad = max(mad, raw.get(cells[0], mad))   # the unrounded value can only raise the printed one: a printed 0.05 can be a real 0.0539
        limit = declared.get(cells[0], MAD_LIMIT)   # a declared bound is for its exact name; poses are declared as bm/pose
        if mad > limit:
            bad.append(f"{cells[0]}={cell}" + (f" (declared bound {limit})" if cells[0] in declared else ""))
    bad.extend(f"{name}=no compare row" for name in expected if name not in seen)
    return bad


def publish(head, dry_run=False):
    """Deploy the verified build to v0.4, only for a HEAD whose gate was green and complete (run after viewing the montage)."""
    try:
        mark = json.loads((ROOT / GREEN_MARK).read_text())
    except (OSError, ValueError):
        mark = {}
    if mark.get("head") != head and not dry_run:
        print(f"[merge_gate] publish-v0.4: refused; no complete green gate recorded for HEAD {head[:12]} ({GREEN_MARK})")
        return 1
    revoked = publish_revoked(head, mark)
    if revoked and not dry_run:
        print(f"[merge_gate] publish-v0.4: refused; {revoked}")
        return 1
    deploy = next(s for s in plan(1) if s[0] == "deploy")
    rc = execute([("publish-v0.4", deploy[1], {})], head, dry_run)
    if rc == 0 and not dry_run:
        drop_candidate()
    return rc


def deploy_failed_hold(steps):
    """Every exe-dependent row after a failed deploy becomes a recorded SKIP 'NOT_RUN(deploy failed)' that never launches."""
    why = "NOT_RUN(deploy failed)"
    return [(n, c, dict(e, MC2_GATE_SKIP_REASON=why)) for n, c, e in steps if n not in OFFLINE_STAGES and n != "deploy"]


def fail_fast_hold(steps):
    """The rows a red prerequisite holds back: every active non-offline row becomes a recorded SKIP that never launches."""
    why = f"prerequisite {PREREQUISITE} failed (fail-fast; --keep-going runs them)"
    return [(n, c, e if e.get("MC2_GATE_SKIP_REASON") else dict(e, MC2_GATE_SKIP_REASON=why))
            for n, c, e in steps if not e.get("MC2_GATE_REUSE_STAGE") and n not in OFFLINE_STAGES]


def close_clone(context):
    """Remove a stock-copy clone. A cleanup failure is recorded for the verdict and never changes it."""
    try:
        context.__exit__(None, None, None)
    except Exception as exc:  # noqa: BLE001 - cleanup must not alter the verdict
        CLEANUP_ERRORS.append(f"stock-copy clone: {exc}")
        print(f"[merge_gate] cleanup error (verdict unchanged): {exc}", flush=True)


def execute_parallel(steps, head, dry_run=False, keep_going=False, farm_determinism=False):
    """Overlap isolated mods/determinism with the stock install chain.

    Each harness takes its own FIFO host slot. Never share a batch token between
    workers: that would assign both engines the same affinity and reservation.
    Before/deploy/after remain ordered, and every child is joined before return.
    """
    if dry_run:
        print("Coverage plan: two host slots; isolated mods then determinism/saveload overlap stock captures; contracts/harnesses overlap"
              + ("; non-windowed determinism on farm; mc2_10 remains local" if farm_determinism else ""))
        return execute(steps, head, True)
    if os.environ.get("MC2_HOST_LEASE_BATCH"):
        if farm_determinism:
            print("[merge_gate] farm determinism off: an inherited host batch reservation forces local serial execution", flush=True)
        print("Coverage plan: inherited batch reservation requires serial execution")
        return execute(steps, head, runner=run_child, hold_after_failed_deploy=True)
    pending = []
    completed = {}
    reused = [s for s in steps if s[2].get("MC2_GATE_REUSE_STAGE")]
    steps = [s for s in steps if s not in reused]
    farm = [s for s in steps if farm_determinism and s[0].startswith("determinism-")
            and s[0] != 'determinism-' + WINDOWED_DETERMINISM
            and not s[2].get("MC2_GATE_SKIP_REASON")]
    steps = [s for s in steps if s not in farm]
    with ThreadPoolExecutor(max_workers=3 + sum(s[0] in OFFLINE_STAGES for s in steps) + bool(farm)) as pool:
        def runner(command, cwd, env):
            with install_lock(command):
                return run_child(command, cwd=cwd, env=env)
        # The wrapper deliberately leaves leasing to each harness, rather than
        # execute's legacy exclusive reservation for a serial chain.
        stock = []
        mods, determinism = [], []
        for step in steps:
            (mods if step[0] in MOD_BATTERY_STAGES else stock).append(step)
        # Save fixtures share Windows' user save directory, so stay on one worker.
        # Determinism has no writes there and consumes its own named artifacts.
        # With mods scope-skipped (or absent) worker B is idle: 2 or more live determinism rows still go 2-wide on the
        # clone (each row takes its own FIFO host slot, so the lease and MC2_HOST_GAME_SLOTS stay in charge). Saveload
        # rows stay on A: unproven on a clone, and they hold the install's save fixtures.
        loads = [s for s in stock if s[0] == "mission-load" and s[2].get("MC2_GATE_BASE")
                 and not s[2].get("MC2_GATE_SKIP_REASON")]
        live_det = [s for s in stock if (s[0].startswith("determinism-") or s[0] in CLONE_SAFE_ROWS)
                    and s not in loads
                    and not s[2].get("MC2_GATE_SKIP_REASON")]
        if (any(not s[2].get("MC2_GATE_SKIP_REASON") for s in mods) or len(live_det) >= 2
                or any(s[0] in CLONE_SAFE_ROWS for s in live_det)):
            determinism = live_det
        if determinism:
            stock = [s for s in stock if s not in determinism]
            # Balance the two workers by last-run durations (A2): A = post-deploy stock rows, B = mods; the
            # headless/clone-safe rows go to whichever is lighter. Saves stay on A (install).
            deploy_at = next((i for i, s in enumerate(stock) if s[0] == "deploy"), -1)
            load_a = sum(stage_seconds(s[0]) for s in stock[deploy_at + 1:] if not s[2].get("MC2_GATE_SKIP_REASON")
                         and s[0] not in OFFLINE_STAGES)
            load_b = sum(stage_seconds(s[0]) for s in mods if not s[2].get("MC2_GATE_SKIP_REASON"))
            to_a, determinism = balance_movable(determinism, load_a, load_b)
            stock += to_a
            print(f"[merge_gate] worker balance: A+={[s[0] for s in to_a]} B+={[s[0] for s in determinism]} (A={load_a:.0f}s B={load_b:.0f}s before)", flush=True)
        # Save rows have private MC2_SAVE_DIR dirs, so they no longer wait for the mods battery.
        offline = [s for s in stock if s[0] in OFFLINE_STAGES]
        pending.extend(pool.submit(execute, [s], head, runner=runner, completed=completed) for s in offline)
        offline_result = 0
        stock = [s for s in stock if s not in offline]
        boundary = next((i + 1 for i, s in enumerate(stock) if s[0] == "deploy"), 0)
        prefix = stock[:boundary]
        result = execute(prefix, head, runner=runner, completed=completed) if prefix else offline_result
        if result:
            if not keep_going:
                return result  # do not launch runtime proofs after a failed deploy/offline check
            if not stage_passed(completed.get("deploy", "PASS")):
                # Every later row runs the exe the failed deploy left behind (the seed): never run, never recorded as PASS.
                held = deploy_failed_hold(stock[boundary:] + mods + determinism + farm)
                if held:
                    result |= execute(held, head, runner=runner, completed=completed)
                return result
            print("[merge_gate] --keep-going: deploy/pre-stage failure recorded; later stages still run", flush=True)
        if mods and not any(not s[2].get("MC2_GATE_SKIP_REASON") for s in mods):
            # Every mods row is skipped or inactive: record the SKIP, take no clone snapshot (r7 finding 1).
            result |= execute(mods, head, runner=runner, completed=completed)
            mods = []
        copy_context, copy_future = None, None
        if mods or determinism:
            command = next((c for _, c, _ in determinism + stock if "--install" in c), None)
            if command:
                install = Path(command[command.index("--install") + 1]).resolve()
                copy_context = stock_copy(install)
                copy_future = pool.submit(copy_context.__enter__)
                # Snapshot before any runtime harness mutates the live install.
                try:
                    copy_future.result()
                except (OSError, RuntimeError) as exc:
                    print(f"[merge_gate] stock-copy FAIL (not waived): {exc}", flush=True)
                    return 1
        # Fail-fast Windows prerequisite: the real smoke-lite (day + night, core + sync validation) runs right after
        # deploy and before every long game row; red schedules none of them (--keep-going keeps the exhaustive run).
        rest = stock[boundary:]
        loads = [s for s in loads if s in rest]
        prereq = next((s for s in rest if s[0] == PREREQUISITE and not s[2].get("MC2_GATE_SKIP_REASON")), None)
        if prereq and not result:
            rest = [s for s in rest if s is not prereq]
            stock = stock[:boundary] + rest
            prereq_result = execute([prereq], head, runner=runner, completed=completed)
            if prereq_result and not keep_going:
                held = fail_fast_hold(rest + mods + determinism + farm)
                if held:
                    execute(held, head, runner=runner, completed=completed)
                if copy_future:
                    close_clone(copy_context)
                return 1
            result |= prereq_result
        if loads:
            rest = [s for s in rest if s not in loads]
            stock = stock[:boundary] + rest
            pending.append(pool.submit(execute, loads, head, runner=runner, completed=completed))
        if farm:
            remote_envs = {farm_key(c): e for _, c, e in farm}
            def farm_runner(command, cwd, env):
                return farm_stage(command, remote_envs[farm_key(command)], local_env=env)
            pending.append(pool.submit(execute, farm, head, runner=farm_runner, completed=completed))
        if mods or determinism:
            # Without a private stock snapshot, keep mod staging away from
            # stock harness writes to the live install's configs.
            if not copy_future:
                result |= execute(mods, head, runner=runner, completed=completed)
            def auxiliary():
                try:
                    result = 0
                    if copy_future:
                        clone = copy_future.result()
                        remapped = []
                        for n, c, e in mods + determinism:
                            command = list(c)
                            for option in ("--install", "--base-install", "--exe", "--ref-exe"):
                                if option in command:
                                    i = command.index(option) + 1
                                    command[i] = command[i].replace(str(install), str(clone)).replace(install.as_posix(), clone.as_posix())
                            remapped.append((n, command, e))
                        # The clone chain runs beside the stock chain: route it to the auxiliary GPU (r7 finding 3).
                        mod_rows = [s for s in remapped if s[0] in MOD_BATTERY_STAGES]
                        if mod_rows:
                            result |= execute(mod_rows, head, runner=runner, completed=completed, device=None)
                        others = [s for s in remapped if s[0] not in MOD_BATTERY_STAGES]
                        if others:
                            result |= execute(others, head, runner=runner, completed=completed, device=None)
                    return result
                except (OSError, RuntimeError) as exc:
                    print(f"[merge_gate] stock-copy/determinism FAIL (not waived): {exc}", flush=True)
                    return 1
                finally:
                    if copy_future:
                        try:
                            copy_future.result()
                        except (OSError, RuntimeError):
                            pass  # stock_copy already cleaned an incomplete copy
                        else:
                            close_clone(copy_context)
            pending.append(pool.submit(auxiliary))
        result |= execute(stock[boundary:], head, runner=runner, completed=completed) if stock[boundary:] else 0
        for future in pending:
            result |= future.result()
        # Reuse can depend on both workers. Join them before reading their verdicts.
        if reused:
            result |= execute(reused, head, runner=runner, completed=completed)
    return result


def validate_before(before_dir, expected_sha):
    """Require saved day/night evidence from the explicitly named pre-deploy exe."""
    if not expected_sha or len(expected_sha) != 64 or any(c not in "0123456789abcdefABCDEF" for c in expected_sha):
        raise ValueError("--before-dir requires --expect-pre-exe-sha (64 hex characters)")
    try:
        manifest = json.loads((Path(before_dir) / "capture_run.json").read_text(encoding="utf-8"))
        actual = manifest["identity"]["exe"]["sha256"]
        if actual.lower() != expected_sha.lower():
            raise ValueError("before evidence exe SHA does not match --expect-pre-exe-sha")
        poses = {pose["bookmark"]: pose for pose in manifest["poses"]}
        for bookmark in ("mc2_01_saved_205644", "mc2_10_saved_204523"):
            pose = poses[bookmark]
            png = Path(pose["primary_png"])
            if not png.is_absolute():
                png = Path(before_dir) / png
            if not pose["all_present"] or not png.is_file():
                raise ValueError(f"before evidence missing capture: {bookmark}")
    except (OSError, KeyError, TypeError, AttributeError) as exc:
        raise ValueError(f"invalid before evidence: {exc}") from exc


def log_lease_holders():
    from smoke_lib import host_lease
    state = host_lease.status()
    seen = set()
    for rec in state["slots"]:
        if rec.get("pid") in seen:
            continue
        seen.add(rec.get("pid"))
        elapsed = max(0, time.time() - float(rec.get("since", time.time())))
        print(f"[merge_gate] lease holder pid={rec.get('pid')} label={rec.get('label')} "
              f"cwd={rec.get('cwd')} held={elapsed:.0f}s", flush=True)
    if not state["slots"]:
        print("[merge_gate] lease slots free", flush=True)


def child_lease_reports(overrides):
    """Snapshot only this row's original smoke reports, excluding copied evidence. lease-wait-*.json is what run_smoke leaves
    when the host lease times out, before it has a run folder or a report."""
    root = overrides.get("MC2_SMOKE_ARTIFACT_ROOT")
    return {p: (p.stat().st_mtime_ns, p.stat().st_size)
            for pattern in ("report.json", "lease-wait-*.json") for p in Path(root).rglob(pattern)} if root else {}


BOX_SMOKE_ROWS = ("mission-load", "mission-load-13", "mission-load-all", "tier1", "tier1-full")


def box_smoke_row(command, overrides):
    # Use the box install and the same smoke arguments as the host proof.
    args = list(command[2:])
    if "--deploy" in args:
        i = args.index("--deploy")
        del args[i:i + 2]
    if "--exe" in args:
        i = args.index("--exe")
        del args[i:i + 2]
    env = [f"{key}={value}" for key, value in overrides.items()
           if key in {"MC2_DEBUG_STATE_DUMP", "MC2_DIAG_TAGS", "MC2_VULKAN_VALIDATION"}]
    return "gpu:" + shlex.join(["env", *env, "python3", "scripts/run_smoke.py", *args]) + ' --exe "$I/mc2"'


def gate_verdict_line(verdict, failed, wall):
    rows = " | ".join(f"{name}: {ROW_RESULTS.get(name, {}).get('error') or status}"
                      for name, status in failed)
    detail = rows or (verdict if verdict != "PASS" else "")
    return f"[merge_gate] {'PASS' if verdict == 'PASS' else 'FAIL'} wall={wall:.1f}s" + (f" | {detail}" if detail else "")


def first_row_error(output):
    return next((line.strip() for line in output.splitlines()
                 if re.search(r"\b(?:[A-Za-z]*error[: ]|fatal[: ]|hard fail|fail[: ]|timed? out|timeout)", line, re.I)
                 and "EXPECTED-ABORT" not in line), "")


class _BatchGate:
    """Writer/reader gate between the gate's exclusive host batch (writer: game_batch) and its other game-launching rows
    (readers: game_row). A reader that ran while the batch was held would queue behind the gate's own lease for the full
    lease timeout (self-deadlock, merge-gate-df78e32). Readers overlap each other; a writer waits for them, then excludes all."""
    def __init__(self):
        self.cond = threading.Condition()
        self.readers = 0
        self.writer = False
        self.writers_waiting = 0

    @contextmanager
    def write(self):
        with self.cond:
            self.writers_waiting += 1
            self.cond.wait_for(lambda: not self.writer and self.readers == 0)
            self.writers_waiting -= 1
            self.writer = True
        try:
            yield
        finally:
            with self.cond:
                self.writer = False
                self.cond.notify_all()

    @contextmanager
    def read(self):
        with self.cond:
            self.cond.wait_for(lambda: not self.writer and not self.writers_waiting)
            self.readers += 1
        try:
            yield
        finally:
            with self.cond:
                self.readers -= 1
                self.cond.notify_all()


BATCH_GATE = _BatchGate()
GAME_ROW_SCRIPTS = ("run_smoke.py", "run_player_path.py", "video_decode_smoke.py", "check-default-build-quiet.py")


def launches_game(name, command):
    """True for a gate row whose child takes the host game lease itself (a harness that starts an engine)."""
    return (name.startswith(("determinism-", "saveload-", "mods")) or
            any(Path(str(arg)).name in GAME_ROW_SCRIPTS for arg in command))


@contextmanager
def game_row(name, command):
    """Run a lease-taking row only while the gate holds no exclusive batch of its own (see _BatchGate)."""
    if not launches_game(name, command) or os.environ.get("MC2_HOST_LEASE_BATCH"):
        yield
        return
    with BATCH_GATE.read():
        yield


@contextmanager
def game_batch(timeout_s=600):
    """Reserve one place on the card for the serial game proof chain."""
    from smoke_lib import host_lease
    if os.environ.get(host_lease.BATCH_ENV):
        yield {}
        return
    tag = f"merge-gate-{os.getpid()}"
    with BATCH_GATE.write():
        started = time.monotonic()
        try:
            pid = host_lease.hold(tag, ttl_s=EXCLUSIVE_TTL_S, timeout_s=timeout_s)   # one place: these games are small ones with a fixed
            # clock, and a lane's game may play beside them (owner 12-23). Until then the hold was exclusive; a 4K game still gets the card alone (nofocus.spawn).
        finally:   # a hold that times out raises: that wait is lease wait too
            TIMINGS["host_lease_wait"] = TIMINGS.get("host_lease_wait", 0.0) + time.monotonic() - started
        try:
            yield {host_lease.BATCH_ENV: tag}
        finally:
            _release_game_batch(host_lease, tag, pid)


def _release_game_batch(host_lease, tag, pid):
    host_lease.release_batch(tag)
    import psutil
    try:
        holder = psutil.Process(pid)
        try:
            holder.wait(timeout=5)
        except psutil.TimeoutExpired:
            holder.terminate()   # exactly the holder process this invocation started
            holder.wait(timeout=3)
    except psutil.NoSuchProcess:
        pass


def check_capture_commit(name, command, head):
    """Reject candidate-as-baseline and stale after captures before launch or reuse."""
    if not name.startswith(EXCLUSIVE_PREFIXES):
        return
    from exe_fingerprint import extract, sha_agrees
    install = Path(command[command.index("--install") + 1])
    fp = extract(install / "mc2.exe")
    commit = fp.get("sha") if fp.get("present") else None
    same = sha_agrees(commit, head)
    if same is None or (same if name.startswith("capture-before") else not same):
        raise RuntimeError(f"{name}: wrong capture src_commit={commit}; HEAD={head}")
    print(f"[merge_gate] {name} provenance PASS src_commit={commit} HEAD={head}", flush=True)


def post_deploy_data_status(name, command, status):
    """Check the selected install after deployment, including reused deploys."""
    if name != 'deploy' or not stage_passed(status) or '--allow-new-target' not in command:
        return status
    from gate_proc import data_fingerprint_check
    target = command[command.index('--allow-new-target') - 1]
    try:
        verdict, detail = data_fingerprint_check(str(ROOT), install=target)
    except (OSError, ValueError) as exc:
        verdict, detail = 'FAIL', str(exc)
    print(f'[merge_gate] post-deploy data_fingerprint: {verdict} {detail}', flush=True)
    if verdict == 'FAIL':
        return (f'FAIL: post-deploy data_fingerprint: {detail}; fix: '
                + subprocess.list2cmdline([sys.executable, 'scripts/deploy_payload.py', target,
                                          '--ninja', '--allow-new-target', '--full-verify']))
    return status


def execute(steps, head, dry_run=False, runner=run_child, completed=None, device=None, hold_after_failed_deploy=False):
    """Run every stage and return nonzero if any stage failed. device: MC2_VK_DEVICE for this chain's game rows (None = gate GPU)."""
    if not steps:
        raise ValueError("no stages selected; gate requires at least one stage")
    results = []
    mod_summary = {}   # mods/mods-slim: per-mod result words for the summary and the verdict row
    completed = {} if completed is None else completed
    failed = False
    for name, command, overrides in steps:
        advisory = name in NON_BLOCKING_STAGES and (not name.startswith("capture-before") or overrides.get("MC2_GATE_NIGHTLY") == "1")
        if (hold_after_failed_deploy and "deploy" in completed and not stage_passed(completed["deploy"])
                and name not in OFFLINE_STAGES and name != "deploy" and not overrides.get("MC2_GATE_SKIP_REASON")):
            overrides = dict(overrides, MC2_GATE_SKIP_REASON="NOT_RUN(deploy failed)")  # serial path: same hold as execute_parallel
        if not dry_run and STOP_REQUESTED.is_set():
            status = "FAIL: not run, gate interrupted after the previous stage (rerun reuses finished stages)"
            print(f"[merge_gate] {name}: {status}", flush=True)
            results.append((name, status, 0.0))
            completed[name] = status
            failed = True
            continue
        if not dry_run and not overrides.get("MC2_GATE_SKIP_REASON"):
            try:
                check_capture_commit(name, command, head)
            except RuntimeError as exc:
                status = f"FAIL: {exc}"
                print(f"[merge_gate] {status}", flush=True)
                results.append((name, status, 0.0))
                completed[name] = status
                ROW_RESULTS[name] = dict(status=status, seconds=0.0)
                failed = True
                continue
        if not dry_run and ACTIVE_STATE and BESIDE is not None and name in BESIDE_STAGES and not overrides.get("MC2_GATE_SKIP_REASON"):
            adopt_beside(ACTIVE_STATE, name, BESIDE)
        if not dry_run and ACTIVE_STATE and ACTIVE_STATE.reusable(name, command, overrides):
            status = "REUSED: gate-state HEAD/exe/signature match"
            if name == 'mods':
                row = ACTIVE_STATE.data['stages'][name]
                status += f" receipt={ACTIVE_STATE.path} input={row['signature']} previous={row['seconds']:.1f}s"
            row = ACTIVE_STATE.data['stages'][name]
            print(f"REUSED {name} sig={row['signature']} from {row['artefact_dir']}", flush=True)
            status = post_deploy_data_status(name, command, status)
            failed |= not stage_passed(status)
            ACTIVE_STATE.reused.append(name)
            completed[name] = status
            results.append((name, status, 0.0))
            # Keep original elapsed time and evidence paths in the receipt.
            continue
        reuse_note = None
        if not dry_run and not overrides.get("MC2_GATE_SKIP_REASON") and not (ACTIVE_STATE and ACTIVE_STATE.fresh):
            if name == 'mods' and (entry := gate_reuse.mods_begin(command, overrides, ROOT, head)):
                reuse_note = f"REUSED: gate-reuse mods key={entry['key'][:16]} stored={entry['created']}"
            elif (target := deploy_reuse_target(name, command)) and gate_reuse.install_current(target, ROOT, head):
                reuse_note = "REUSED: gate-reuse deployed payload already matches HEAD"
        if reuse_note:
            print(f"[merge_gate] {name}: {reuse_note}", flush=True)
            reuse_note = post_deploy_data_status(name, command, reuse_note)
            failed |= not stage_passed(reuse_note)
            if ACTIVE_STATE:
                ACTIVE_STATE.reused.append(name)
            completed[name] = reuse_note
            results.append((name, reuse_note, 0.0))
            continue
        reason = overrides.get("MC2_GATE_SKIP_REASON")
        if reason:
            reused = overrides.get("MC2_GATE_REUSE_STAGE")
            status = "SKIP: " + reason
            if reused:
                passed = all(stage_passed(completed.get(source, "")) for source in reused.split(","))
                status = ("REUSED: " if passed or dry_run else "FAIL reuse: source checks failed; ") + reason
                failed |= not (passed or dry_run)
            print(f"[merge_gate] {name}: {status}", flush=True)
            results.append((name, status, 0.0))
            completed[name] = status
            if not dry_run and ACTIVE_STATE:
                if stage_passed(status):
                    ACTIVE_STATE.reused.append(name)
                ACTIVE_STATE.record(name, command, overrides, status, 0.0)
            continue
        if name == 'deploy' and not dry_run and (bad := unchecked_seed_problems(head)):   # the install changed since preflight: this row does deploy
            status = "FAIL: deploy not run: " + "; ".join(bad)
            print(f"[merge_gate] {name}: {status}", flush=True)
            results.append((name, status, 0.0))
            completed[name] = status
            ROW_RESULTS[name] = dict(status=status, seconds=0.0)
            failed = True
            continue
        status, elapsed, scheduler_wait, waited = "SKIPPED", 0.0, 0.0, 0.0
        if dry_run:
            print("PLAN " + " ".join(f"{k}={v}" for k, v in overrides.items()) + " " + subprocess.list2cmdline(command))
            status = "DRY-RUN"
        else:
            started = time.monotonic()
            measured = None
            result = None
            lease_reports = child_lease_reports(overrides)
            crashes = crash_delta.Watch(crash_delta.row_install(command))   # <install>/crashes/ before the row runs
            try:
                if git("rev-parse", "HEAD") != head:
                    raise RuntimeError("HEAD changed during gate; rerun verification and gate")
                if name.startswith('determinism-') and '--out' in command:
                    output_index = command.index('--out') + 1
                    previous = Path(command[output_index])
                    if previous.exists():
                        command = list(command)
                        command[output_index] = tempfile.mkdtemp(prefix=previous.name + '-', dir=previous.parent)
                        print(f'[merge_gate] preserved {previous}; fresh output {command[output_index]}', flush=True)
                print(f"[merge_gate] {name}", flush=True)
                if ACTIVE_STATE and name == 'mods':
                    try:
                        ACTIVE_STATE.started_signatures[name] = ACTIVE_STATE.signature(command, overrides)
                    except (OSError, ValueError, KeyError):
                        ACTIVE_STATE.started_signatures[name] = None
                    if '--stage-root' in command:
                        stage_root = Path(command[command.index('--stage-root') + 1])
                        ACTIVE_STATE.started_reports[name] = set(stage_root.glob('*/battery.json'))
                if overrides.get("MC2_GATE_COVERAGE"):
                    print("[merge_gate] " + overrides["MC2_GATE_COVERAGE"], flush=True)
                log_lease_holders()
                remote = name in BOX_SMOKE_ROWS and box_available(ROOT, os.environ, runner)
                reused_capture = None
                if name == "capture-before":
                    import capture_reuse
                    reused_capture = capture_reuse.restore(command, ROOT, env=capture_env(name, overrides, device))
                if reused_capture:
                    print(f"[merge_gate] {name}: REUSED: {reused_capture}", flush=True)
                    from types import SimpleNamespace
                    result = SimpleNamespace(returncode=0, stdout=reused_capture)
                elif name == "contracts" and Path(ROOT, "tools/box_run.py").is_file():
                    result = run_contracts(command, ROOT, dict(os.environ, **overrides, **gate_env(name, device)), runner)
                elif name in ("mission-load", "mission-load-all"):
                    if name == "mission-load" and overrides.get("MC2_GATE_BASE") and Path(ROOT, "tools/box_run.py").is_file():
                        import contracts_cache as cc
                        if cc.clean_tip(str(ROOT)) == head:
                            result = box_mission_load(command, ROOT, dict(os.environ, **overrides), runner)
                    if result is None:
                        with game_batch(timeout_s=600) as batch_env:
                            result = runner(command, cwd=ROOT, env=dict(os.environ, **overrides, **batch_env, **gate_env(name, device)))
                elif remote:
                    result = runner(box_command(ROOT, "--", box_smoke_row(command, overrides)), cwd=ROOT, env=os.environ)
                elif name in BOX_SMOKE_ROWS or name.startswith(EXCLUSIVE_PREFIXES):
                    require_gate_gpu()
                    if name in BOX_SMOKE_ROWS:
                        with game_row(name, command):
                            result = runner(command, cwd=ROOT, env=dict(os.environ, **overrides, **gate_env(name, device)))
                    else:
                        lease_started = time.monotonic()
                        from smoke_lib import host_lease
                        held_started = None
                        try:
                            with game_batch() as batch_env, host_lease.gate_capture_lease(head, name):
                                waited = time.monotonic() - lease_started
                                held_started = time.monotonic()
                                result = runner(command, cwd=ROOT, env=dict(os.environ, **overrides, **batch_env, **gate_env(name, device)))
                        finally:
                            if held_started is None:
                                waited = time.monotonic() - lease_started
                        held = time.monotonic() - held_started
                        EXCLUSIVE_SECONDS.append(held)
                        print(f"[merge_gate] exclusive hold {name}: waited {waited:.0f}s, held {held:.0f}s", flush=True)
                else:
                    if gate_env(name, device):
                        require_gate_gpu()
                    # A game-launching row waits here (not in the host lease queue) while the gate's own exclusive batch is held.
                    # Timed rows (playpath: SLOW_LOAD 2000 ms) also reserve the host and freeze lane builds, so they measure on a quiet PC.
                    with timed_row.timed_row(name), game_row(name, command):
                        result = runner(command, cwd=ROOT, env=dict(os.environ, **overrides, **gate_env(name, device)))
                if name in ("capture-before", "capture-after") and result.returncode == 0 and not reused_capture:
                    import capture_reuse
                    capture_reuse.store(command, ROOT, env=capture_env(name, overrides, device))
                if result.returncode == 0 and name in ('deploy', 'publish-v0.4') and 'scripts/deploy_payload.py' in command:
                    from deploy_payload import verify_published_identity
                    target = (Path(command[command.index('--allow-new-target') - 1])
                              if '--allow-new-target' in command else Path('A:/Games/mc2-opengl/mc2-win64-v0.4'))
                    verify_published_identity(target, ROOT, head, **({'require_pak': True} if name == 'publish-v0.4' else {}))
                measured = getattr(result, "gate_elapsed", None)
                scheduler_wait = getattr(result, 'gate_scheduler_wait', 0.0)
                status = (smoke_report_status(getattr(result, "stdout", "")) or perf_warn_status(getattr(result, "stdout", ""))) if result.returncode == 0 else (
                    infra_status(result.returncode, getattr(result, "stdout", "")) or f"FAIL ({result.returncode})")
                if name == "contracts":
                    status = host_infra_status(getattr(result, "stdout", ""), status)
                    status = zero_rows_status(getattr(result, "stdout", ""), status, nightly="--nightly" in command)
                mismatch = None
                if name == "compare-captures" and "--compare-only" in command:
                    cmp_i = command.index("--compare-only")
                    mismatch = capture_pipeline_mismatch(command[cmp_i + 1], command[cmp_i + 2])
                    if mismatch:
                        status = ("INFRA: " if mismatch[0] else "FAIL: ") + mismatch[1].replace("|", "/")
                        print(f"[merge_gate] {name}: {status}", flush=True)
                if mismatch and mismatch[0]:
                    pass  # proven environment mismatch: not a pixel result
                elif result.returncode == 0 and name.startswith("compare-captures"):
                    moved = mad_flags(getattr(result, "stdout", ""), DECLARED_VIEWS, COMPARE_BOOKMARKS if name == "compare-captures" else ())
                    for line in (getattr(result, "stdout", "") or "").splitlines():
                        if line.startswith("[pixel_hist] "):  # reported next to MAD; not a pass/fail input yet
                            print(f"[merge_gate] {name} {line}")
                    if moved:
                        status = "FAIL: MAD > %s or missing/mismatched capture on undeclared view(s) %s" % (MAD_LIMIT, ", ".join(moved))
                    elif mismatch:
                        print(f"[merge_gate] {name}: MAD within bounds, but the pipeline change above is unexplained: stays FAIL")
                if result.returncode == 0 and name.startswith(EXCLUSIVE_PREFIXES) and "--out" in command:
                    veg = (capture_vegetation_problem(command[command.index("--out") + 1])
                           if os.environ.get("MC2_VEGETATION_CARDS", "").strip().lower() in ("1", "true", "yes", "on") else None)
                    if veg:
                        status = "FAIL: " + veg.replace("|", "/")
                        print(f"[merge_gate] {name}: {status}", flush=True)
            except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as exc:
                print(f"[merge_gate] {name}: {exc}", file=sys.stderr)
                # The child could not be run or reaped (OS/subprocess error): the host failed, not the product.
                kind = "INFRA: " if isinstance(exc, (OSError, subprocess.SubprocessError)) else "FAIL: "
                status = kind + str(exc).replace("|", "/").replace("\n", " ")
            elapsed = time.monotonic() - started if measured is None else measured
            child_wait = 0.0
            for report, stamp in child_lease_reports(overrides).items():
                if lease_reports.get(report) == stamp:
                    continue
                try:
                    child_wait += max(0.0, float((json.loads(report.read_text(encoding="utf-8")).get("host_wait") or {}).get("lease_wait_s", 0)))
                except (OSError, ValueError, TypeError):
                    continue
            TIMINGS["host_lease_wait"] = TIMINGS.get("host_lease_wait", 0.0) + child_wait
            waited += child_wait
            if name == "playpath" and not stage_passed(status):
                verdict = re.search(r"^\[PLAYER_PATH\] FAIL (PRODUCT|HARNESS) evidence=", getattr(result, "stdout", "") or "", re.M)
                if verdict:
                    status = f"FAIL {verdict.group(1)}"
            if name in MOD_BATTERY_STAGES and (per_mod := mod_battery_results(getattr(result, "stdout", "") or "")):
                mod_summary[name] = per_mod
                print(f"[merge_gate] {name} per-mod: " + ", ".join(f"{m}={w}" for m, w in per_mod.items()), flush=True)
            if advisory and getattr(result, "returncode", None) == 3 and status.startswith("FAIL"):
                status = "INFRA (3): every red mod timed out loading (mod_smoke rc 3)"   # host/load time, not a mod regression
            if advisory and not stage_passed(status):
                status = f"ADVISORY {status} (non-blocking; needs a dedicated fix lane)".replace("|", "/")
            if name == 'mods':
                gate_reuse.mods_end(status == "PASS")
            status = advisory_status(name, status, int(overrides.get("MC2_GATE_TIER", "1")))
            if status.startswith(ADVISORY_PREFIX):
                print(f"[merge_gate] ADVISORY {name} (non-blocking by owner ruling 2026-11-08): {status[len(ADVISORY_PREFIX):]}", flush=True)
            status = post_deploy_data_status(name, command, status)
            # A real crash bundle is a red whatever the row said (owner rule: a lost device is a real red), so it is read after every advisory
            # path above and is not swallowed by them. The sentinel record of a harness-killed game is not a bundle (crash_delta.real).
            status, new_crashes = load_timing_status(name, status, getattr(result, "stdout", "") or "", crashes.new_real())
            if new_crashes:
                status = CRASH_STATUS + ", ".join(f"{d} ({r})" for d, r in new_crashes)
                CRASHES.extend(dict(row=name, dir=d, reason=r) for d, r in new_crashes)
                print(f"[merge_gate] {name}: {status}", flush=True)
            failed |= (not stage_passed(status) and not advisory) or bool(new_crashes)
            if name == 'deploy' and status == "PASS" and '--allow-new-target' in command:
                cache_started = time.monotonic()
                gate_reuse.save_deployed(command[command.index('--allow-new-target') - 1], ROOT, head)
                TIMINGS["cache"] = TIMINGS.get("cache", 0.0) + time.monotonic() - cache_started
        results.append((name, status, elapsed))
        ROW_RESULTS[name] = dict(status=status, seconds=round(elapsed, 1), wait=round(scheduler_wait + waited, 1),
                                 host_lease_wait=round(waited, 1),
                                 device=(gate_env(name, device) or {}).get("MC2_VK_DEVICE"))
        if name == "playpath":
            if status.startswith(CRASH_STATUS) or status == "FAIL PRODUCT":
                ROW_RESULTS[name]["failure_class"] = "PRODUCT"
            elif status == "FAIL HARNESS":
                ROW_RESULTS[name]["failure_class"] = "HARNESS"
        if not dry_run and not stage_passed(status):
            ROW_RESULTS[name]["error"] = first_row_error(getattr(result, "stdout", "") or "")
        if name in mod_summary:
            ROW_RESULTS[name]["mods"] = mod_summary[name]
        completed[name] = status
        if not dry_run and ACTIVE_STATE:
            ACTIVE_STATE.record(name, command, overrides, status, elapsed, scheduler_wait)
    print(f"Merge gate HEAD {head} (deploy tree: build64-ninja)")
    print("| Step | Result | Seconds |\n|---|---|---:|")
    for name, status, elapsed in results:
        print(f"| {name} | {status} | {elapsed:.1f} |")
        ROW_RESULTS.setdefault(name, dict(status=status, seconds=round(elapsed, 1), wait=0.0, device=None))
    for name, status, _ in results:
        # A crash bundle reds a non-blocking row too: only the row's own FAIL stays advisory.
        if not stage_passed(status) and not status.startswith(("DRY-RUN", "SKIP", "ADVISORY ", ADVISORY_PREFIX)):
            FAILED_STAGES.append((name, status))
    for name, _, overrides in steps:
        if overrides.get("MC2_GATE_COVERAGE"):
            print(f"Coverage plan {name}: {overrides['MC2_GATE_COVERAGE']}")
    return int(failed)


def select_stages(steps, stages=None, skip=None):
    available = {step[0]: step for step in steps}
    requested = [name for group in stages or [] for name in group.split(',')]
    omitted = {name for group in skip or [] for name in group.split(',')}
    unknown = (set(requested) | omitted) - available.keys()
    if unknown:
        raise ValueError("unknown stages: " + ", ".join(sorted(unknown)) + "; available: " + ", ".join(available))
    if len(requested) != len(set(requested)):
        raise ValueError("duplicate stages")
    overlap = set(requested) & omitted
    if overlap:
        raise ValueError("stages both selected and skipped: " + ", ".join(sorted(overlap)))
    selected = [available[name] for name in requested or available if name not in omitted]
    if not selected or stages == []:
        raise ValueError("no stages selected; gate requires at least one stage")
    return selected


class Tee:
    def __init__(self, console, log):
        self.console, self.log = console, log

    def write(self, text):
        self.console.write(text)
        self.log.write(text)
        self.flush()
        return len(text)

    def flush(self):
        self.console.flush()
        self.log.flush()


def build_parser():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--base", help="pre-window ancestor commit (required unless a verified window records it)")
    ap.add_argument("--preflight", action="store_true", help="offline input checks only; no leases, copies or launches")
    ap.add_argument("--window", help="merge-window name (e.g. 1118a or rel-012-b)")
    ap.add_argument("--full", action="store_true", help="all domains; orchestrator runs at least daily")
    ap.add_argument("--nightly", action="store_true", help="implies --full; adds determinism (all maps), saveload (all maps) and player-path to the per-merge set")
    ap.add_argument("--weekly", action="store_true", help="implies --nightly; adds mods and video-decode")
    ap.add_argument("--resume", action="store_true", help="reuse successful stages with matching HEAD and executable SHA (the default; kept so old command lines work)")
    ap.add_argument("--fresh", action="store_true", help="disable stage reuse: rerun every stage (a stage that FAILED is never reused either way)")
    ap.add_argument("--clean-output", action="store_true", help="with --preflight --resume, remove only failed determinism output; preserve receipts and passing evidence")
    ap.add_argument("--farm-determinism", action=argparse.BooleanOptionalAction, default=False, help="offer determinism to the farm (default OFF; --no-farm-determinism keeps it local); an unreachable farm or a job no live worker claims within the probe window runs on this PC, and each row logs its host")
    ap.add_argument("--publish", action="store_true", help="after viewing the montage: deploy the verified build to v0.4 (needs a complete green gate for HEAD)")
    candidate = ap.add_mutually_exclusive_group()
    candidate.add_argument("--keep-candidate", action="store_true", help="leave the deployed candidate (with MechCommanderOmnitech + mco-compat mods) at D:/mc2-installs/merge-gate-candidate for campaign walks; --publish or --drop-candidate removes it")  # drive-path: ok PC path in user-facing help
    ap.add_argument("--drop-candidate", action="store_true", help="remove the kept candidate install and exit")
    ap.add_argument("--declared-view", action="append", default=[], help="NAME[=maxMAD]: bookmark whose pixels are expected to change; flagged only above maxMAD (default 0.5) and still needs a numeric row")
    candidate.add_argument("--install", type=Path, help="explicit lane-owned D:/mc2-installs target for a real rehearsal (retained in place)")  # drive-path: ok PC path in user-facing help
    ap.add_argument("--dry-run", action="store_true", help="print commands only; no builds, deploys, or game launches")
    ap.add_argument("--capture-before-runs", type=int, default=1,
                    help="pre-deploy capture sweeps; extra runs are compared with the first to measure noise")
    ap.add_argument("--expect-head", help="ref that HEAD must resolve to, e.g. the reviewed merge SHA")
    ap.add_argument("--stages", nargs="+", help="base-stage groups in execution order; both art modes run together (space or comma separated)")
    ap.add_argument("--skip", nargs="+", help="stage names to omit (space or comma separated)")
    ap.add_argument("--keep-going", action="store_true",
                    help="run every later stage after a failure; the final verdict still fails and lists all failed stages")
    ap.add_argument("--log", type=Path, help="gate log path (default: timestamped merge-gate proof directory)")
    ap.add_argument("--proofs-dir", type=Path, help="exact proof directory for this invocation")
    ap.add_argument("--isolated-verdict", action="store_true", help="write the verdict only into the proof dir; leave build64-ninja/gate-verdict.json and last-green-gate.json (the stage window's) untouched (nightly_gate)")
    beside = ap.add_mutually_exclusive_group()
    beside.add_argument("--beside-build", action="store_true", help=f"merge_run's partial gate beside the build (--stages {','.join(BESIDE_STAGES)}): keep its own journal, so the full gate need not wait for it")
    beside.add_argument("--await-beside", type=int, metavar="PID", help="the full gate of the same tree: take the rows of the --beside-build gate with this pid when they have passed; a row it does not pass runs here")
    ap.add_argument("--before-dir", type=Path, help="reuse a previous capture-before directory")
    ap.add_argument("--expect-pre-exe-sha", help="required executable SHA256 for --before-dir evidence")
    try:
        jobs = Path("A:/Games/mc2-ops/JOBS").read_text().strip()
    except OSError:
        jobs = "2"
    ap.add_argument("-j", type=int, default=int(jobs))
    ap.add_argument("--quiet", action="store_true",
                    help="print only verdicts, gate rows, failures/warnings, artifact paths and the DEPLOY_FINGERPRINT lines; "
                         "the full output goes to a log (path on the last line)")
    return ap


def run_box_gate(args, started):
    """Run explicitly selected portable gate rows inside box_run's GPU lease."""
    head = git("rev-parse", "HEAD")
    if args.expect_head and git("rev-parse", args.expect_head + "^{commit}") != head:
        print(f"[merge_gate] FAIL | preflight: unexpected HEAD {head}")
        return 1
    reason = stale_exe(args.install / "mc2", head)
    if reason:
        print(f"[merge_gate] FAIL | preflight: {reason}")
        return 1
    device = os.environ.get("MC2_VK_DEVICE")
    if not device or "nvidia" not in device.lower():
        print("[merge_gate] FAIL | preflight: no box NVIDIA GPU selected")
        return 1
    failures = []
    for name, command, overrides in select_stages(plan(args.j), args.stages, None):
        args_list = shlex.split(box_smoke_row(command, overrides).removeprefix("gpu:"))
        args_list[-1] = str(args.install / "mc2")
        result = run_child(args_list, cwd=ROOT, env=dict(os.environ, MC2_IN_GATE="1"))
        if result.returncode:
            failures.append((name, first_row_error(result.stdout or "") or f"exit {result.returncode}"))
    print(gate_verdict_line("FAIL" if failures else "PASS", failures, time.time() - started), flush=True)
    return int(bool(failures))


def main(argv=None):
    gate_started = time.time()
    FAILED_STAGES.clear()
    ROW_RESULTS.clear()
    TIMINGS.clear()
    CLEANUP_ERRORS.clear()
    CANDIDATE_ERRORS.clear()
    ap = build_parser()
    if "MC2_IN_GATE" in os.environ:
        ap.error("MC2_IN_GATE is set: nested merge gates are forbidden")
    args = ap.parse_args(argv)
    if (args.nightly or args.weekly) and not args.dry_run:   # hard off (12-17 13:03 + 20:56 test-leaked farm nightlies): needs both opt-ins, else REFUSED + ALARM (a dry run starts nothing)
        import nightly_guard
        rc = nightly_guard.check("merge_gate --" + ("weekly" if args.weekly else "nightly"))
        if rc:
            return rc
    explicit_resume = args.resume
    args.resume = not args.fresh  # reuse of matching stages is the default; only --fresh opts out
    if (sys.platform == "linux" and not args.dry_run and args.install and args.stages
            and not (args.skip or args.publish or args.preflight or args.full or args.nightly or args.weekly)
            and set(",".join(args.stages).split(",")) <= set(BOX_SMOKE_ROWS)):
        return run_box_gate(args, gate_started)
    import quiet_output
    if quiet_output.wanted(args) and not args.dry_run:   # the quiet filter keeps a full log on disk; a dry run writes no file
        quiet_output.install_quiet(name="merge_gate")
    args.nightly = args.nightly or args.weekly
    args.full = args.full or args.nightly
    STOP_REQUESTED.clear()
    if not (args.dry_run or args.preflight) and threading.current_thread() is threading.main_thread():
        install_stage_watchdog()
        from smoke_lib import host_lease
        import atexit
        # No window-long quiet marker (p29 cut 1): a capture stage takes the quiet marker for itself, see the EXCLUSIVE_PREFIXES branch below.
        atexit.register(host_lease.close_gate_window)   # backstop; the main() finally below is the normal removal
    if args.j < 1:
        ap.error("-j must be positive")
    if not (args.dry_run or args.preflight):   # owner 12-16: the G: scratch SSD died; never write proofs/installs onto whatever drive holds the letter
        from smoke_lib import drive_guard
        try:
            drive_guard.check(args.proofs_dir or PROOF_ROOT, drive_guard.BULK)
            drive_guard.check(args.install or EROOT + "/mc2-installs", drive_guard.FAST)
        except drive_guard.DriveRefused as ex:
            ap.error(str(ex))
    global DECLARED_VIEWS
    try:
        DECLARED_VIEWS = parse_declared_views(args.declared_view)
    except argparse.ArgumentTypeError as exc:
        ap.error(str(exc))
    if args.dry_run and (args.drop_candidate or args.clean_output):
        ap.error("--dry-run writes and deletes nothing: it cannot be combined with --drop-candidate or --clean-output")
    if args.drop_candidate:
        drop_candidate()
        return 0
    if args.publish:
        head_now = git('rev-parse', 'HEAD')
        if args.expect_head and git('rev-parse', args.expect_head + '^{commit}') != head_now:
            print(f"[merge_gate] publish-v0.4: refused; HEAD {head_now[:12]} is not the expected {args.expect_head} (the deploy reads the live build)")
            return 1
        return publish(head_now, args.dry_run)
    if args.clean_output:
        if not (args.preflight and explicit_resume and args.proofs_dir):
            ap.error('--clean-output requires --preflight --resume --proofs-dir')
        state_path = ROOT / 'build64-ninja/gate-state.json'
        if not state_path.is_file():
            ap.error('--clean-output requires an existing gate journal')
        with GateState(state_path, git('rev-parse', 'HEAD'), ROOT / 'build64-ninja/mc2.exe', args.proofs_dir, [], True, read_only=True) as state:
            clean_failed_outputs(state, args.proofs_dir)
    if args.preflight:
        return preflight(git('rev-parse', 'HEAD'), args.install or Path(EROOT + '/mc2-installs/_lean-seed'),
                         args.window, plan(args.j))
    global BESIDE
    if args.beside_build and not set(",".join(args.stages or ["all"]).split(",")) <= set(BESIDE_STAGES):
        ap.error(f"--beside-build needs --stages out of {','.join(BESIDE_STAGES)}: a gate beside the build must not run a game")
    BESIDE = beside_process(args.await_beside) if args.await_beside is not None else None
    state_path = ROOT / "build64-ninja" / (BESIDE_JOURNAL if args.beside_build else "gate-state.json")
    resumed_proof = None
    if state_path.exists():
        previous = json.loads(state_path.read_text(encoding="utf-8"))
        if should_auto_resume(previous, git('rev-parse', 'HEAD'), args):
            args.resume = True
            print("[merge_gate] same HEAD as the previous run: resuming (stages whose inputs are unchanged are reused, the rest rerun)", flush=True)
        if not args.fresh and (args.resume or previous.get('head') == git('rev-parse', 'HEAD')):
            resumed_proof = Path(previous['artefact_dir'])
    proof = args.proofs_dir or resumed_proof or Path(PROOF_ROOT + "/merge-gate") / time.strftime("%Y%m%d-%H%M%S")
    own_marks = not args.install and not args.isolated_verdict
    if not args.dry_run and own_marks:
        (ROOT / GREEN_MARK).unlink(missing_ok=True)  # cleared at start too, so a crashed run cannot publish an older green
    try:
        if args.before_dir:
            validate_before(args.before_dir, args.expect_pre_exe_sha)
        elif args.expect_pre_exe_sha:
            raise ValueError("--expect-pre-exe-sha requires --before-dir")
        planned = (plan(args.j, proof, args.capture_before_runs, args.before_dir) if args.before_dir
                   else plan(args.j, proof, args.capture_before_runs))
        scheduled = planned   # before tier filtering: promoted_stages() restores rows from here
        asked = [n for g in args.stages or [] for n in g.split(',')]
        if not asked:
            tier = 2 if args.weekly else 1 if args.nightly else 0
            planned = [s for s in planned if tier_includes(s[0], tier)]
            planned = [(n, c + ["--nightly", "--no-cache"] if n == "contracts" and tier else c, e) for n, c, e in planned]
            if tier == 0 and DECLARED_VIEWS:
                visuals = merge_visuals(scheduled, args.before_dir)
                planned += visuals
        steps = select_stages(planned, args.stages, args.skip)
        omitted = [step for step in planned if step[0] not in {s[0] for s in steps}]
    except ValueError as exc:
        ap.error(str(exc))
    head = git("rev-parse", "HEAD")
    if args.isolated_verdict and not args.install and not args.dry_run:
        # Revoke first, then execute (p31): a crash before the final verdict must not leave an older green publishable.
        record_isolated_verdict(head, "RUNNING")
    match = re.search(r'merge-?(\d+)(?:\D|$)', str(proof))
    window_name = args.window or (match[1] if match else None)
    leading_digits = re.match(r"\d+", window_name or "")
    window_number = int(leading_digits[0]) if leading_digits else None
    window = {}
    try:
        window = json.loads((ROOT / "build64-ninja/merge-window.json").read_text())
        if window.get("head") != head or window.get("verify") != "OK":
            window = {}
    except (OSError, ValueError):
        pass
    base = args.base or window.get("base")
    if not base:
        # No --base and no verified window: default to the current nifty tip (the lane base), resolved at start. The laptop
        # gate runs merge_gate without --base; refusing it made a whole window's run fail on a missing argument (W139).
        try:
            base = git("rev-parse", "claude/nifty-mendeleev")
        except subprocess.CalledProcessError:
            base = None
        if not base:
            ap.error("change-based promotion requires a valid comparison base: pass --base or verify the merge window "
                     "(claude/nifty-mendeleev could not be resolved)")
        print(f"[merge_gate] no --base given: defaulting to the claude/nifty-mendeleev tip {base}", flush=True)
    if base:
        try:
            git("merge-base", "--is-ancestor", base, head)
        except subprocess.CalledProcessError:
            ap.error(f"invalid comparison base {base}: must be an ancestor of {head}")
        paths = [p for p in git("diff", "--name-only", "-z", base, head).split("\0") if p]
        if not paths and not args.full:
            ap.error(f"comparison base {base} equals HEAD {head} (empty diff): a change-based run would go green with nothing run "
                     "(the default base is the nifty tip, which is HEAD on nifty itself). Pass --base <older ref> or --full.")
        steps, promoted = promote_for_diff(steps, scheduled, planned, paths, asked, args.weekly)
        steps = affected_plan(steps, paths, args.full)
        # A promoted row the diff classification would skip anyway (e.g. a doc naming a map) is not added as a SKIP.
        steps = [s for s in steps if not (s[0] in promoted and s[2].get("MC2_GATE_SKIP_REASON"))]
        steps = [(n, c, dict(e, MC2_GATE_BASE=base)) for n, c, e in steps]
        steps = [(n, c, dict(e, MC2_GATE_REASON=("diff: " + ", ".join(p for p in paths if n in promoted_stages([p])))
                            if n in promoted else "--declared-view" if n in ("capture-after", "compare-captures") and not args.nightly
                            else "scheduled tier")) for n, c, e in steps]
    if args.nightly or args.weekly:
        steps = [(n, c, {k: v for k, v in e.items() if k != "MC2_GATE_SKIP_REASON"})
                 if n == "editor" and e.get("MC2_GATE_SKIP_REASON") == "diff has no editor build inputs" else (n, c, e)
                 for n, c, e in steps]
        steps = [(n, [a for a in c if a != "--single"] if n.startswith("determinism-") else c,
                  dict(e, MC2_GATE_NIGHTLY="1")) for n, c, e in steps]
    if not (args.nightly or args.weekly):
        steps = [(n, c + ["--warn-hitches"] if n in ("playpath", "player-path") else c, e) for n, c, e in steps]
    if args.before_dir and any(n == "capture-before-classic" for n, _, _ in steps):
        # Reusing pre-fix evidence must not launch that unsafe executable for the classic arm.
        classic_before = args.before_dir.with_name(args.before_dir.name + "-classic")
        try:
            validate_before(classic_before, args.expect_pre_exe_sha)
        except ValueError as exc:
            ap.error(str(exc))
        steps = [(n, c, e) for n, c, e in steps if n != "capture-before-classic"]
        for n, c, _ in steps:
            if n == "compare-captures-classic":
                c[c.index("--compare-only") + 1] = str(classic_before)
    if args.install:
        install = args.install.resolve()
        if install.parent not in install_parents() or install.name.lower() in ("v0.4", "mc2-win64-v0.4", "lane2", "lane3"):
            ap.error("--install must be a dedicated lane directory directly under D:/mc2-installs or beside a lean seed (D:/mc2-seed, A:/mc2-seed)")  # drive-path: ok PC path in user-facing help
        steps = install_plan(steps, install)
    for name, command, env in steps:
        # Rows with no output folder of their own write smoke artefacts here, so --resume has evidence to hash.
        if (name in MOD_BATTERY_STAGES or name.startswith(("determinism-", "saveload-"))
                or (name not in ("contracts", "harnesses", "pytest", "deploy", "publish-v0.4")
                    and not any(o in command for o in ("--out", "--out-root", "--compare-only")))):
            env["MC2_SMOKE_ARTIFACT_ROOT"] = str(proof / "smokes" / name)
    for name, command, _ in steps:
        if name in MOD_BATTERY_STAGES and window_number:
            command += ['--window', str(window_number)]
    if args.nightly:
        steps = nightly_capture_baseline(steps, head)
    steps = settle_capture_reference(steps)   # last: the lookup reads the same final capture-after row execution stores under
    if args.expect_head and git("rev-parse", args.expect_head + "^{commit}") != head:
        ap.error("HEAD does not match --expect-head")
    if not args.dry_run:
        branch = git("branch", "--show-current")
        nightly_tree = args.isolated_verdict and ROOT.resolve() == NIGHTLY_ROOT.resolve()   # nightly_gate's own detached worktree
        if not args.install and not nightly_tree and (ROOT.resolve() != Path("A:/Games/mc2-main").resolve()
                or not (branch == "claude/nifty-mendeleev" or branch.startswith("claude/stage-"))):
            ap.error("real merge gates are orchestrator-only in mc2-main on claude/nifty-mendeleev or a claude/stage-<window> candidate; use --dry-run in lanes")
        if git("status", "--porcelain", "--untracked-files=no", "--", ".", ":(top,exclude)README.md"):
            ap.error("commit tracked changes before running the merge gate")
        if preflight(head, args.install or Path(EROOT + '/mc2-installs/_lean-seed'), window_number, steps,
                     seed=CANDIDATE_SEED, reuse_ok=not args.fresh):
            print(gate_verdict_line("FAIL", [("preflight", "see checks above")], time.time() - gate_started))
            return 1
    else:
        print('PLAN preflight (offline inputs, clean game/viewer HEAD, fresh save policy, known failures)')
    for n, c, e in omitted:
        steps.append((n, c, dict(e, MC2_GATE_SKIP_REASON="operator stage filter; partial gate")))
    # --dry-run writes nothing: no proof folder, no log (a "w" open would truncate a finished run's evidence), no journal, no verdict.
    log_path = Path(os.devnull) if args.dry_run else args.log or proof / "gate.log"
    if not args.dry_run:
        log_path.parent.mkdir(parents=True, exist_ok=True)
    # Acquire before opening the log: a refused duplicate must not truncate it.
    try:
        journal = gate_journal(state_path, head, ROOT / "build64-ninja/mc2.exe", proof, steps, args.resume, args.dry_run, fresh=args.fresh)
        journal.__enter__()
    except (OSError, RuntimeError, ValueError) as exc:
        print(f"[merge_gate] REFUSED: {exc}")
        return 1
    try:
        with log_path.open("a" if args.resume else "w", encoding="utf-8") as log:
            with redirect_stdout(Tee(sys.stdout, log)), redirect_stderr(Tee(sys.stderr, log)):
                print(f"[merge_gate] log: {'none (--dry-run writes no files)' if args.dry_run else log_path}", flush=True)
                started = window.get("started", time.time())
                scheduling = dict(farm_determinism=True) if args.farm_determinism else {}
                execute_gate = execute_window
                if args.install:
                    scheduling["install"] = args.install
                if args.keep_candidate:
                    scheduling["keep_candidate"] = True
                exe = ROOT / "build64-ninja/mc2.exe"
                artifacts = dict(exe=str(exe), exe_sha256=gate_reuse._file_sha(exe) if exe.is_file() else None,
                                 proof=str(proof), log=str(log_path), install=str(args.install or CANDIDATE))
                verdict_paths = [proof / "gate-verdict.json"] + ([] if args.isolated_verdict else [ROOT / VERDICT_FILE])
                if not args.dry_run:
                    archive_prior_verdict(proof)
                exec_started = time.time()
                TIMINGS["preparation"] = exec_started - started
                def durable(rc):
                    TIMINGS["execution"] = time.time() - exec_started
                    TIMINGS["wall"] = time.time() - gate_started
                    TIMINGS["queue_wait"] = sum(r.get("wait", 0.0) for r in ROW_RESULTS.values())
                    v, s = verdict_of(rc, steps)
                    if not args.dry_run:
                        write_verdict(verdict_paths, head=head, branch=git("branch", "--show-current"), verdict=v, steps=steps,
                                      skipped=s, artifacts=artifacts, timings=TIMINGS, cleanup_errors=CLEANUP_ERRORS,
                                      tier=2 if args.weekly else 1 if args.nightly else 0, window=window_name)
                    return v
                if execute_gate is execute_window:
                    scheduling["on_result"] = durable
                result = execute_gate(steps, head, args.dry_run, keep_going=args.keep_going, **scheduling)
                elapsed = time.time() - started
                # Verdict rc: 0 every row green, 1 a red row, 2 partial gate (skipped rows), 3 only infra reds. The clock is information only.
                # INFRA: every red row failed on the host (INFRA status), so no product regression is claimed.
                verdict, skipped = verdict_of(result, steps)
                durable(result)  # same verdict, now with the cleanup timing and any cleanup errors
                if not args.dry_run:
                    gate_budget(2 if args.weekly else 1 if args.nightly else 0, TIMINGS["wall"], TIMINGS.get("host_lease_wait", 0.0), head)
                print(f"[merge_gate] exclusive host hold total={sum(EXCLUSIVE_SECONDS) / 60:.1f} min over {len(EXCLUSIVE_SECONDS)} stages (limit 20 min)")
                reused = ",".join(ACTIVE_STATE.reused) if ACTIVE_STATE else ""
                print(f"[merge_gate] clock: {elapsed / 60:.1f} min {'since lane_merge start' if window else 'gate only'} (info only) REUSED={reused or 'none'}"
                      + (f" SKIPPED={','.join(skipped)}" if skipped else ""))
                for err in CANDIDATE_ERRORS:
                    print(f"[merge_gate] CANDIDATE_ERROR (after verdict={verdict}; the gate result above is unaffected, no candidate kept): {err}")
                for name in NON_BLOCKING_STAGES:
                    row = ROW_RESULTS.get(name)
                    if row and not stage_passed(row["status"]) and not row["status"].startswith(("SKIP", "DRY-RUN", CRASH_STATUS)):
                        print(f"[merge_gate] advisory {name} red (verdict unaffected): {row['status']}")
                if args.isolated_verdict and not args.install and not args.dry_run:
                    record_isolated_verdict(head, verdict)
                if verdict != "PASS" and not args.dry_run and own_marks:
                    (ROOT / GREEN_MARK).unlink(missing_ok=True)  # a red or partial rerun at the same HEAD must not leave an older green
                if verdict == "PASS" and not args.dry_run and own_marks:
                    (ROOT / GREEN_MARK).write_text(json.dumps(dict(head=head, finished=time.time(),
                                                                        candidate=str(CANDIDATE) if args.keep_candidate and not CANDIDATE_ERRORS else None)))
                    print("[merge_gate] gate green and complete: view the day and night montages, then `py -3 scripts/merge_gate.py --publish` (v0.4 is NOT published yet)")
                if not args.dry_run:
                    print(gate_verdict_line(verdict, FAILED_STAGES, TIMINGS["wall"]), flush=True)
                return result if args.dry_run else {"PASS": 0, "FAIL": 1, "PARTIAL": 2, "INFRA": 3}[verdict]
    finally:
        journal.__exit__(None, None, None)
        if not (args.dry_run or args.preflight):
            from smoke_lib import host_lease
            host_lease.close_gate_window()


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""merge_run - the deterministic merge window: no LLM on the normal path (owner 12-16 15:16: merges in 20 min).

The dispatcher starts this in place of the mc2-merge agent (dispatch.do_merge_launch; MC2_MERGE_MODE=agent brings the agent back). One window, one stack:

  prepare (standing install, clean slot) -> claim (merge_queue; look-pending and receipt-pre refusals handed back)
  -> stack: reset the slot to origin/main and cherry-pick each tip's own commits in READY order. A conflict only in test registration/list files
     (CMakeLists.txt, tests/**) where BOTH sides only inserted lines at the same spot is resolved as a union (keep both; the gate judges); any other
     conflict (or a tip with merge commits) is HANDBACK(rebase-conflict: files) with a small REBASE brief in queue/ready for its lane (12-17: the
     TO-AGENT path held the merge slot 45 min per loop and the agent never pushed); the rest go on -> freeze
  -> phase A: build + incremental deploy into the standing install  ||  lint
  -> phase B, concurrently:
       gpu:  merge_gate on the standing install (its deploy stage is REUSED: the install already matches HEAD)
       sim:  ONE pc_run, headless only: determinism mc2_10, determinism mc2_01, saveload mc2_10 one after another on pc_run's ONE install
             clone (~2 min, deleted after; the agent merge's own path). No smoke-lite: it repeated the gate's tier1 (mc2_01 + mc2_10) and held
             the one XTX lease while the gate's game stages waited (merge-1217-001055). Per-row results come from pc_run's `row=` lines. (merge-1216-162930: a second standing install
             needed a full ~7 min deploy_payload of its own and timed out at 10 min.)
       cpu:  unit (TreeLock serialises it against merge_gate's harnesses build)
     every row has its own timeout, so a hang fails that row at its cap (not the window at 45 min)
  -> a failing row is pinned on the tip(s) whose touched files its log names (or the only runtime tip for a runtime-only row); ambiguous -> drop-one
     probes of just the failing rows while the budget lasts; culprits are handed back and the survivors are re-gated ONCE
  -> main_red_alarm push (exact-tree receipt) -> merge_latency finish (DONE + csv) -> receipts post -> guard + accept -> maintools refresh
  -> post_push detached (dispatch trigger, v0.4 deploy from this slot, slot refresh); it holds the slot via state/post-push/<window>.json
  -> one W135 `MERGE_RUN <window> PUSHED` line with per-step minutes.
A tooling/docs-only stack skips build and game rows: lint + scoped contracts + the changed pytest files, then `push --tooling-only`.

Anything the script cannot decide (ambiguous red, a second red, origin/main moved) puts its claimed tips back to READY and writes
state/merge-shrink.json (brief 191; it never starts the LLM merge): the next merge_run window claims only the oldest ceil(n/2) runtime tips of this
stack, so repeated reds bisect down to ONE runtime tip, which is handed back on a red that survives a same-tree rerun. A budget-only red (nothing
judged) resumes the same frozen stack once (passing rows reuse their receipts), then halves. An environment failure or a crash (rc 13) logs
`MERGE_RUN <window> ENV|CRASH` and shrinks nothing. No LLM merge agent ever (owner 12-17 10:11: "Either fast or fail and fix").

  py -3 tools/ops/merge_run.py --window merge-1216-153000 --repo A:/Games/mc2-slot02          # what the dispatcher runs (cwd = the slot)
  py -3 tools/ops/merge_run.py --window merge-dry-1 --repo <slot> --no-push --install F:/mc2-installs/<other>   # measure: no queue change, no push

Exit: 0 pushed / nothing to do / --no-push green, 10 tip(s) handed back and the rest READY, 11 shrank (next window = merge_run on fewer tips), 12 BLOCKED on main red (a failing
pytest id is red on origin/main too: no tip handed back, all READY; state/merge-blocked-main-red.json holds later windows until main moves or a new
tip is READY), 13 environment (dirty slot, lease, crash).
"""
from __future__ import annotations

import argparse
import contextlib
import json
import os
import re
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field
from datetime import datetime
from pathlib import Path

HERE = Path(__file__).resolve().parent
TOOLS_ROOT = HERE.parents[1]            # the tool tree this script runs from (A:/Games/mc2-maintools); the stack lives in --repo (the slot)
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(TOOLS_ROOT / "scripts"))
sys.path.append(str(TOOLS_ROOT / "tools"))   # main_red_alarm.light_paths (push replay); last, so it never shadows tools/ops or scripts
import console_child  # noqa: E402
import slot_lock  # noqa: E402  (12-17 hard slot lock: merges only in merge slots, never over a live lane)
import row_watchdog  # noqa: E402
import merge_install  # noqa: E402
import merge_lease  # noqa: E402
import merge_queue  # noqa: E402
import post_push  # noqa: E402  (hold_slot: the one atomic writer of state/post-push/<window>.json)

OPS = os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops")  # drive-path: ok PC ops dir
PROOFS = os.environ.get("MC2_MERGE_PROOFS", "E:/mc2-live/proofs")  # drive-path: ok PC proof root
def _python() -> str:
    """The console python next to ours (the dispatcher task runs pythonw.exe): children print to their logs."""
    exe = Path(sys.executable)
    if exe.name.lower() == "pythonw.exe" and exe.with_name("python.exe").is_file():
        exe = exe.with_name("python.exe")
    return str(exe)


PY = _python()
MIN_PY = (3, 14)   # deploy_payload -> pack_assets needs 3.14 (ZIP Zstandard); a 3.12 run fails its deploy as rc=3 (dry run merge-dry-1216a, 12-16)
BUDGET_S = 20 * 60       # owner 12-16: a merge is 20 min of wall; past this no new re-gate or probe starts
# Per-row caps (s): a hang fails THAT row here. Measured p90 (reviews/merge-and-lane-speed-1216-opus.md (e)): build 528 (cold), lint 205, unit 250,
# det 241, saveload 217, smoke-lite 437, merge_gate 13 min; smoke-lite also waits for the GPU lease while merge_gate's game stages hold it.
# build = ninja + deploy_payload; merge-1216-175536: ninja 267 s + a deploy whose hash copy (187 s) and repack ran >10 min under load: 15 min cut it
# owner 12-17 12:25: a minute-scale cap is ~1.25x the worst COMPLETED row, rounded up to the minute, never below its old value (W135-queue.txt
# MERGE_RUN rows[]; a row killed at its cap is not a completion): build 1080 s (merge-1217-104148) -> 25 min kept; lint 302 s (merge-1216-175536)
# -> 7 min; unit 192 s, det 145 s, saveload 101 s, smoke-lite 120 s -> old caps kept; gate 1298 s (E:/mc2-live/proofs/merge-1217-065707/gate.log)
# -> 28 min; contracts 20 min (owner 12-17: it never takes that long even under load).
ROW_TIMEOUT = {"build": 25 * 60, "lint": 7 * 60, "contracts": 20 * 60, "pytest": 8 * 60, "unit": 10 * 60, "sim": 25 * 60,
               "determinism:mc2_10": 6 * 60, "determinism:mc2_01": 6 * 60, "saveload:mc2_10": 5 * 60, "smoke-lite": 15 * 60, "gate": 28 * 60}
ROW_TIMEOUT["contracts"] = 20 * 60   # owner 12-17 12:23 "contracts only gets a 20 minute limit. it should never take that long even under load"
DEFAULT_ROW_TIMEOUT = 900
# Headless only: the gate's mission-load + tier1 (mc2_01 + mc2_10, validation on) are the window's GPU rows on the PC's one XTX; smoke-lite
# repeated tier1 and held the lease 120 s in front of them (merge-1217-001055). The review's S4a: "drop smoke-lite from the merge set".
# merge_gate stages run as ONE partial gate beside the build (row "contracts"; harnesses measured 54-115 s); the full gate
# reuses their receipts (same head, same tree's gate-state).
BESIDE_BUILD_STAGES = ("contracts", "harnesses")
SIM_CHAIN = ("determinism:mc2_10", "determinism:mc2_01", "saveload:mc2_10")
RUNTIME_ONLY = ("build", "unit", *SIM_CHAIN)   # rows a tooling-only tip cannot break
FALLBACK_FILE = "merge-use-agent.json"   # retired (brief 191): merge_run never writes it; dispatch moves a leftover aside and ignores it
# A failing pytest node id that is red on origin/main too is no tip's fault (merge-1217-011201/-025038/-035903: main reds in test_merge_speedups,
# test_box_run_robust, test_laptop_host_env each handed back slang-s5 and cost a window). The ids run alone on a standing origin/main worktree (cached
# per main sha in state/main-red/<sha>.json); a red one BLOCKS the window: every tip READY, state/BLOCKED_FILE holds the next windows until main moves.
BASE_TREE = os.environ.get("MC2_MERGE_BASE_TREE", "F:/mc2-tmp/merge-base-tree")  # drive-path: ok fast scratch, one standing worktree
BLOCKED_FILE = "merge-blocked-main-red.json"
RC_MAIN_RED = 12
MAX_BASE_IDS = 40       # every failing id of a red board (130726 had 6; a red main after a bad tooling push can have dozens), cached per main sha
BLOCKED_LOG_EVERY_S = 30 * 60
TOOLING_PREFIXES = merge_queue.TOOLING_PREFIXES
HB_EVERY_S = 60


# ---------------------------------------------------------------------------------------------------------------------- process layer (faked in tests)
class Job:
    """One child process, its own log, its own timeout. wait() -> (rc, timed_out); a timeout kills the child's whole tree (our own pid only)."""

    def __init__(self, argv, cwd, env, log: Path, timeout: float, row: str = ""):
        self.timeout, self.t0, self.row = timeout, time.monotonic(), row or log.stem
        log.parent.mkdir(parents=True, exist_ok=True)
        self._lf = log.open("wb")
        env = dict(env or os.environ, PYTHONUNBUFFERED="1")   # a Python row's output reaches its log (and the silence watchdog) as it prints
        self.proc = console_child.run_console(subprocess.Popen, argv, cwd=cwd, env=env, stdin=subprocess.DEVNULL, stdout=self._lf, stderr=subprocess.STDOUT)

    def wait(self) -> tuple[int, bool]:
        """A row silent for row_watchdog's limit (no output, no CPU) dies as HANG (rc 125, report in its log, gate_hang alarm)."""
        inner = row_watchdog.silent_limit()   # +90 s: merge_gate/pc_run watch their own children and name the stuck one first
        rc, how = row_watchdog.watch(self.proc, self._lf, self.row, max(1.0, self.timeout - (time.monotonic() - self.t0)),
                                     limit=inner + 90 if inner > 0 else 0, where="merge_run")
        if how == "timeout":
            self._lf.write(f"\n[merge_run] TIMEOUT after {self.timeout:.0f}s: killed its process tree\n".encode())
        self._lf.close()
        return rc, how == "timeout"


def sh(argv, cwd=None, timeout=300) -> tuple[int, str]:
    if argv and argv[0] == "git":   # a test never moves a live slot or the live tools tree (post() refreshes TOOLS_ROOT = the tree it runs from)
        root = argv[argv.index("-C") + 1] if "-C" in argv[:-1] else (cwd or os.getcwd())
        slot_lock.refuse_live_from_test(root, [a for a in argv[1:] if a != root and a != "-C"], "merge_run git")
    try:
        r = console_child.run_console(subprocess.run, argv, cwd=cwd, capture_output=True, text=True, timeout=timeout, stdin=subprocess.DEVNULL)
    except subprocess.TimeoutExpired:
        return 124, "timeout"
    except OSError as ex:
        return 127, str(ex)
    return r.returncode, ((r.stdout or "") + (r.stderr or "")).strip()


def start_detached(argv, cwd) -> int:
    p = console_child.run_console(subprocess.Popen, argv, cwd=cwd, env=console_child.scratch_env(), stdin=subprocess.DEVNULL,  # background-launch: allow python post-push driver, never the game
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return p.pid


# ---------------------------------------------------------------------------------------------------------------------- data
@dataclass
class Tip:
    item: str
    branch: str
    sha: str
    files: set = field(default_factory=set)
    commits: list = field(default_factory=list)
    merges: bool = False

    @property
    def spec(self) -> str:
        return f"{self.item}:{self.sha}"

    @property
    def runtime(self) -> bool:
        return any(not (f.startswith(TOOLING_PREFIXES) or f.endswith(".md")) for f in self.files) if self.files else True


@dataclass
class Row:
    name: str
    rc: int
    secs: float
    log: str = ""
    timed_out: bool = False

    @property
    def ok(self) -> bool:
        return self.rc == 0


@dataclass
class Cfg:
    window: str
    repo: str
    install: str
    ops: str = OPS
    proofs: str = PROOFS
    no_push: bool = False
    max_runtime: int = merge_queue.MAX_RUNTIME_DEFAULT
    budget_s: float = BUDGET_S
    maintools: str = str(TOOLS_ROOT)
    base_tree: str = BASE_TREE
    sh: object = sh
    launch: object = Job
    detach: object = start_detached
    now: object = time.monotonic


class Fallback(Exception):
    """The script cannot decide: claimed tips back to READY and (rc 11) a shrink record for the next merge_run window; rc 13 = the environment
    (logged, nothing shrunk). `resume`: nothing was judged (budget-only), so the next window may resume this exact stack once."""

    def __init__(self, reason: str, rc: int = 11, resume: bool = False):
        super().__init__(reason)
        self.reason, self.rc, self.resume = reason, rc, resume


# ---------------------------------------------------------------------------------------------------------------------- pure helpers
UNION_PATH = re.compile(r"(^|/)CMakeLists\.txt$|^tests/")   # test registration / list files: both sides appending is the common conflict


def insert_only(diff3: str) -> bool:
    """`git merge-file -p --diff3` output: True when every conflict block has an EMPTY base section (both sides only inserted at the same spot),
    i.e. a union keeps both sides' intent. A block that edits or deletes base lines is a real conflict."""
    state, base_text = "", []
    for ln in diff3.splitlines():
        if ln.startswith("<<<<<<< "):
            state, base_text = "ours", []
        elif ln.startswith("||||||| ") and state == "ours":
            state = "base"
        elif ln.startswith("=======") and state == "base":
            if any(x.strip() for x in base_text):
                return False
            state = "theirs"
        elif ln.startswith(">>>>>>> ") and state == "theirs":
            state = ""
        elif state == "base":
            base_text.append(ln)
    return state == ""


def rebase_brief(tip_item: str, branch: str, sha: str, base: str, window: str, why: str, files: list) -> tuple[str, str]:
    """-> (file name, text) of the REBASE brief merge_run writes to queue/ready for a handed-back conflicting tip: small, Sonnet, urgent class
    (never held by the ready-to-merge cap), the tip's own branch (an existing branch is checked out at its own tip)."""
    name = f"00-rebase-{tip_item}-{sha[:9]}.md"
    fl = ", ".join(files) or "(see the merge log)"
    text = (f"status: READY\nbranch: {branch}\nclass: urgent\nmodel: sonnet\n\n"
            f"# REBASE {tip_item} onto origin/main (merge_run {window}: {why[:160]})\n"
            f"Your READY tip {sha} could not be stacked on origin/main {base[:12]}: {why[:200]}. Files: {fl}.\n"
            f"The merge handed it back (merge-queue.txt HANDBACK(rebase-conflict...)). 30 min max; no new work.\n"
            f"Do: `git fetch origin`; rebase {branch} onto origin/main (a linear rebase: no merge commits). Keep BOTH sides' intent: main's changes stay, "
            f"your change is re-applied on top (appended tests/registrations: keep both). Rebuild what the files need.\n"
            f"Proof: rerun this lane's proof rows at the new tip (the original brief, queue/done/{tip_item}*.md; at least "
            f"`py -3 tools/pc_run.py -- lint contracts unit`).\n"
            f"Then hand back: `py -3 tools/ops/merge_queue.py ready --wt . --summary \"rebased onto origin/main; <proof>\" {tip_item}` and "
            f"`py -3 tools/ops/dispatch.py finish {name[:-3]}`.\n"
            f"Kill: not green in 30 min -> stop, leave the branch as it was, report the open conflict.\n"
            f"Look: NONE. REPORT under 60 words with [sha, log, MEASURED].\n")
    return name, text


def look_flag(brief: str) -> str:
    """A brief header `look: <x>` other than none/no/blank: an owner look decision is pending, never merged by the script."""
    for ln in brief.splitlines():
        if not ln.strip():
            break
        m = re.match(r"^look:\s*(.*)$", ln, re.I)
        if m:
            v = m[1].strip().lower()
            return "" if v in ("", "none", "no", "n/a", "-") else v
    return ""


def attribute(row: str, log: str, tips: list[Tip], files_only: bool = False) -> list[Tip]:
    """Tips a failing row's log names. Score = touched files whose path (or basename of 6+ chars) the log contains. A unique top score names one tip,
    a tie the tied tips; no hit: the only runtime tip for a runtime-only row; else [] (ambiguous)."""
    if len(tips) == 1 and not files_only:
        return list(tips)
    # check-contracts' `ROW INPUTS (...)` line lists the touched files that SELECTED a row: the stack's own files by construction, never a cause
    # (merge-1217-011201: a board-load flake in scripts_tests pinned two innocent tips through it).
    low = "\n".join(ln for ln in log.splitlines() if "ROW INPUTS" not in ln).replace("\\", "/").lower()
    scores = []
    for t in tips:
        hit = 0
        for f in t.files:
            f = f.lower()
            base = f.rsplit("/", 1)[-1]
            if f in low or (len(base) >= 6 and base in low):
                hit += 1
        scores.append(hit)
    top = max(scores, default=0)
    if top > 0:
        return [t for t, s in zip(tips, scores) if s == top]
    if not files_only and (row in RUNTIME_ONLY or row == "gate"):
        rt = [t for t in tips if t.runtime]
        if len(rt) == 1:
            return rt
    return []


GIT_TOOL_DIRS = ("C:/Program Files/Git/usr/bin", "C:/Program Files/Git/bin")  # drive-path: ok Git for Windows coreutils
INFRA_SIGNS = re.compile(r"command not found|is not recognized as an internal or external command|No module named |gate-state held by a live PID"
                         r"|\S+ is being built by another process \([^)]*\)"   # ninja_build tree lock not free within MERGE_LOCK_WAIT_S
                         r"|host gate GPU could not be verified")   # merge_gate: the host's adapter list was unreadable (141235 shrank a green stack on it)
MERGE_LOCK_WAIT_S = 60   # 12-17 merge-1217-113612: ninja waited 905 s on a live lane's tree lock and the window died at its budget; a merge waits
                         # at most this long for a tree lock (MC2_BUILD_LOCK_WAIT for every row child), then the row fails with the holder named (exit 13)
SLOT_GIT_MUTATIONS = {"reset", "checkout", "switch", "clean", "cherry-pick", "merge", "rebase", "stash", "worktree", "restore", "am", "apply"}


def with_git_tools(env: dict, dirs=GIT_TOOL_DIRS) -> dict:
    """The dispatcher task (pyw, SYSTEM-launched as Joe) has no Git usr/bin on PATH: merge_gate's `bash scripts/check-contracts.sh` then
    failed rc=127 on `dirname`/`cut` (merge-1216-162930, 16:44). Append the Git tool dirs that exist and are missing."""
    key = next((k for k in env if k.upper() == "PATH"), "PATH")
    parts = [x for x in env.get(key, "").split(os.pathsep) if x]
    low = {os.path.normcase(os.path.normpath(x)) for x in parts}
    for d in dirs:
        if os.path.isdir(d) and os.path.normcase(os.path.normpath(d)) not in low:
            parts.append(os.path.normpath(d))
    env[key] = os.pathsep.join(parts)
    return env


def infra_sign(log: str) -> str:
    """A red row whose log shows the environment, not the code, failed (missing command/module, a held gate lock): no tip is at fault."""
    try:
        m = INFRA_SIGNS.search(Path(log).read_text(encoding="utf-8", errors="replace")[-400000:])
    except OSError:
        return ""
    return m[0] if m else ""


REUSED_ROW = re.compile(r"^\[pc_run\] row=(\S+) reused PASS receipt", re.M)
PC_RUN_DETAIL = re.compile(r"\[pc_run\] row=\S+ (?:rc=-?\d+ secs=[\d.]+|reused PASS receipt .*?) log=(.+)")


def row_text(log: str, cap: int = 200000) -> str:
    """A row's log text for attribution, plus every pc_run detail log its wrapper names (`[pc_run] row=<n> rc=.. log=<path>`): a pc_run row's
    own log is a 10-line wrapper, the failing file:line lines live in the detail log (merge-1217-001055: unit red on test_texture_decode.cpp
    went unattributed, was rerun 4.7 min and the window fell back)."""
    try:
        full = Path(log).read_text(encoding="utf-8", errors="replace") if log else ""
    except OSError:
        return ""
    txt = full[-cap:]
    if len(full) > cap:   # merge-1217-130726: 4 FAIL modules sat 35 KB into a 395 KB contracts log; the tail kept only the summary's first
        #                   (truncated) one, so the main-red probe saw 2 of 6 ids, none red on main, and a red base SHRANK instead of BLOCKED
        head = [ln for ln in full[:-cap].splitlines() if "FAIL" in ln and "::" in ln]
        if head:
            txt = "\n".join(head) + "\n" + txt
    parts = [txt]
    for m in PC_RUN_DETAIL.finditer(txt):
        with contextlib.suppress(OSError):
            d = Path(m[1].strip())
            if d.is_file() and d.resolve() != Path(log).resolve():
                parts.append(failing_cases(d.read_text(encoding="utf-8", errors="replace")[-cap:]))
    return "\n".join(parts)


def failing_cases(text: str) -> str:
    """A unit log names thousands of source paths in passing output; when build_contract_harnesses printed its failing-case list, only those
    lines can pin a tip. No list (or an empty one: a crash, a compile error): the whole text."""
    blocks, on = [], False
    for ln in text.splitlines():
        if ln.startswith("---- failing doctest cases"):
            on = True
        elif on and ln.startswith("[doctest]"):
            on = False
        elif on and ln.strip():
            blocks.append(ln)
    return "\n".join(blocks) if blocks else text


NODE_ID = re.compile(r"((?:[A-Za-z]:)?[\w./\\-]+\.py::[^\s,'\"]+)")


def failing_node_ids(text: str) -> list[str]:
    """pytest node ids a red row's log reports failing: `FAILED <id>` (pytest) and merge_gate's `FAIL: <file> (rc=1) <id>`; a truncated `...` id and
    the `ROW INPUTS` scope line are skipped; an absolute path is cut back to the repo-relative scripts/|tools/|tests/ part."""
    out: list[str] = []
    for ln in text.splitlines():
        if "FAIL" not in ln or "ROW INPUTS" in ln:
            continue
        for m in NODE_ID.finditer(ln):
            i = m[1].replace("\\", "/")
            if i.endswith("..."):
                continue
            if "[" in i and not i.endswith("]"):   # a param id cut at a space (`[Visual Studio 17 2022-]`): run the whole function
                i = i.split("[", 1)[0]
            rel = re.search(r"(?:^|/)((?:scripts|tools|tests)/.*)$", i.split("::")[0])
            if not rel:
                continue
            i = rel[1] + i[len(i.split("::")[0]):]
            if i not in out:
                out.append(i)
    return out


def minutes(s: float) -> str:
    return f"{s / 60:.1f}"


# ---------------------------------------------------------------------------------------------------------------------- the window
class Merge:
    def __init__(self, cfg: Cfg):
        self.c = cfg
        self.t0 = cfg.now()
        self.steps: list[tuple[str, float]] = []
        self.rows: list[Row] = []
        self.tips: list[Tip] = []
        self.base = ""
        self.head = ""
        self.frozen_sha = ""
        self.frozen_specs: list = []
        self.pdir = Path(cfg.proofs) / cfg.window
        self.gate_n = 0
        self.env_retried = False   # one in-place rerun of environment-red rows per window
        self.resumes = 0          # how many budget-only resumes of this same stack preceded this window (shrink record)
        self.shrunk_from = None
        self.frozen_here = False  # this window froze its stack (a resume can reuse that sha)
        self.gated = ""           # the sha the gate judged, when push() replayed it over tooling-only main commits (the deploy reads that tree)
        self.reran: set = set()   # rows already rerun on the same tree this attempt
        self.distrust: set = set()   # pc_run rows that rode a PASS receipt in a red gate pass: later passes in this window run them --fresh
        self.note = "starting"
        self._stop = threading.Event()

    # -- plumbing ------------------------------------------------------------------------------------------------------------------------------------
    def left(self) -> float:
        return self.c.budget_s - (self.c.now() - self.t0)

    def hb(self, note: str | None = None) -> None:
        if note is not None:
            self.note = note
        d = Path(self.c.ops) / "state" / "hb"
        d.mkdir(parents=True, exist_ok=True)
        (d / self.c.window).write_text(json.dumps({"at": datetime.now().astimezone().isoformat(), "note": f"merge_run: {self.note}"}), encoding="utf-8")

    def _ticker(self) -> None:   # the watchdog calls a merge dead after 15 min of heartbeat silence; a merge_gate run alone is ~10 min
        while not self._stop.wait(HB_EVERY_S):
            with contextlib.suppress(OSError):
                self.hb()

    def hb_done(self) -> None:
        with contextlib.suppress(OSError):
            (Path(self.c.ops) / "state" / "hb" / self.c.window).unlink()

    def w135(self, text: str) -> None:
        with (Path(self.c.ops) / "W135-queue.txt").open("ab") as f:
            f.write(f"{time.strftime('%H:%M')} {text}\n".encode("utf-8"))

    def git(self, *a, timeout=300) -> tuple[int, str]:
        if a and a[0] in SLOT_GIT_MUTATIONS:
            self.guard_slot(f"git {a[0]}")
        return self.c.sh(["git", "-C", self.c.repo, *a], timeout=timeout)

    def guard_slot(self, action: str) -> None:
        """12-17 11:36: merge-1217-113612 reset/cherry-picked its stack over live lane 202's worktree in mc2-slot03. Every tree mutation here
        first asks scripts/slot_lock.py: a slot a live lane owns, or a lane (non-merge) slot, is refused (exit 13, alarm slot_override_refused)."""
        try:
            slot_lock.check(self.c.repo, f"claude/{self.c.window}", f"merge_run {action}", ops=self.c.ops)
            slot_lock.designation_check(self.c.repo, f"claude/{self.c.window}", f"merge_run {action}", ops=self.c.ops)
        except slot_lock.SlotLocked as ex:
            raise Fallback(str(ex), 13) from None

    @contextlib.contextmanager
    def step(self, name: str):
        t = self.c.now()
        self.hb(name)
        try:
            yield
        finally:
            self.steps.append((name, self.c.now() - t))

    def env(self) -> dict:
        e = console_child.scratch_env()
        e["MC2_BOX_MERGE"] = "1"   # pc_run: full pool width, merge binding (--repo/--expect-head required)
        e["MC2_BUILD_LOCK_WAIT"] = str(MERGE_LOCK_WAIT_S)   # a held tree lock fails the row in 60 s with its holder named, never a 15-min wait
        return with_git_tools(e)

    def tool(self, *a) -> list:
        """A maintools tool (queue/receipt/alarm/latency): the tool tree, never the stack under test."""
        return [PY, str(Path(self.c.maintools) / a[0]), *a[1:]]

    # -- queue ---------------------------------------------------------------------------------------------------------------------------------------
    def shrink_specs(self, rec: dict) -> list[str]:
        """The specs a shrink record lets this window claim: its oldest next_n runtime specs (record order = READY order) plus every READY
        tooling-only tip (they ride along); a record of tooling-only specs: its first next_n."""
        rt = lambda s: merge_queue.tip_is_runtime(s.split(":", 1)[1], self.c.repo)   # noqa: E731
        runtime = [s for s in rec["specs"] if rt(s)]
        if not runtime:
            return list(rec["specs"][:max(1, int(rec.get("next_n") or 1))])
        keep = runtime[:max(1, int(rec.get("next_n") or 1))]
        tooling = [f"{e.item}:{e.sha}" for e in merge_queue.open_ready(self.c.ops) if not merge_queue.tip_is_runtime(e.sha, self.c.repo)]
        return [s for s in rec["specs"] if s in keep] + [s for s in tooling if s not in keep]

    def claim(self) -> list[Tip]:
        ops, w = self.c.ops, self.c.window
        frozen = merge_queue.resumable_frozen(ops)
        specs = frozen["specs"] if frozen else None
        rec = merge_queue.load_shrink(ops, drop=not self.c.no_push)
        if rec:   # the last window shrank (or resumes) its stack: claim exactly what it says, before any frozen/oldest-N choice
            if not rec.get("resume"):
                frozen = None   # a shrunk stack is a different tree: never the old frozen sha
            specs = self.shrink_specs(rec)
            self.resumes = int(rec.get("resumes") or 0) + (1 if rec.get("resume") else 0)
            self.shrunk_from = rec
            if not self.c.no_push:
                merge_queue.drop_shrink(ops)
            self.w135(f"MERGE_RUN {w} SHRUNK claiming {len(specs)} of {len(rec['specs'])} from {rec.get('window')} "
                      f"({'resume same stack' if rec.get('resume') else 'next_n=' + str(rec.get('next_n'))}: {str(rec.get('reason'))[:80]})")
        if self.c.no_push:   # measuring: read the queue, change nothing
            ready = merge_queue.open_ready(ops)
            if specs:
                ready = [e for e in ready if any(e.item == s.split(":")[0] for s in specs)]
            picked, n = [], 0
            for e in ready:
                if not specs and merge_queue.tip_is_runtime(e.sha, self.c.repo):
                    if n >= self.c.max_runtime:
                        continue
                    n += 1
                picked.append(e)
        else:
            picked = merge_queue.claim(ops, w, specs, None if specs else self.c.max_runtime, is_runtime=lambda e: merge_queue.tip_is_runtime(e.sha, self.c.repo))
        self.frozen_sha = frozen["sha"] if frozen else ""
        rec = merge_queue._load_frozen(ops) if frozen else None   # the WHOLE recorded stack: reuse its sha only when exactly those tips survive
        self.frozen_specs = list(rec.get("specs") or []) if rec else []
        return [Tip(e.item, e.branch, e.sha) for e in picked]

    def handback(self, tip: Tip, why: str) -> None:
        self.tips = [t for t in self.tips if t is not tip]
        if not self.c.no_push:
            merge_queue.handback(self.c.ops, why, [tip.spec])
        self.w135(f"MERGE_RUN {self.c.window} HANDBACK {tip.item} {tip.sha[:9]}: {why}")

    def rebase_handback(self, tip: Tip, why: str, files: list) -> None:
        """A tip the script cannot stack: HANDBACK(rebase-conflict: files) and a REBASE brief in queue/ready for its lane (never the LLM merge)."""
        short = ",".join(files[:3]) + ("..." if len(files) > 3 else "")
        self.handback(tip, f"rebase-conflict: {short or why}")
        if self.c.no_push:
            return
        name, text = rebase_brief(tip.item, tip.branch, tip.sha, self.base, self.c.window, why, files)
        q = Path(self.c.ops) / "queue"
        if any((q / d / name).exists() for d in ("ready", "running", "done")):
            return   # this tip's brief already exists: never twice
        (q / "ready").mkdir(parents=True, exist_ok=True)
        (q / "ready" / name).write_text(text, encoding="utf-8")
        self.w135(f"MERGE_RUN {self.c.window} REBASE-BRIEF {tip.item} {tip.sha[:9]}: queue/ready/{name} ({short or why[:60]})")

    def conflicted(self) -> list:
        rc, out = self.git("diff", "--name-only", "--diff-filter=U")
        return [f.strip().replace("\\", "/") for f in out.splitlines() if f.strip()] if rc == 0 else []

    def union_resolve(self, files: list) -> str:
        """Resolve the conflicted `files` of the cherry-pick in progress as a union when every one is a test registration/list file whose conflict
        blocks are insert-only on both sides. -> "" resolved and staged, else why not (nothing is staged then)."""
        bad = [f for f in files if not UNION_PATH.search(f)]
        if bad:
            return "not a test/registration list file: " + ",".join(bad)
        plans = []
        for f in files:
            rc, out = self.git("checkout-index", "--stage=all", "--temp", "--", f)
            tmp = out.split("\t")[0].split() if rc == 0 else []
            if len(tmp) != 3 or "." in tmp:   # "." = that stage is missing: an add/delete conflict, not two insertions
                for t in tmp:
                    if t != ".":
                        (Path(self.c.repo) / t).unlink(missing_ok=True)
                for _, t3 in plans:
                    for t in t3:
                        (Path(self.c.repo) / t).unlink(missing_ok=True)
                return f"{f}: add/delete conflict"
            plans.append((f, tmp))
        why = ""
        try:
            for f, (base, ours, theirs) in plans:
                _, d3 = self.git("merge-file", "-p", "--diff3", "-L", "ours", "-L", "base", "-L", "theirs", ours, base, theirs)
                if not insert_only(d3):
                    why = f"{f}: both sides edit the same lines"
                    return why
            for f, (base, ours, theirs) in plans:
                rc, _ = self.git("merge-file", "--union", "-L", "ours", "-L", "base", "-L", "theirs", ours, base, theirs)   # in place into `ours`
                if rc < 0:
                    why = f"{f}: merge-file --union failed"
                    return why
                os.replace(Path(self.c.repo) / ours, Path(self.c.repo) / f)
                self.git("add", "--", f)
            return ""
        finally:
            for _, t3 in plans:
                for t in t3:
                    (Path(self.c.repo) / t).unlink(missing_ok=True)

    def pick(self, t: Tip) -> tuple[bool, str, list]:
        """Cherry-pick the tip's commits; insert-only conflicts in test list files are union-resolved (bounded: once per commit).
        -> (ok, why, conflicted files). Not ok: the slot is back at the pre-pick HEAD."""
        before = self.git("rev-parse", "HEAD")[1].strip()
        rc, out = self.git("cherry-pick", "--allow-empty", "--keep-redundant-commits", *t.commits)
        unioned = []
        for _ in range(len(t.commits) + 1):
            if rc == 0:
                if unioned:
                    self.w135(f"MERGE_RUN {self.c.window} UNION {t.item} {t.sha[:9]}: kept both sides of {','.join(sorted(set(unioned)))} (the gate judges)")
                return True, "", []
            files = self.conflicted()
            why = (re.findall(r"CONFLICT[^\n]*", out) or ["cherry-pick failed"])[0][:90]
            no_union = self.union_resolve(files) if files else "no conflicted file listed"
            if no_union:
                self.git("cherry-pick", "--abort")
                self.git("reset", "--hard", before)
                return False, f"rebase conflict: {why} ({no_union[:80]})", files
            unioned += files
            rc, out = self.git("-c", "core.editor=true", "cherry-pick", "--continue")
        self.git("cherry-pick", "--abort")
        self.git("reset", "--hard", before)
        return False, "rebase conflict: cherry-pick did not finish", []

    def requeue_all(self, note: str) -> None:
        if self.c.no_push or not self.tips:
            return
        merge_queue.transition(self.c.ops, ("CLAIMED",), "READY", [t.spec for t in self.tips], suffix=f"(merge_run: {note[:80]})")

    def shrink(self, fb: Fallback) -> None:
        """brief 191: never the LLM merge. The next merge_run window takes the oldest ceil(n/2) runtime tips of this stack (a bisect that ends at
        one tip, which is handed back on its own red); a budget-only fallback resumes this exact frozen stack ONCE (same size; its passing rows
        reuse their receipts), a second one halves. One W135 `SHRINK <n> -> <next_n>` line."""
        rt = [t for t in self.tips if t.runtime]
        n = len(rt) or len(self.tips)
        resume = fb.resume and self.resumes == 0 and self.frozen_here
        next_n = n if resume else max(1, -(-n // 2))
        if n and not self.c.no_push:
            merge_queue.write_shrink(self.c.ops, self.c.window, fb.reason, [t.spec for t in self.tips], next_n, self.head, str(self.pdir), resume,
                                     self.resumes if resume else 0)
            if resume:
                merge_queue.orphan_frozen(self.c.ops, self.c.window, None, len(self.tips))   # resumable_frozen offers it to the next window
        self.w135(self.summary(f"SHRINK {n} -> {next_n} ({fb.reason[:160]})")
                  + ("; next window = merge_run on the same frozen stack" if resume else f"; next window = merge_run on the oldest {next_n}")
                  + (" (dry run: nothing changed)" if self.c.no_push else ""))

    # -- stack ---------------------------------------------------------------------------------------------------------------------------------------
    def fetch_main(self) -> str:
        rc, out = self.git("fetch", "origin", "refs/heads/main:refs/remotes/origin/main", timeout=300)
        if rc != 0:
            raise Fallback(f"git fetch origin main failed: {out[-160:]}", 13)
        return self.git("rev-parse", "origin/main")[1].strip()

    def describe(self, tips: list[Tip]) -> None:
        for t in tips:
            if self.git("cat-file", "-e", t.sha + "^{commit}")[0] != 0:   # slots share the lane repo's objects; a farm/pushed-only tip needs a fetch
                self.git("fetch", "origin", t.branch, timeout=300)
            rc, out = self.git("rev-list", "--reverse", "--no-merges", f"{self.base}..{t.sha}")
            t.commits = out.split() if rc == 0 else []
            t.merges = bool(self.git("rev-list", "--merges", f"{self.base}..{t.sha}")[1].strip())
            rc, out = self.git("diff", "--name-only", f"{self.base}...{t.sha}")
            t.files = {f.strip().replace("\\", "/") for f in out.splitlines() if f.strip()} if rc == 0 else set()

    def build_stack(self, tips: list[Tip], probe: bool = False) -> list[Tip]:
        """Reset the slot to base, cherry-pick each tip's commits in READY order. Not a probe: a tip with no commits is handed back, a conflicting
        tip (not union-resolvable) is handed back to its lane with a REBASE brief. A probe (drop-one experiment) only skips them."""
        rc, out = self.git("reset", "--hard", self.base)
        if rc != 0:
            raise Fallback(f"reset --hard {self.base[:9]} failed: {out[-160:]}", 13)
        kept = []
        for t in list(tips):
            if t.merges:   # cherry-picking the non-merge commits would drop what the merge commits carry (conflict resolutions)
                if not probe:
                    self.rebase_handback(t, "tip contains merge commits: needs a linear rebase", [])
                continue
            if not t.commits:
                if not probe:
                    self.handback(t, "no commits ahead of origin/main (already landed?)")
                continue
            ok, why, files = self.pick(t)
            if not ok:
                if not probe:
                    self.rebase_handback(t, why, files)
                continue
            kept.append(t)
        if not probe:
            self.tips = kept
        self.head = self.git("rev-parse", "HEAD")[1].strip()
        return kept

    # -- rows ----------------------------------------------------------------------------------------------------------------------------------------
    def pc(self, rows, install: str | None = None, no_build: bool = True) -> list:
        a = [PY, "tools/pc_run.py", "--repo", self.c.repo, "--expect-head", self.head, "--install", install or self.c.install]
        fresh = ["--fresh"] if any(r in self.distrust for r in rows) else []
        return a + (["--no-build"] if no_build else []) + fresh + ["--", *rows]

    def run_row(self, name: str, argv: list, ndir: str) -> Row:
        t = self.c.now()
        log = self.pdir / ndir / f"{re.sub(r'[^A-Za-z0-9_.-]', '_', name)}.log"
        self.hb(f"{ndir} row {name} running")
        rc, to = self.c.launch(argv, self.c.repo, self.env(), log, ROW_TIMEOUT.get(name, DEFAULT_ROW_TIMEOUT)).wait()
        r = Row(name, rc, self.c.now() - t, str(log), to)
        self.rows.append(r)
        self.hb(f"{ndir} row {name} {'PASS' if r.ok else 'TIMEOUT' if to else 'HANG' if rc == row_watchdog.RC_HANG else 'FAIL'} {r.secs:.0f}s")
        return r

    def gate_argv(self, gate_dir: Path, tooling_only: bool, stages: tuple = ()) -> list:
        gate_dir.mkdir(parents=True, exist_ok=True)
        a = [PY, "scripts/merge_gate.py", "--install", self.c.install, "--base", self.base, "--expect-head", self.head,
             "--proofs-dir", str(gate_dir), "--log", str(gate_dir / "gate.log")]
        return a + (["--stages", ",".join(stages), "--isolated-verdict"] if stages else [])

    def gate_stack(self, only: set | None = None) -> tuple[dict, str]:
        """Run the rows on HEAD. -> ({row: Row}, merge_gate verdict path or ''). `only` limits to those rows (a probe; build always runs first).
        A red pass distrusts every receipt it rode: merge-1217-153443's g1 reused a build receipt whose exe embedded another commit and went
        red on it; g2 (its same-tree rerun) reused it again, and g4 (stack2) reused the probe's. Every later pass in the window runs those
        rows --fresh."""
        res, verdict = self._gate_stack(only)
        if self.failing(res):
            rode = self.reused_rows(f"g{self.gate_n}")
            if rode - self.distrust:
                self.w135(f"MERGE_RUN {self.c.window} g{self.gate_n} red: the receipts it reused ({','.join(sorted(rode))}) are not reused "
                          "again in this window (--fresh)")
            self.distrust |= rode
        return res, verdict

    def reused_rows(self, ndir: str) -> set:
        """The pc_run rows a gate pass took from PASS receipts (`[pc_run] row=<n> reused PASS receipt` in its row logs)."""
        names: set = set()
        for f in (self.pdir / ndir).glob("*.log"):
            with contextlib.suppress(OSError):
                names |= set(REUSED_ROW.findall(f.read_text(encoding="utf-8", errors="replace")))
        return names

    def _gate_stack(self, only: set | None = None) -> tuple[dict, str]:
        self.gate_n += 1
        ndir = f"g{self.gate_n}"
        want = (lambda n: only is None or n in only)
        res: dict[str, Row] = {}
        gate_dir = self.pdir / ndir / "gate"
        runtime = any(t.runtime for t in self.tips)

        def chain(items):
            for n, argv in items:
                r = self.run_row(n, argv, ndir)
                res[n] = r
                if not r.ok:
                    return   # a red link (e.g. the det deploy) stops its own chain only

        with ThreadPoolExecutor(max_workers=4) as pool:
            if not runtime:   # tooling/docs-only: no build, no game rows
                futs = [pool.submit(chain, [(n, self.pc([n]))]) for n in ("lint", "contracts") if want(n)]
                tests = sorted({f for t in self.tips for f in t.files if re.search(r"(^|/)test_[^/]*\.py$", f)})
                if tests and want("pytest"):
                    futs.append(pool.submit(chain, [("pytest", self.pc(["pytest:" + " ".join(tests)]))]))
                for f in futs:
                    f.result()
                return res, ""
            f_lint = pool.submit(chain, [("lint", self.pc(["lint"]))]) if want("lint") else None
            # merge_gate's contracts stage (~5 min, offline) beside the build: the full gate then reuses its receipt (same head, same tree's
            # gate-state) instead of running it before tier1 (merge-1216-152207: contracts 299 s on the gate's critical path). A red one
            # skips the full gate, which would fail on it anyway. merge_gate exits 2 (PARTIAL) when every selected stage passed.
            # harnesses ride along (offline C++ doctest/contract harness build in build-cc-tests, never the build's tree): the full gate
            # reused contracts but ran harnesses serially before tier1 (merge-1217-101620: 54 s, -104148: 115 s on the critical path).
            f_con = pool.submit(chain, [("contracts", self.gate_argv(self.pdir / ndir / "contracts", False, BESIDE_BUILD_STAGES))]) \
                if want("gate") or want("contracts") else None
            res["build"] = self.run_row("build", self.pc(["build"], no_build=False), ndir)
            if f_con:
                f_con.result()   # it holds the tree's gate-state lock: the full gate starts after it
                if res["contracts"].rc == 2:
                    res["contracts"].rc = 0
            if not res["build"].ok:
                if f_lint:
                    f_lint.result()
                return res, ""
            if Path(self.c.install).resolve() == merge_install.path().resolve():   # playpath's gate mods: staged once, never per merge
                staged = merge_install.ensure_gate_mods(Path(self.c.install))
                if staged:
                    print(f"[merge_run] staged gate mods into the standing install: {', '.join(staged)}", flush=True)
            futs = [f_lint] if f_lint else []
            sim = [n for n in SIM_CHAIN if want(n)]
            if sim:
                futs.append(pool.submit(lambda: res.update(self.run_rows(sim, self.pc(sim), ndir))))
            if want("unit"):
                futs.append(pool.submit(chain, [("unit", self.pc(["unit"]))]))
            if want("gate") and res.get("contracts", Row("contracts", 0, 0)).ok:
                res["gate"] = self.run_row("gate", self.gate_argv(gate_dir, False), ndir)
            for f in futs:
                f.result()
        vp = gate_dir / "gate-verdict.json"
        return res, (str(vp) if vp.is_file() else "")

    def run_rows(self, names: list, argv: list, ndir: str) -> dict:
        """One pc_run for several rows -> {row: Row} from its `[pc_run] row=<n> rc=<rc> secs=<s> log=<path>` lines; a row with no line
        did not run (the job's rc, 124 on its timeout, else 125)."""
        t = self.c.now()
        log = self.pdir / ndir / "sim.log"
        self.hb(f"{ndir} rows {','.join(names)} running")
        rc, to = self.c.launch(argv, self.c.repo, self.env(), log, ROW_TIMEOUT["sim"]).wait()
        try:
            text = log.read_text(encoding="utf-8", errors="replace")
        except OSError:
            text = ""
        got = {m[1]: (0, 0.0, m[2].strip()) for m in re.finditer(r"\[pc_run\] row=(\S+) reused PASS receipt .*? log=(.+)", text)}
        got.update({m[1]: (int(m[2]), float(m[3]), m[4].strip()) for m in re.finditer(r"\[pc_run\] row=(\S+) rc=(-?\d+) secs=([\d.]+) log=(.+)", text)})
        out = {}
        for n in names:
            rrc, secs, rlog = got.get(n, (124 if to else rc or 125, self.c.now() - t, str(log)))
            out[n] = Row(n, rrc, secs, rlog if Path(rlog).is_file() else str(log), to and n not in got)
            self.rows.append(out[n])
        self.hb(f"{ndir} rows " + " ".join(f"{n}={'PASS' if r.ok else r.rc}" for n, r in out.items()) + f" {self.c.now() - t:.0f}s")
        return out

    @staticmethod
    def failing(res: dict) -> dict:
        return {n: r for n, r in res.items() if not r.ok}

    def named(self, n: str, r: Row) -> list[Tip]:
        """Tips the failing row's log pins BY FILE (a strict subset of the stack, or the only tip whose files it names); [] = not attributable.
        The only tip / only runtime tip is not "named" here: its red is rerun once before it is handed back (brief 191 item 3)."""
        who = attribute(n, row_text(r.log), self.tips, files_only=True)
        return who if who and (len(who) < len(self.tips) or len(who) == 1) else []

    def rerun_unnamed(self, bad: dict, verdict: str, attempt: int, ran: set | None = None) -> tuple[dict, str]:
        """A red row no tip's files explain is run ONCE more on the same stack before anything is dropped (merge-dry-1216a: the only unit reds
        were test_net_session loopback connects, red under the parallel gate's load, green alone). Green on the rerun = FLAKE (logged, stack
        kept); still red = a real failure for attribution/probes. A compile failure is never rerun.
        A red contracts row skips the full gate (`ran` lacks "gate"): the rerun runs that gate too once contracts heals, else the window has no
        gate-verdict.json to push with (merge-1217-091606: contracts FLAKE, then "merge_gate passed its rows but left no gate-verdict.json")."""
        amb = [n for n, r in bad.items() if n != "build" and not self.named(n, r)]
        if not amb or self.left() < 8 * 60:
            return bad, verdict
        rerun = set(amb)
        skipped_gate = "contracts" in rerun and ran is not None and "gate" not in ran and any(t.runtime for t in self.tips)
        if skipped_gate:
            rerun.add("gate")
        self.reran |= set(amb)
        with self.step(f"rerun{attempt}"):
            rres, rverdict = self.gate_stack(rerun)
        healed = [n for n in amb if n in rres and rres[n].ok]
        if healed:
            self.w135(f"MERGE_RUN {self.c.window} FLAKE rows red then green on a rerun of the same tree {self.head[:12]}: "
                      + ", ".join(f"{n} ({bad[n].log} -> {rres[n].log})" for n in healed))
        bad = {n: r for n, r in bad.items() if n not in healed}
        if "gate" in healed or (skipped_gate and "gate" in rres and rres["gate"].ok):
            verdict = rverdict
        elif skipped_gate and "gate" in rres:   # the gate it had skipped ran now and is red: a red row like any other (no second rerun)
            bad["gate"] = rres["gate"]
            self.reran.add("gate")
        return bad, verdict

    def sole_suspect(self, bad: dict) -> Tip | None:
        """The one tip a red can only be: the only tip, or the only runtime tip when every red row is one a tooling tip cannot break."""
        if len(self.tips) == 1:
            return self.tips[0]
        rt = [t for t in self.tips if t.runtime]
        return rt[0] if len(rt) == 1 and all(n in RUNTIME_ONLY or n == "gate" for n in bad) else None

    def file_culprits(self, bad: dict) -> list[Tip]:
        """Tips named BY FILE for every red row (no probes, no budget needed); [] when any red row names nobody."""
        found: list[Tip] = []
        for n, r in bad.items():
            who = self.named(n, r)
            if not who:
                return []
            found += [t for t in who if t not in found]
        return found if len(found) < len(self.tips) else []

    def handback_only(self, note: str) -> int:
        """Culprits are handed back but this window will not re-gate the rest: survivors back to READY (the next window takes them), exit 10."""
        if not self.tips:
            self.w135(self.summary("EMPTY-STACK after culprits"))
            return 10
        self.requeue_all(note)
        self.w135(self.summary(f"HANDBACK-ONLY ({note[:120]}); survivors READY for the next window"))
        return 10

    def culprits(self, bad: dict) -> list[Tip]:
        """Pin every failing row on tip(s); ambiguous rows are probed by dropping one tip at a time (only those rows rerun) while the budget lasts."""
        found: list[Tip] = []
        ambiguous = []
        for n, r in bad.items():
            who = attribute(n, row_text(r.log), self.tips)
            if who and len(who) < len(self.tips) or len(who) == 1:
                found += [t for t in who if t not in found]
            else:
                ambiguous.append(n)
        if ambiguous and not found and len(self.tips) > 1:
            full = list(self.tips)
            for t in reversed(full):   # newest first
                if self.left() < 6 * 60:
                    break
                rest = [x for x in full if x is not t]
                with self.step(f"probe-{t.item[:16]}"):
                    kept = self.build_stack(rest, probe=True)
                    if [x.item for x in kept] != [x.item for x in rest]:   # Astra #133: a tip that conflicts without `t` was skipped too
                        skipped = ",".join(x.item for x in rest if x not in kept)
                        self.w135(f"MERGE_RUN {self.c.window} probe without {t.item} inconclusive: it also skipped {skipped} (conflict without it); not evidence")
                        continue
                    pres, _ = self.gate_stack(set(ambiguous))
                if pres and not self.failing(pres):
                    found.append(t)
                    break
            self.tips = full
        return found

    # -- main red ------------------------------------------------------------------------------------------------------------------------------------
    def base_checkout(self) -> Path | None:
        """The standing origin/main worktree at self.base (created once from the slot's repo; later mains are an incremental checkout)."""
        t, sh = Path(self.c.base_tree), self.c.sh
        if (t / ".git").exists():
            if sh(["git", "-C", str(t), "checkout", "-q", "--detach", "--force", self.base], timeout=600)[0] == 0:
                return t
            sh(["git", "-C", self.c.repo, "worktree", "remove", "--force", str(t)], timeout=300)
        sh(["git", "-C", self.c.repo, "worktree", "prune"], timeout=120)
        rc, out = sh(["git", "-C", self.c.repo, "worktree", "add", "-q", "--detach", "--force", str(t), self.base], timeout=900)
        if rc != 0:
            self.w135(f"MERGE_RUN {self.c.window} main-red check skipped: base worktree {t} failed: {out[-160:]}")
            return None
        return t

    def base_reds(self, bad: dict) -> list[str]:
        """Failing pytest node ids of the red rows that are red on origin/main (self.base) too, each run alone there; cached per main sha."""
        ids = []
        for n, r in bad.items():
            if n != "build":
                ids += [i for i in failing_node_ids(row_text(r.log)) if i not in ids]
        ids = ids[:MAX_BASE_IDS]
        if not ids or not self.base:
            return []
        cp = Path(self.c.ops) / "state" / "main-red" / f"{self.base}.json"
        cache = {}
        with contextlib.suppress(OSError, ValueError):
            cache = json.loads(cp.read_text(encoding="utf-8"))
        todo = [i for i in ids if i not in cache]
        if todo:
            with self.step("main-red-check"):
                tree = self.base_checkout()
                if tree is None:
                    return []
                for i in todo:
                    if not (tree / i.split("::")[0]).is_file():   # a test the stack adds cannot be red on main
                        cache[i] = {"red": False, "rc": None, "why": "absent on main"}
                        continue
                    self.hb(f"main-red check {i}")
                    rc, out = self.c.sh([PY, "-m", "pytest", "-q", "-p", "no:cacheprovider", i], cwd=str(tree), timeout=180)
                    cache[i] = {"red": rc in (1, 2), "rc": rc, "tail": out[-200:]}   # 1 failed, 2 collection error; 124 timeout/5 none = not red
            cp.parent.mkdir(parents=True, exist_ok=True)
            cp.write_text(json.dumps(cache, indent=1), encoding="utf-8")
        return [i for i in ids if cache.get(i, {}).get("red")]

    def blocked(self, reds: list[str], bad: dict) -> int:
        """Main is red: no tip is at fault. Every tip back to READY, the hold file written, one W135 line naming the ids."""
        rows = ",".join(bad)
        self.requeue_all(f"main red {self.base[:9]}, not this tip")
        if not self.c.no_push:
            p = Path(self.c.ops) / "state" / BLOCKED_FILE
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(json.dumps({"base": self.base, "ids": reds, "rows": rows, "window": self.c.window, "specs": [t.spec for t in self.tips],
                                     "proofs": str(self.pdir), "at": time.time(), "logged": time.time()}), encoding="utf-8")
        self.w135(self.summary(f"BLOCKED(main red on origin/main {self.base[:12]}: rows {rows} fail there too: {' '.join(reds)})")
                  + "; no tip handed back, every tip READY; merges hold until main moves or a new tip is READY")
        return RC_MAIN_RED

    def still_blocked(self) -> bool:
        """The last window was BLOCKED on this same main and nothing new is READY (a new tip may be the fix): stop before claiming."""
        p = Path(self.c.ops) / "state" / BLOCKED_FILE
        try:
            d = json.loads(p.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return False
        if d.get("base") != self.base:
            with contextlib.suppress(OSError):
                p.unlink()
            return False
        held = {s.split(":")[0] for s in d.get("specs") or []}
        ready = merge_queue.open_ready(self.c.ops)
        if not ready or any(e.item not in held for e in ready):
            return False
        if time.time() - float(d.get("logged") or 0) > BLOCKED_LOG_EVERY_S:
            d["logged"] = time.time()
            if not self.c.no_push:
                p.write_text(json.dumps(d), encoding="utf-8")
            self.w135(f"MERGE_RUN {self.c.window} STILL BLOCKED main red on {self.base[:12]} ({' '.join(d.get('ids') or [])}; {d.get('window')}): "
                      "no new READY tip, nothing claimed")
        return True

    # -- finish --------------------------------------------------------------------------------------------------------------------------------------
    def replay_over_tooling(self, new: str) -> None:
        """origin/main moved base -> new during the gate (12-17: tooling-only pushes killed merge-1217-112349 after 12 min of gating). When every
        commit in base..new touches only light paths (main_red_alarm.light_paths: tools/ scripts/ docs/ .claude/ plans/ roadmap/ text files and *.md,
        never code/data/shaders/CMake or the game build's / the gate's own build-run machinery: merge_gate, pc_run, smoke_lib, build_, deploy_...) and
        none of those files is one the stack touches, replay the gated stack onto new (any conflict = Fallback). The pushed tree is then the gated
        tree plus main's own tooling files byte for byte; main_red_alarm push/accept re-check exactly that before taking the gated verdict."""
        import main_red_alarm   # noqa: PLC0415  the tool tree's own rule (one light-path list, not a second one)
        old, gated = self.base, self.head
        why = f"origin/main moved off {old[:9]} to {new[:9]} during the gate"
        if self.git("merge-base", "--is-ancestor", old, new)[0] != 0:
            raise Fallback(f"{why} (history rewritten): the gated tree is not what would land", 11)
        rc, out = self.git("rev-list", "--reverse", f"{old}..{new}")
        mains = out.split() if rc == 0 else []
        if not mains or self.git("rev-list", "--merges", f"{old}..{new}")[1].strip():
            raise Fallback(f"{why} (merge commits or unreadable history): the gated tree is not what would land", 11)
        touched: set[str] = set()
        for s in mains:
            rc, out = self.git("diff-tree", "--no-commit-id", "--no-renames", "--name-only", "-r", s)
            files = [f.strip() for f in out.splitlines() if f.strip()]
            light, bad = main_red_alarm.light_paths(files)
            if rc != 0 or (files and not light):
                raise Fallback(f"{why} by {s[:9]} touching {', '.join(bad[:3]) or '?'} (not tooling-only): the gated tree is not what would land", 11)
            touched |= set(files)
        rc, out = self.git("diff", "--no-renames", "--name-only", old, gated)
        both = sorted(touched & {f.strip() for f in out.splitlines() if f.strip()}) if rc == 0 else ["?"]
        if both:
            raise Fallback(f"{why}: its tooling commits and the stack both touch {', '.join(both[:3])}: the gated tree is not what would land", 11)
        stack = self.git("rev-list", "--reverse", f"{old}..{gated}")[1].split()
        if self.git("reset", "--hard", new)[0] != 0:
            raise Fallback(f"reset --hard {new[:9]} failed", 13)
        rc, out = self.git("cherry-pick", "--allow-empty", "--keep-redundant-commits", *stack) if stack else (1, "empty stack")
        if rc != 0:
            self.git("cherry-pick", "--abort")
            self.git("reset", "--hard", gated)
            raise Fallback(f"{why}: replaying the stack onto it failed: {out[-160:]}", 11)
        self.base, self.head, self.gated = new, self.git("rev-parse", "HEAD")[1].strip(), gated
        self.w135(f"MERGE_RUN {self.c.window} REBASED over {len(mains)} tooling-only commit(s) {old[:12]}..{new[:12]} "
                  f"(gated {gated[:12]} -> {self.head[:12]}, same verdict)")

    def push(self, verdict: str, tooling_only: bool) -> None:
        new = self.fetch_main()
        if new != self.base:
            self.replay_over_tooling(new)
        a = self.tool("tools/main_red_alarm.py", "--root", self.c.repo, "push") + (["--verdict", verdict] if verdict else []) + (["--tooling-only"] if tooling_only else [])
        if self.c.no_push:
            a.append("--dry-run")
        rc, out = self.c.sh(a, cwd=self.c.maintools, timeout=400)
        if rc != 0:
            raise Fallback(f"main_red_alarm push refused/failed: {out[-240:]}", 11)

    def post(self, verdict: str) -> None:
        sh, mt = self.c.sh, self.c.maintools
        rc, out = sh(self.tool("tools/ops/merge_latency.py", "--ops-dir", self.c.ops, "finish", "--sha", self.head, *[t.spec for t in self.tips]), cwd=mt, timeout=120)
        if rc != 0:   # the push landed: the lines must say so; flip them here, the latency row is secondary
            with contextlib.suppress(Exception):
                merge_queue.done(self.c.ops, self.head, [t.spec for t in self.tips])
        still = [e.item for e in merge_queue.entries(self.c.ops) if e.state == "CLAIMED" and e.detail == self.c.window]
        if still:   # keep the frozen record (resumable_frozen drops a landed stack; reap_dead_merge flips landed lines DONE)
            self.w135(f"MERGE_RUN {self.c.window} PUSHED {self.head[:12]} but lines still CLAIMED: {','.join(still)} (merge_latency finish rc={rc}: {out[-120:]})")
        else:
            merge_queue.unfreeze(self.c.ops)
        for t in self.tips:
            rc, out = sh(self.tool("tools/merge_receipt_check.py", "--phase", "post", "--item", t.item, "--reviewed", t.sha, "--root", self.c.repo), cwd=mt, timeout=120)
            if rc != 0:
                self.w135(f"MERGE_RUN {self.c.window} RECEIPT-POST FAILED {t.item} {t.sha[:9]}: {out[-160:]}")
        sh(self.tool("tools/main_red_alarm.py", "--root", self.c.repo, "guard", "--gated", self.head, "--remote"), cwd=mt, timeout=300)
        if verdict:
            sh(self.tool("tools/main_red_alarm.py", "--root", self.c.repo, "accept", "--verdict", verdict), cwd=mt, timeout=300)
        sh(["git", "-C", mt, "fetch", "-q", "origin"], timeout=300)
        if not sh(["git", "-C", mt, "status", "--porcelain", "--untracked-files=no"], timeout=60)[1]:
            sh(["git", "-C", mt, "checkout", "-q", "--detach", "origin/main"], timeout=120)

    def post_push(self, verdict: str) -> None:
        """Detached: dispatch trigger, v0.4 deploy from this (gated) slot, free-slot refresh. --window makes it hold the slot (dispatch reads
        state/post-push/<window>.json) so no lane can move the tree under the deploy."""
        if self.gated:   # replayed over tooling-only commits: deploy_payload takes the verdict only on the tree it names (same exe, same runtime files)
            self.git("reset", "--hard", self.gated)
        argv = self.tool("tools/ops/post_push.py", "--sha", self.head, "--verdict", verdict or str(self.pdir / "no-verdict.json"), "--tree", self.c.repo,
                         "--head", self.gated or self.head, "--ops-dir", self.c.ops, "--window", self.c.window)
        try:
            pid = self.c.detach(argv, self.c.maintools)
            post_push.hold_slot(Path(self.c.ops), self.c.window, pid)   # BEFORE this process exits: no gap the dispatcher could free the slot in; atomic
            self.w135(f"MERGE_RUN {self.c.window} post_push started pid {pid} (v0.4 deploy from {self.c.repo})")
        except OSError as ex:
            self.w135(f"DEPLOY-PENDING {self.head[:12]} post_push could not start: {ex}")

    def summary(self, outcome: str) -> str:
        per = " ".join(f"{n}={minutes(s)}" for n, s in self.steps)
        rows = " ".join(f"{r.name}={r.secs:.0f}s{'' if r.ok else '!'}" for r in self.rows)
        return (f"MERGE_RUN {self.c.window} {outcome} tips={','.join(t.item for t in self.tips) or '-'} total={minutes(self.c.now() - self.t0)}min "
                f"[{per}] rows[{rows}] proofs={self.pdir.as_posix()} [MEASURED]")

    # -- the window ----------------------------------------------------------------------------------------------------------------------------------
    def run(self) -> int:
        tick = threading.Thread(target=self._ticker, name="merge_run-hb", daemon=True)
        tick.start()
        try:
            return self._run()
        except Fallback as fb:
            self.requeue_all(fb.reason)
            if fb.rc == 13:   # the environment: nothing to shrink; the next window is merge_run again (never the LLM merge)
                self.w135(self.summary(f"ENV {fb.reason[:200]}") + ("" if not self.c.no_push else " (dry run: nothing changed)"))
            else:
                self.shrink(fb)
            return fb.rc
        except Exception as ex:   # noqa: BLE001  a crash requeues everything, never a silent half-merge; the next window is merge_run
            self.requeue_all(f"crashed {type(ex).__name__}")
            self.w135(self.summary(f"CRASH({type(ex).__name__}: {str(ex)[:120]})"))
            return 13
        finally:
            self._stop.set()
            self.hb_done()
            self.release_lease()

    def release_lease(self) -> None:
        """The dispatcher handed the merge lease to this pid: free it on the way out so the next window starts on the next pass (a stale-pid lease
        would also be taken over, but only after the dispatcher notices)."""
        if self.c.no_push:
            return
        with contextlib.suppress(Exception):
            d = merge_lease.read(self.c.ops) or {}
            if d.get("pid") == os.getpid() or d.get("window") == self.c.window:
                merge_lease.release(self.c.ops, d.get("session"))

    def _run(self) -> int:
        c = self.c
        with self.step("prepare"):
            self.guard_slot("prepare")   # before anything touches the slot: never a lane slot, never a live lane's tree
            if Path(c.install).resolve() == merge_install.path().resolve():
                merge_install.prepare()   # REUSE | FRESH (the first deploy creates it) | REBUILD (a stale/broken one is removed)
            if self.git("status", "--porcelain", "--untracked-files=no")[1]:
                raise Fallback("slot worktree is dirty", 13)
            self.base = self.fetch_main()   # claim classifies tips runtime/tooling against the slot's origin/main
            if self.still_blocked():
                return RC_MAIN_RED
        with self.step("claim"):
            self.tips = self.claim()
            if not self.tips:
                self.w135(self.summary("NOTHING-TO-MERGE"))
                return 0
            self.w135(f"MERGE_RUN {c.window} CLAIMED {' '.join(t.spec[:len(t.item) + 10] for t in self.tips)}")
            for t in list(self.tips):
                lf = look_flag(merge_queue.brief_text(c.ops, t.item))
                if lf:
                    self.handback(t, f"look pending ({lf[:30]}): owner OK needed")
                    continue
                rc, out = c.sh(self.tool("tools/merge_receipt_check.py", "--phase", "pre", "--item", t.item, "--reviewed", t.sha, "--branch", t.branch,
                                         "--root", c.repo), cwd=c.maintools, timeout=120)
                if rc != 0:
                    self.handback(t, "receipt pre refused: " + (out.splitlines() or ["?"])[-1][:60])
        verdict, tooling_only = "", False
        for attempt in (1, 2):
            with self.step(f"stack{attempt}"):
                self.base = self.fetch_main()
                self.describe(self.tips)
                if attempt == 1 and self.frozen_sha and set(self.frozen_specs) == {t.spec for t in self.tips} \
                        and self.git("merge-base", "--is-ancestor", self.base, self.frozen_sha)[0] == 0 \
                        and self.git("rev-parse", "--verify", "-q", self.frozen_sha + "^{commit}")[0] == 0:
                    self.git("reset", "--hard", self.frozen_sha)   # resume exactly the frozen stack: same tree, so pc_run/merge_gate reuse their receipts
                    self.head = self.frozen_sha
                else:
                    self.build_stack(self.tips)
                if not self.tips:
                    self.w135(self.summary("EMPTY-STACK (every tip handed back)"))
                    return 10
                if not c.no_push:
                    merge_queue.freeze(c.ops, c.window, f"claude/{c.window}", self.head, str(self.pdir), [t.spec for t in self.tips])
                    self.frozen_here = True
            tooling_only = not any(t.runtime for t in self.tips)
            with self.step(f"gate{attempt}"):
                res, verdict = self.gate_stack()
            bad = self.failing(res)
            sign = next(((n, infra_sign(r.log)) for n, r in bad.items() if r.rc == 127 or infra_sign(r.log)), None)
            if sign and not self.env_retried:
                # owner 12-17 14:38 "it should only have to redo the one check?": an environment red (adapter list, tree lock, missing tool) reruns
                # just its row(s) ONCE in place on the same tree (receipts make every passed row free), never ending the window
                # (merge-1217-141235 ended on tier1's unreadable adapter list and the next window redid build, contracts and the gate).
                self.env_retried = True
                env_rows = {n for n, r in bad.items() if r.rc == 127 or infra_sign(r.log)}
                if "contracts" in env_rows and "gate" not in res and any(t.runtime for t in self.tips):
                    env_rows.add("gate")   # a red contracts skipped the full gate: the retry runs it once contracts heals
                self.w135(f"MERGE_RUN {c.window} ENV-RETRY {','.join(sorted(env_rows))} on {self.head[:12]}: row {sign[0]} failed on the environment "
                          f"({sign[1] or 'rc=127'}); rerun once in place")
                with self.step(f"envretry{attempt}"):
                    rres, rverdict = self.gate_stack(env_rows)
                res.update(rres)
                if "gate" in rres and rres["gate"].ok:
                    verdict = rverdict
                bad = self.failing(res)
                sign = next(((n, infra_sign(r.log)) for n, r in bad.items() if r.rc == 127 or infra_sign(r.log)), None)
                if not sign:
                    self.w135(f"MERGE_RUN {c.window} ENV-RETRY " + ("green: " + ",".join(sorted(env_rows)) if not bad else
                                                                    "left code reds: " + ",".join(bad)))
            if sign:   # a second environment red: never rerun, probe or hand back; the window ends ENV and the next one resumes the stack
                lockwait = "being built by another process" in (sign[1] or "")
                raise Fallback((f"tree lock wait > {MERGE_LOCK_WAIT_S} s: " if lockwait else "") +
                               f"row {sign[0]} failed on the environment ({sign[1] or 'rc=127'}): {bad[sign[0]].log}", 13)
            if "build" in bad and bad["build"].rc == 3:   # pc_run RC_INFRA: the compile passed, deploy/bootstrap failed - no tip's fault
                raise Fallback(f"build row infra failure rc=3 (deploy/bootstrap): {bad['build'].log}", 13)
            reds = self.base_reds(bad) if bad else []
            if reds:   # before any rerun, probe or handback: a red that main shares is not the stack's
                return self.blocked(reds, bad)
            self.reran = set()
            if bad:
                bad, verdict = self.rerun_unnamed(bad, verdict, attempt, set(res))
            if not bad and (tooling_only or verdict):
                break
            if not bad:   # every row green but the full gate never ran (a red contracts skipped it, no budget to rerun it): same stack again
                raise Fallback("merge_gate passed its rows but left no gate-verdict.json (the full gate did not run)", 11, resume=True)
            self.w135(f"MERGE_RUN {c.window} gate{attempt} FAILED rows: " + ", ".join(f"{n}(rc={r.rc}{' TIMEOUT' if r.timed_out else ' HANG' if r.rc == row_watchdog.RC_HANG else ''}, {r.log})" for n, r in bad.items()))
            why = "gate FAIL " + ",".join(bad) + " " + (next(iter(bad.values())).log or "")
            sole = self.sole_suspect(bad)
            if sole is not None and all(n == "build" or n in self.reran or self.named(n, r) for n, r in bad.items()):
                # one runtime tip, red after the same-tree rerun (or a compile/file-named red): attribution is unique (brief 191 item 3)
                self.handback(sole, why)
                if not self.tips:
                    self.w135(self.summary("EMPTY-STACK (the only runtime tip handed back)"))
                    return 10
                if attempt == 2 or self.left() < 6 * 60:
                    return self.handback_only("the only runtime tip was handed back; no re-gate in this window")
                continue
            if attempt == 2 or self.left() < 6 * 60:
                named = self.file_culprits(bad)
                if named:   # every red row names its tip(s) by file: hand those back, the rest go READY for the next window (no probe needed)
                    for t in named:
                        self.handback(t, why)
                    return self.handback_only("named by file; " + ("second red" if attempt == 2 else f"{minutes(self.left())} min of budget left"))
                if attempt == 2:
                    raise Fallback("the re-gated stack failed again: " + ",".join(bad), 11)
                raise Fallback(f"gate failed ({','.join(bad)}) with {minutes(self.left())} min of budget left", 11, resume=not self.reran)
            with self.step("attribute"):
                cul = self.culprits(bad)
            if not cul:
                raise Fallback("gate failed and no tip could be named: " + ",".join(bad), 11)
            for t in cul:
                self.handback(t, "gate FAIL " + ",".join(bad) + " " + (next(iter(bad.values())).log or ""))
            if not self.tips:
                self.w135(self.summary("EMPTY-STACK after culprits"))
                return 10
        with self.step("push"):
            self.push(verdict, tooling_only)
        if c.no_push:
            self.w135(self.summary(f"DRYRUN-GREEN head={self.head[:12]} (NOT pushed)"))
            return 0
        self.w135(f"MERGE_RUN {c.window} PUSHED {self.head[:12]} at {minutes(c.now() - self.t0)} min")
        with self.step("post"):
            self.post(verdict)
        self.post_push(verdict)
        self.w135(self.summary(f"PUSHED {self.head[:12]}"))
        return 0


# ---------------------------------------------------------------------------------------------------------------------- CLI
def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--window", required=True)
    ap.add_argument("--repo", default="", help="the slot worktree holding the stack (default: cwd)")
    ap.add_argument("--install", default=str(merge_install.path()))
    ap.add_argument("--ops-dir", default=OPS)
    ap.add_argument("--no-push", action="store_true", help="measure: no queue change, no push, no deploy; the rows run for real")
    ap.add_argument("--budget-min", type=float, default=BUDGET_S / 60)
    ap.add_argument("--max-runtime", type=int, default=merge_queue.MAX_RUNTIME_DEFAULT)
    a = ap.parse_args(argv)
    if sys.version_info < MIN_PY and not os.environ.get("MC2_MERGE_RUN_REEXEC"):   # never gate with an interpreter the deploy refuses
        env = dict(os.environ, MC2_MERGE_RUN_REEXEC="1")
        return console_child.run_console(subprocess.call, ["py", "-3", str(Path(__file__).resolve()), *(argv if argv is not None else sys.argv[1:])], env=env)  # background-launch: allow re-exec of this python merge driver under a newer python, never the game
    repo = os.path.abspath(a.repo or os.getcwd())
    try:   # below-normal priority, off the game cores, for us and every child (builds never compete with the owner's game)
        from smoke_lib import lane_pin
        lane_pin.pin_self(repo)
    except Exception:  # noqa: BLE001 a pin failure never fails a merge
        pass
    from smoke_lib import drive_guard   # owner 12-16: the G: scratch SSD died; exit 13 (environment) before any row
    try:
        drive_guard.check(a.install, drive_guard.FAST)
        drive_guard.check(PROOFS, drive_guard.BULK)
    except drive_guard.DriveRefused as ex:
        print(f"[merge_run] {ex}", file=sys.stderr, flush=True)
        return 13
    cfg = Cfg(a.window, repo, a.install, a.ops_dir, no_push=a.no_push, max_runtime=a.max_runtime, budget_s=a.budget_min * 60)
    return Merge(cfg).run()


if __name__ == "__main__":
    sys.exit(main())

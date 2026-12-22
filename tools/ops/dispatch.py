#!/usr/bin/env python3
"""dispatch - turn a free PC lane slot plus a READY brief into a started (or announced) code lane.

  py -3 tools/ops/dispatch.py status                    what would happen now (never changes anything)
  py -3 tools/ops/dispatch.py once [--mode M]           one pass; M = dry | wake | launch | auto (default: MC2_CW_DISPATCH, else auto)
  py -3 tools/ops/dispatch.py started <brief> --slot slotNN [--pid N]   orchestrator: move a READY brief to queue/running/ after launching it by hand
  py -3 tools/ops/dispatch.py finish <brief>             move a running brief to queue/done/

Queue layout (A:/Games/mc2-ops/queue/; lane-queue.md stays the human view and names the brief file):
  ready/<NN>-<name>.md   one brief per file, head = lowest NN prefix. A brief is launchable only when its header (`key: value` lines up to the
                         first blank line) says `status: READY` and `branch: <lane branch>`. Optional: `class:` impl (default) | integration |
                         urgent | flex, `model:` (default sonnet), `permission-mode:` (default MC2_DISPATCH_PERMISSION_MODE or auto).
                         `class: look`, `look: yes` and `status:` AWAIT* / DRAFT are NEVER launched (OPERATING-MODEL: owner items, LOOK).
  running/<NN>-<name>.md the brief plus `slot:`, `pid:`, `started:` header lines.   done/  finished briefs.

Gates (OPERATING-MODEL section 3), all must hold: a free slot (lane_slot status), live busy PC slots < cap 6 (a `host: laptop|mac` lane is outside the cap, WIP limits and inventory; one per host), class limits (3 impl / 1 integration /
1 urgent / 1 flex; busy slots the dispatcher did not start count as impl, the orchestrator launches those), main not RED (state/MERGE_BLOCKED blocks
everything except urgent/integration), and NO OVERLAP (owner 12-17 14:05 "keep the new lanes running. make sure they don't step on each other"): a brief
whose file set (draft diff + repo paths its brief/plan name) shares a repo file with a live lane (branch diff + draft + named paths) or an open
READY/CLAIMED merge-queue tip is skipped and the next brief tried (FileSets; same-branch / `after:` chains and OVERLAP_EXEMPT files excepted; an
unknown file set launches only with no live lane in its area; alarm lane_overlap_refused after OVERLAP_STARVE_S). The ready-to-merge inventory
no longer stops launches (owner 12-17 14:05; was MERGE_INVENTORY_MAX 15): it is only noted in `why` and the W135 LAUNCHED line.

Modes: dry = log only. wake = write state/DISPATCH-WAKE.md ("!SLOT FREE + READY: <brief>"; now.py prints it at the top of NOW.md) and nothing else.
launch = claim the slot (lane_slot acquire), start `claude -p --model M --permission-mode PM <brief>` detached in the slot, move the brief to
running/, append to W135. auto = launch when the claude CLI has its own login (`claude auth status` loggedIn), else run the on-demand user task `mc2-dispatch` (schtasks /Run, max once per 2 min, W135 TRIGGERED), else wake. Every action is one
W135 line `HH:MM DISPATCH ...`. A refused or failed launch writes state/DISPATCH-REFUSED and stops launching until the file is removed.

Serial lanes on one branch (12-17, MC1 port 163-171 on claude/mc1-port): a brief whose branch a live running lane holds is skipped (the next
brief launches), and so is a brief with `after: <NN or name>` (header or a body line) until that brief is in done/. An acquire that fails
because another lane claims the branch is NOT a refusal: it logs `SKIPPED`, remembers the branch for BRANCH_BUSY_S and the pass moves on.
Hand-off (12-17 incident: lane 163 stranded claude/mc1-port 40 min): on `finish`, and on a branch-claimed acquire, a branch a READY brief names
and no running lane holds is pushed to origin if ahead (never force), the finished lane's tree is detached and the branch_busy memo dropped
(W135 HANDOFF); a dirty tree or failed push raises alarm lane_branch_stranded and changes nothing (handoff_branch).
"""
from __future__ import annotations

import argparse
import fnmatch
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
import uuid
from datetime import datetime
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import merge_lease  # noqa: E402
import merge_queue  # noqa: E402
sys.path.insert(0, str(HERE.parent.parent / "scripts"))
import console_child  # noqa: E402
import slot_lock  # noqa: E402  (12-17 hard slot lock: merge slots vs lane slots; no release/reset of a live lane's slot)
OPS_DEFAULT = os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops")  # drive-path: ok
MAIN_ROOT = Path(os.environ.get("MC2_WD_MAIN", "A:/Games/mc2-maintools"))  # drive-path: ok
# Every dispatcher cap in one place (owner 12-14 22:40: per-job-type limits). `wip` = live lanes of the class, `claim_s` = seconds the slot/worktree claim may
# take. There is no turn or wall-clock cap on a lane (lane-rules section 3, owner 12-08; the 12-14 reviews say do not re-add one): of 81 launches since 12-11
# only 3 items were relaunched (editor-smoke-repin x2, engine-arch-01-5 x2, shader-neutral-wins x3), all impl, none because a cap ended the run.
# `host: laptop|mac` lanes (port/laptop) are limited by `HOST_WIP` instead of a PC slot. Merge = class integration (one session, one lease).
CLASS_LIMITS = {
    "impl":        {"wip": 5, "claim_s": 900},   # owner 12-17 19:59 "as many as you want overnight as long as it increases throughput" (was 3)
    "integration": {"wip": 1, "claim_s": 900},   # the merge session
    "urgent":      {"wip": 1, "claim_s": 900},
    "flex":        {"wip": 1, "claim_s": 900},
}
LIMITS = {c: v["wip"] for c, v in CLASS_LIMITS.items()}
IMPL_NIGHT_WIP = 6          # owner 12-17 19:59 "as many as you want overnight as long as it increases throughput": impl 6 from 22:00 to 08:00, 5 by day (was 4/3, owner 12-15 07:58)
NIGHT_START_H, NIGHT_END_H = 22, 8
MERGE_MAX_AGE_S = 45 * 60   # owner 12-15 07:58 ("No merge should take that long"): a dispatcher-started merge session older than this is killed (own pid/tree) and restarted
MERGE_TIMEOUT_NOTE = "(merge timeout 45m)"
MERGE_FINISH_GRACE_S = 3 * 60   # S1 (12-16 review): a merge whose heartbeat is gone (`hb done`) and whose CLAIMED lines are all flipped is FINISHED; its lingering claude pid is killed after this
MERGE_FINISH_MIN_AGE_S = 10 * 60   # ...but never in the first minutes (before its first claim/heartbeat there is nothing to tell "finished" from "starting")
ZOMBIE_GRACE_S = 2 * 60      # a lane pid seen dead this long (no merge-queue line) is reaped: brief back to READY with a resume note, slot released
ZOMBIE_ALARM_S = 15 * 60     # a zombie that sat longer than this (since its log went quiet / first seen dead) also raises alarm lane_zombie
MERGE_DEAD_GRACE_S = 5 * 60   # a merge pid seen dead this long (or a merge older than MERGE_MAX_AGE_S) has its CLAIMED lines, lease and slot reaped
MERGE_DIED_NOTE = "(merge died unpushed)"


def class_limits(now: float | None = None) -> dict:
    """LIMITS for the local hour of `now`: impl is IMPL_NIGHT_WIP from 22:00 to 08:00, else CLASS_LIMITS' day value."""
    lim = dict(LIMITS)
    h = datetime.fromtimestamp(now if now is not None else time.time()).hour
    if h >= NIGHT_START_H or h < NIGHT_END_H:
        lim["impl"] = IMPL_NIGHT_WIP
    return lim
HOST_WIP = 1                # port/laptop and mac lanes: one live lane per host (decide())
CAP = 6                     # day PC cap (lanes + the merge)
MERGE_RESERVED = 1          # the merge session's place in the PC cap, held whether or not a merge is live (decide)
CAP_NIGHT = 7               # owner 12-17 19:59: 22:00-08:00 the PC takes lane slots 03-08 (6 lanes) + the merge; builds stay below-normal off cores 0/1 + game cores


def pc_cap(now: float | None = None) -> int:
    """The PC lane cap for the local hour of `now` (CAP by day, CAP_NIGHT from 22:00 to 08:00, same window as class_limits)."""
    h = datetime.fromtimestamp(now if now is not None else time.time()).hour
    return CAP_NIGHT if (h >= NIGHT_START_H or h < NIGHT_END_H) else CAP
FARM_HOSTS = ("laptop", "mac")   # owner 12-14 13:10: lanes whose work runs on the laptop or the Mac (`host:` header) do not count against the PC cap
MERGE_READY_AGE_S = 0       # no fixed wait: an idle pipeline starts a merge on the first READY line (12-14 hardening; was 300 s). The batch takes the oldest 5 runtime tips (+ tooling-only tips).
MERGE_HB_LIVE_S = 900       # a merge heartbeat younger than this means a merge session is alive
READY_LINE = re.compile(r"^\s*READY\b")
RECOVERY_LINE = re.compile(r"\brecovery\b", re.I)   # a READY line naming recovery work (the fix for a RED main) is the only merge a MERGE_BLOCKED main admits
NEVER = re.compile(r"^(await|draft|look|hold)", re.I)
DONE_SKIP = re.compile(r"\b(DONE|SKIP|MERGED)\b")
OWNER_HOLD = re.compile(r"\bLOOK\b")
MERGE_WINDOW = re.compile(r"merge-\d{4}-\d{4,6}\b")   # a merge session's branch/claim: claude/merge-1214-185627 (dispatcher) or merge-1214-1726 (hand-started)
SLOT_ROW = re.compile(r"^(slot\d+)\s+(\S.*?)\s{2,}(True|False)\s+(True|False)\s+(True|False)\s+(yes|no)\b(.*)$")
PY = console_child.python_exe()   # never the py.exe launcher for a child (12-17 12:38: visible console titled ...\\py.exe)
NT_FLAGS = 0x08000000 | 0x00000200  # no window + new process group. NOT DETACHED_PROCESS (0x8): it voids CREATE_NO_WINDOW and the child's console
# children open VISIBLE windows (12-17 farm_feeder: ~17 on the owner's desktop); scripts/tests/test_no_detached_no_window.py enforces it repo-wide.


def hhmm(t=None):
    return datetime.fromtimestamp(t or time.time()).strftime("%H:%M")


class Q:
    def __init__(self, ops):
        self.ops = Path(ops)
        self.root = self.ops / "queue"
        self.ready, self.running, self.done = (self.root / d for d in ("ready", "running", "done"))
        self.state = self.ops / "state"
        self.wake = self.state / "DISPATCH-WAKE.md"
        self.refused = self.state / "DISPATCH-REFUSED"
        self.blocked = self.state / "MERGE_BLOCKED"
        self.meta = self.state / "dispatch.json"
        self.mq = self.ops / "merge-queue.txt"
        self.w135 = self.ops / "W135-queue.txt"


# ------------------------------------------------------------------------------------------------------------- briefs
def parse_brief(path: Path) -> dict:
    """Header = `key: value` lines up to the first blank line (keys lower-cased). body = the whole file text (the lane's prompt)."""
    text = path.read_text(encoding="utf-8", errors="replace")
    h = {}
    for ln in text.splitlines():
        if not ln.strip():
            break
        m = re.match(r"^([A-Za-z][\w-]*):\s*(.*)$", ln)
        if not m:
            break
        k = m[1].lower()
        if k in h and (h[k] or not m[2].strip()):
            continue   # duplicate key: first non-empty value wins (a blank `pid:` template line must not erase the dispatcher's real pid)
        h[k] = m[2].strip()
    m = re.match(r"(\d+)", path.name)
    after = h.get("after") or next((a[1] for a in re.finditer(r"(?im)^after:\s*(\S+)", text)), "")
    num_after = re.match(r"\d+", after)
    return {"path": path, "name": path.stem, "num": int(m[1]) if m else 10**9, "header": h, "text": text,
            "class": (h.get("class") or "impl").lower(), "after": num_after[0] if num_after else after.strip()}   # `after: 167 (x)` -> 167


def done_names(q) -> set[str]:
    return {f.stem for f in q.done.glob("*.md")} if q.done.is_dir() else set()


def after_met(after: str, done: set[str]) -> bool:
    """`after: 162` is met when a done/ brief has number prefix 162; `after: <name>` when a done/ brief is (or starts with) that name."""
    if not after:
        return True
    if after.isdigit():
        return any((m := re.match(r"\d+", n)) and int(m[0]) == int(after) for n in done)
    return any(n == after or n.startswith(after) for n in done)


def is_tooling(b: dict) -> bool:
    """A tooling lane (header `tooling: yes` or `kind: tooling`) changes only tools/ops, gate scripts or agent definitions and is what speeds
    the merge up, so the ready-to-merge cap must not hold it (its tips ride the same batch)."""
    h = b["header"]
    return (h.get("tooling") or "").lower() in ("yes", "true", "1") or (h.get("kind") or "").lower() == "tooling"


def is_pool_root(slot) -> bool:
    return "wt-pool" in str(slot or "")


def farm_host(b: dict) -> str:
    """`host: laptop|mac` header -> that host (the lane's work runs there, so it is outside the PC cap), else ''."""
    h = (b["header"].get("host") or "").strip().lower()
    return h if h in FARM_HOSTS else ""


def launchable(b: dict) -> tuple[bool, str]:
    h = b["header"]
    if (h.get("status") or "").upper() != "READY":
        return False, f"status={h.get('status') or 'missing'}"
    if b["class"] == "look" or (h.get("look") or "").lower() in ("yes", "true", "1") or NEVER.match(h.get("class") or ""):
        return False, "LOOK/owner item"
    if b["class"] not in LIMITS:
        return False, f"unknown class {b['class']}"
    if not h.get("branch"):
        return False, "no branch: header"
    return True, ""


def read_queue(q: Q, d: Path) -> list[dict]:
    out = []
    for f in sorted(d.glob("*.md")) if d.is_dir() else []:
        try:
            out.append(parse_brief(f))
        except OSError:
            pass
    return sorted(out, key=lambda b: (b["num"], b["name"]))


# ------------------------------------------------------------------------------------------------------------- readings
def parse_slots(text: str) -> list[dict]:
    rows = []
    for ln in (text or "").splitlines():
        m = SLOT_ROW.match(ln)
        if m:
            rest = m[7]
            rows.append({"slot": m[1], "free": m[6] == "yes" and "RETIRING" not in m[2], "retiring": "RETIRING" in m[2],
                         "stale": "STALE:" in rest, "clean": m[3] == "True", "merged": m[5] == "True", "branch": m[2].strip(), "claim": rest.strip()})
    return rows


class LiveHookFromTest(BaseException):
    """A test reached a REAL dispatch side effect (12-17 12:17-12:28: test_dispatch step() calls without an injected `release` ran the real
    `lane_slot.py release slotNN --discard` against the live pool and detached live lane 150's slot03 four times). BaseException on purpose:
    the dispatcher's `except Exception` logging must not swallow it."""


def live_hook(what: str) -> None:
    """Refuse a live side effect (claim, start, release, trigger, kill) while pytest runs, here or in any parent (the env var is inherited)."""
    if os.environ.get("PYTEST_CURRENT_TEST") and os.environ.get("MC2_DISPATCH_LIVE_OK") != "1":
        raise LiveHookFromTest(f"dispatch {what} reached the LIVE pool from a test ({os.environ['PYTEST_CURRENT_TEST']}): inject the hook")


def run(argv, timeout, cwd=None):
    try:
        r = subprocess.run(argv, capture_output=True, text=True, timeout=timeout, cwd=cwd, stdin=subprocess.DEVNULL,
                           creationflags=0x08000000 if os.name == "nt" else 0)  # background-launch: allow console-less read-only lane_slot call
        return r.returncode, (r.stdout or "") + (r.stderr or "")
    except (OSError, subprocess.SubprocessError) as ex:
        return None, str(ex)


def read_slots(timeout=60) -> list[dict] | None:
    rc, out = run(PY + [str(MAIN_ROOT / "tools" / "lane_slot.py"), "status"], timeout, cwd=str(MAIN_ROOT))
    rows = parse_slots(out) if rc == 0 else []
    return rows or None


def pid_alive(pid: int) -> bool:
    if pid <= 0:
        return False
    if os.name == "nt":
        import ctypes  # noqa: PLC0415
        k = ctypes.windll.kernel32
        k.OpenProcess.restype = ctypes.c_void_p
        h = k.OpenProcess(0x1000, False, pid)
        if not h:
            return False
        code = ctypes.c_ulong()
        k.GetExitCodeProcess(ctypes.c_void_p(h), ctypes.byref(code))
        k.CloseHandle(ctypes.c_void_p(h))
        return code.value == 259
    return os.path.exists(f"/proc/{pid}")   # POSIX hosts only (never the PC)


def merge_inventory(q: Q) -> int:
    """Tips waiting for or inside a merge session (READY + CLAIMED lines; the one parser is merge_queue.py)."""
    return merge_queue.inventory(q.ops)


def cli_logged_in() -> bool:
    """True when the claude CLI has its OWN login (`claude auth status`). The desktop app's session auth is not visible to a detached child."""
    exe = shutil.which("claude")
    if not exe:
        return False
    rc, out = run([exe, "auth", "status"], 30)
    try:
        return rc == 0 and bool(json.loads(out[out.index("{"):]).get("loggedIn"))
    except (ValueError, TypeError):
        return False


TASK_NAME = "mc2-dispatch"
TRIGGER_GAP_S = 120


def real_trigger() -> tuple[bool, str]:
    """Start the on-demand per-user scheduled task `mc2-dispatch` (tools/ops/install_dispatch_task.py), whose `once --mode launch` runs logged in."""
    live_hook("trigger")
    rc, out = run(["schtasks", "/Run", "/TN", TASK_NAME], 30)
    return rc == 0, (out or "").strip()[:200]


# ------------------------------------------------------------------------------------------------------------- no-overlap guard
# Owner 12-17 14:05: "keep the new lanes running. make sure they don't step on each other". Lanes launch up to the WIP/PC limits; a brief whose
# file set shares a repo file with a live lane or an open merge-queue tip waits (skipped this pass, the next brief is tried).
OVERLAP_BASE = "origin/main"
OVERLAP_EXEMPT = frozenset({   # generated or append-only files nearly every lane touches (12-17 count over 18 open tips + 60 drafts: 16-29 hits each)
    "CMakeLists.txt", "tests/unit/CMakeLists.txt",                          # append-only source / unit-test lists
    "tests/callers_allowlist.json",                                         # append-only allowlist
    "docs/flags.auto.yaml", "Gates/gate_table.json", "Gates/gate_index.gen.h",   # gate_gen output (regenerated at merge)
})
OVERLAP_EXEMPT_GLOBS = ("roadmap/*.csv", "docs/*index*.md", "docs/*INDEX*.md")   # roadmap CSVs, docs indexes
OVERLAP_TOOL_MENTIONS = frozenset({   # the hand-back boilerplate every brief names as a COMMAND, not an edit (a real edit shows in the draft/branch diff)
    "tools/ops/dispatch.py", "tools/ops/merge_queue.py", "tools/pc_run.py", "tools/lane_slot.py", "tools/detached_job.py", "tools/make_wt.py",
})
OVERLAP_ALARM = "lane_overlap_refused"
OVERLAP_STARVE_S = 2 * 3600   # a brief skipped for overlap this long (gaps < OVERLAP_GAP_S) raises the alarm once per period, never per pass
OVERLAP_GAP_S = 30 * 60
OVERLAP_SKIP = re.compile(r"^(.+?): ((?:overlaps |file set unknown).*)$")
DRAFT_REF = re.compile(r"\bdraft/[\w./-]*[\w-]")
PLAN_REF = re.compile(r"\bplans/([\w.-]*[\w-]\.md)")
_SEG = r"(?:[\w.*-]|\{[\w.,*-]*\})+"
PATH_REF = re.compile(rf"(?<![\w./{{}}*\\-])((?:[A-Za-z]:[/\\])?{_SEG}(?:[/\\]{_SEG})*)")
RUN_CMD = re.compile(r"\b(?:py(?:thon)?(?:\.exe)?(?:\s+-3)?|pytest|-m)\s+$", re.I)   # `py -3 tools/x.py ...`: a command, not a file the lane edits
WT_ROOT = re.compile(r"^[A-Za-z]:/(?:[^/]+/)*?(?:mc2-maintools|mc2-slot\d+|mc2-main|mc2-opengl-src|wt-pool-\d+)/(.+)$", re.I)
CODE_EXT = (".cpp", ".h", ".hpp", ".c", ".cc", ".inl", ".slang", ".frag", ".vert", ".comp", ".glsl", ".hlsl", ".py")


def _expand(tok: str) -> list[str]:
    """`a/b.{vert,frag}.slang` -> both names (shell-style braces, as briefs write them)."""
    m = re.search(r"\{([^{}]*)\}", tok)
    if not m:
        return [tok]
    return [x for alt in m[1].split(",") for x in _expand(tok[:m.start()] + alt + tok[m.end():])][:64]


def area(name: str) -> str:
    """The lane's area for the unknown-file-set fail-safe: the item word after the number (`210-mechs-fx-...` -> mechs, `164-mc1-...` -> mc1)."""
    m = re.match(r"\d+[a-z]?-([A-Za-z0-9]+)", name)
    return (m[1] if m else name).lower()


def overlap_exempt(f: str) -> bool:
    return f in OVERLAP_EXEMPT or any(fnmatch.fnmatchcase(f, g) for g in OVERLAP_EXEMPT_GLOBS)


def real_git_read(args: list[str], timeout: int = 60) -> tuple[int | None, str]:
    """Read-only git in the shared git dir (diff --name-only, ls-tree): the no-overlap guard's only git. Draft refs are local refs there."""
    return run(["git", *args], timeout, cwd=str(MAIN_ROOT))


class FileSets:
    """Per-pass cache for the no-overlap guard: one `git diff --name-only origin/main...<ref>` per ref, one ls-tree, one read per plan.
    A set is (files, unknown) where unknown names what could not be computed (a draft/branch diff that failed, or nothing named at all)."""

    def __init__(self, q: Q, git, base: str = OVERLAP_BASE):
        self.q, self.git, self.base = q, git, base
        self._diff, self._sets, self._plans = {}, {}, {}
        self._tree = self._tips = None

    def diff(self, ref: str) -> set[str] | None:
        if ref not in self._diff:
            rc, out = self.git(["diff", "--name-only", f"{self.base}...{ref}"])
            self._diff[ref] = {x.strip() for x in (out or "").splitlines() if x.strip()} if rc == 0 else None
        return self._diff[ref]

    def tree(self):
        if self._tree is None:
            rc, out = self.git(["ls-tree", "-r", "--name-only", self.base])
            files = [x.strip() for x in (out or "").splitlines() if x.strip()] if rc == 0 else []
            dirs = {f.rsplit("/", 1)[0] for f in files if "/" in f}
            dirs |= {d.rsplit("/", i)[0] for d in list(dirs) for i in range(1, d.count("/") + 1)}
            base = {}
            for f in files:
                base.setdefault(f.rsplit("/", 1)[-1], []).append(f)
            self._tree = (set(files), files, dirs, base)
        return self._tree

    def plan_text(self, name: str) -> str:
        if name not in self._plans:
            try:
                self._plans[name] = (self.q.ops / "plans" / name).read_text(encoding="utf-8", errors="replace")
            except OSError:
                self._plans[name] = ""
        return self._plans[name]

    def named(self, text: str) -> set[str]:
        """Repo paths a brief/plan names (path, path:line, {a,b} braces, globs, unique bare code basenames, worktree-absolute paths)."""
        tset, tlist, dirs, base = self.tree()
        out = set()
        for m in PATH_REF.finditer(text):
            if RUN_CMD.search(text[max(0, m.start() - 24):m.start()]):
                continue
            for tok in _expand(m[1].replace("\\", "/")):
                tok = tok.rstrip(".-").removeprefix("./")
                w = WT_ROOT.match(tok)
                if w:
                    tok = w[1]
                elif re.match(r"^[A-Za-z]:/", tok):
                    continue   # proofs, ops files, installs: not repo files
                if "*" in tok:
                    if "/" in tok:
                        out.update(fnmatch.filter(tlist, tok)[:50])
                elif "/" in tok:
                    if tok in tset or (tok not in dirs and "." in tok.rsplit("/", 1)[-1] and tok.rsplit("/", 1)[0] in dirs):
                        out.add(tok)   # an existing file, or a new file in an existing directory
                elif tok.lower().endswith(CODE_EXT) and len(base.get(tok, ())) == 1:
                    out.add(base[tok][0])
        return out - OVERLAP_TOOL_MENTIONS

    def brief_set(self, b: dict, branch: str = "") -> tuple[set[str], str]:
        key = (b["name"], branch)
        if key in self._sets:
            return self._sets[key]
        text = b["text"]
        plans = list(dict.fromkeys(PLAN_REF.findall(text)))[:4]
        texts = [text] + [self.plan_text(p) for p in plans]
        files, bad = set(), []
        for ref in dict.fromkeys(r for t in texts for r in DRAFT_REF.findall(t)):
            s = self.diff(ref)
            if s is None:
                bad.append(f"{ref} unreadable")
            else:
                files |= s
        if branch:
            s = self.diff(branch)
            if s is None:
                bad.append(f"branch {branch} unreadable")
            else:
                files |= s
        for t in texts:
            files |= self.named(t)
        unknown = "; ".join(bad) or ("" if files else "no draft, branch diff or named repo file")
        self._sets[key] = (files, unknown)
        return self._sets[key]

    def tips(self) -> list:
        if self._tips is None:
            self._tips = [e for e in merge_queue.entries(self.q.ops) if e.state in ("READY", "CLAIMED") and e.open and re.fullmatch(r"[0-9a-fA-F]{7,40}", e.sha)]
        return self._tips

    @staticmethod
    def chained(b: dict, branch: str, name: str) -> bool:
        """Same-branch chains (MC1 lanes on claude/mc1-port) and `after:` predecessors run one at a time anyway: never an overlap."""
        return bool(branch and branch == b["header"].get("branch")) or bool(b.get("after") and after_met(b["after"], {name}))

    @staticmethod
    def shared(a: set[str], b: set[str]) -> str:
        x = sorted(f for f in a & b if not overlap_exempt(f))
        return (x[0] + (f" (+{len(x) - 1} more)" if len(x) > 1 else "")) if x else ""

    def check(self, b: dict, live: list[dict]) -> tuple[str, str]:
        """-> (skip reason, note). Skip on any shared repo file with a live lane or an open READY/CLAIMED tip. Fail safe: a brief (or live lane)
        whose file set is unknown launches only when no live lane is in the same area."""
        bs, bwhy = self.brief_set(b)
        for r in live:
            if r["name"] == b["name"] or self.chained(b, r["header"].get("branch", ""), r["name"]):
                continue
            rs, rwhy = self.brief_set(r, r["header"].get("branch", ""))
            hit = self.shared(bs, rs)
            if hit:
                return f"overlaps live lane {r['name']} on {hit}", ""
            if (bwhy or rwhy) and area(b["name"]) == area(r["name"]):
                return f"file set unknown ({bwhy or rwhy}) and live lane {r['name']} is in the same area ({area(b['name'])})", ""
        for e in self.tips():
            if self.chained(b, e.branch, e.item):
                continue
            hit = self.shared(bs, self.diff(e.sha) or set())
            if hit:
                return f"overlaps {e.state} tip {e.item} on {hit}", ""
        return "", (f"file set unknown ({bwhy}): no live lane in area {area(b['name'])}" if bwhy else f"no overlap ({len(bs)} file(s))")


def note_overlaps(q: Q, d: dict, now: float) -> None:
    """One W135 `OVERLAP skipped` line per brief when its blocker changes (not per pass); alarm lane_overlap_refused when a brief has been
    skipped for overlap for OVERLAP_STARVE_S (starvation), at most once per that period."""
    cur = {m[1]: m[2] for m in (OVERLAP_SKIP.match(s) for s in d.get("skipped") or []) if m}
    memo = load_meta(q).get("overlap") or {}
    ready = {f.stem for f in q.ready.glob("*.md")} if q.ready.is_dir() else set()
    launched = (d.get("brief") or {}).get("name")
    new = {n: v for n, v in memo.items() if n in ready and n not in cur and n != launched and now - v.get("last", 0) < OVERLAP_GAP_S}
    for name, why in cur.items():
        v = memo.get(name)
        v = dict(v) if v and now - v.get("last", 0) < OVERLAP_GAP_S else {"first": now, "alarmed": 0}
        blocker = why.split(" on ")[0]
        if v.get("blocker") != blocker:
            w135(q, f"OVERLAP skipped {name}: {why[:200]}", now)
        v.update(last=now, blocker=blocker)
        if now - v["first"] >= OVERLAP_STARVE_S and now - v.get("alarmed", 0) >= OVERLAP_STARVE_S:
            slot_lock.alarm(OVERLAP_ALARM, f"{name} skipped for overlap {int((now - v['first']) // 60)} min: {why[:200]}", ops=q.ops, now=now)
            v["alarmed"] = now
        new[name] = v
    if new != memo:
        save_meta(q, overlap=new)


# ------------------------------------------------------------------------------------------------------------- decision (pure)
def decide(ready: list[dict], running: list[dict], slots: list[dict] | None, blocked: bool, inventory: int, refused: bool,
           alive=pid_alive, merge_leased: bool = False, now: float | None = None, done: set[str] | None = None,
           busy_branches: dict | None = None, overlap=None) -> dict:
    """-> {"action": "launch"|"idle", "brief": b|None, "why": str, "free": [...], "skipped": [...]}. Never touches the disk (`overlap`, the
    no-overlap guard FileSets.check(b, live) -> (skip reason, note), reads git through its own per-pass cache; None = no guard).
    `inventory` (tips waiting to merge) is informational only: it never holds a launch (owner 12-17 14:05)."""
    def idle(why, free=(), skipped=()):
        return {"action": "idle", "brief": None, "why": why, "free": list(free), "skipped": list(skipped)}
    if refused:
        return idle("DISPATCH-REFUSED present: remove it to resume")
    if slots is None:
        return idle("lane_slot status unreadable")
    free = [s["slot"] for s in slots if s["free"] and not slot_lock.is_merge_slot(s["slot"])]   # lanes never get a merge slot (12-17)
    busy = [s for s in slots if not s["free"] and not s["retiring"] and not s["stale"] and not MERGE_WINDOW.search(f"{s.get('claim', '')} {s.get('branch', '')}")]
    live = [r for r in running if not str(r["header"].get("pid") or "").isdigit() or alive(int(r["header"]["pid"]))]   # hand-started (pid "manual") counts until `finish`
    farm_live = {farm_host(r) for r in live if farm_host(r)}
    pc_live = [r for r in live if not farm_host(r)]
    # The cap counts lanes + THE merge, whose place is always reserved (owner 12-17 19:59 raise: 6 lanes + the merge at night, 5 + the merge by
    # day), so a full lane pool can never starve the merge (decide_merge refuses at lanes >= cap).
    pc_busy = len(busy) + MERGE_RESERVED - sum(1 for r in live if farm_host(r) and not is_pool_root(r["header"].get("slot")))   # a farm lane on a pool root holds no PC slot
    limits = class_limits(now)
    cap = pc_cap(now)
    by_class = {c: sum(1 for r in pc_live if r["class"] == c) for c in LIMITS}
    by_class["impl"] += max(0, pc_busy - len(pc_live) - MERGE_RESERVED)   # busy slots the dispatcher did not start are the orchestrator's impl lanes (the merge session's slot is not)
    if merge_leased and not by_class["integration"]:
        by_class["integration"] = 1   # an automated or hand-started merge holds the integration slot even though it has no running brief
    held = {}   # branch -> who holds it: a live running lane, or a failed acquire's memo (busy_branches)
    for r in live:
        if r["header"].get("branch"):
            held.setdefault(r["header"]["branch"], f"live lane {r['name']}")
    for br, who in (busy_branches or {}).items():
        held.setdefault(br, f"another lane ({who})")
    skipped = []
    inv = f"; {inventory} tip(s) wait to merge (informational, no launch cap)" if inventory else ""
    # busy lane slots with no running brief (orchestrator-started lanes) count as live lanes for the overlap guard: their branch diff is their file set
    slot_lanes = [{"name": f"{s['slot']} ({s['branch']})", "header": {"branch": s["branch"]}, "text": "", "class": "impl", "after": ""}
                  for s in busy if re.fullmatch(r"[\w./-]+", s.get("branch") or "") and s["branch"] not in {r["header"].get("branch") for r in live}]

    def no_overlap(b):
        """-> (skip reason or '', note for `why`)."""
        return overlap(b, live + slot_lanes) if overlap else ("", "")
    for b in ready:
        ok, why = launchable(b)
        if not ok:
            skipped.append(f"{b['name']}: {why}")
            continue
        if b.get("after") and done is not None and not after_met(b["after"], done):
            skipped.append(f"{b['name']}: waits for {b['after']} (after:)")
            continue
        if b["header"]["branch"] in held:
            skipped.append(f"{b['name']}: branch {b['header']['branch']} claimed by {held[b['header']['branch']]}")
            continue
        host = farm_host(b)
        if host:   # farm lane: outside the PC cap, WIP limits and merge inventory, takes a pool worktree (no PC slot); one live lane per host
            if blocked and b["class"] not in ("urgent", "integration"):   # but never outside a RED main (Astra #125)
                skipped.append(f"{b['name']}: main RED (MERGE_BLOCKED)")
                continue
            if host in farm_live and sum(1 for r in live if farm_host(r) == host) >= HOST_WIP:
                skipped.append(f"{b['name']}: {host} already has a live lane")
                continue
            skip, note = no_overlap(b)
            if skip:
                skipped.append(f"{b['name']}: {skip}")
                continue
            return {"action": "launch", "brief": b, "why": f"READY {host} lane (pool worktree, no PC slot){inv}" + (f"; {note}" if note else ""),
                    "free": free, "skipped": skipped}
        if not free:
            skipped.append(f"{b['name']}: no free slot")
            continue
        if pc_busy >= cap:
            skipped.append(f"{b['name']}: {pc_busy} live PC lanes >= cap {cap}")
            continue
        c = b["class"]
        over = by_class[c] >= limits[c]
        if c == "impl" and over and by_class["impl"] < limits["impl"] + limits["flex"] and by_class["flex"] < limits["flex"]:
            over = False   # the flexible slot takes a 4th impl lane
        if over:
            skipped.append(f"{b['name']}: {c} at WIP limit")
        elif blocked and c not in ("urgent", "integration"):
            skipped.append(f"{b['name']}: main RED (MERGE_BLOCKED)")
        else:
            skip, note = no_overlap(b)
            if skip:
                skipped.append(f"{b['name']}: {skip}")
                continue
            return {"action": "launch", "brief": b, "why": f"slot free + READY brief{inv}" + (f"; {note}" if note else ""), "free": free, "skipped": skipped}
    if not free and not skipped:
        return idle("no free slot")
    if not free and all(x.endswith("no free slot") for x in skipped):
        return idle("no free slot", free, skipped)
    return idle("no launchable READY brief" + (f" ({'; '.join(skipped)})" if skipped else ""), free, skipped)


# ------------------------------------------------------------------------------------------------------------- auto-start merge
def merge_ready_lines(q: Q, blocked: bool = False) -> list[str]:
    """Open `READY ...` lines of merge-queue.txt (not DONE/SKIP/MERGED, not LOOK/HOLD-OWNER). While main is RED/UNVERIFIED (`blocked`) only recovery work counts."""
    return [e.raw for e in merge_queue.open_ready(q.ops) if not blocked or RECOVERY_LINE.search(e.raw)]


def line_key(line: str) -> str:
    return hashlib.sha1(line.encode("utf-8", "replace")).hexdigest()[:12]


def line_item(line: str) -> str:
    t = line.split()
    return t[2] if len(t) > 2 else ""


def track_ready(q: Q, lines: list[str], now: float) -> dict:
    """state/dispatch.json `ready_seen`: first time this dispatcher saw each READY line ({key: {item, first, line}}). Queue lines carry no time
    of day, so first-seen is the READY time for the latency log. Entries that left the queue are kept 1 day (merge_latency.py reads them).
    -> only the entries still open."""
    old = load_meta(q).get("ready_seen") or {}
    seen = dict(old)
    keys = set()
    for ln in lines:
        k = line_key(ln)
        keys.add(k)
        seen.setdefault(k, {"item": line_item(ln), "first": now, "line": ln[:120]})
    seen = {k: v for k, v in seen.items() if k in keys or now - float(v.get("first", now)) < 86400}
    if seen != old:
        save_meta(q, ready_seen=seen)
    return {k: v for k, v in seen.items() if k in keys}


def merge_hb_age(q: Q, now: float) -> float | None:
    """Seconds since the newest merge heartbeat (state/hb/merge-* or the legacy state/merge.heartbeat); None when there is none."""
    ts = []
    for f in [q.state / "merge.heartbeat", *(q.state / "hb").glob("merge*")]:
        try:
            ts.append(f.stat().st_mtime)
        except OSError:
            pass
    return now - max(ts) if ts else None


def decide_merge(open_seen: dict, hb_age: float | None, merge_pid_live: bool, running: list[dict], slots: list[dict] | None, refused: bool,
                 now: float, alive=pid_alive) -> dict:
    """Pure. -> {"action": "launch"|"idle", "why": str, "free": [...]}. One merge session at a time (class integration, the 1 integration slot)."""
    def idle(why, free=()):
        return {"action": "idle", "why": why, "free": list(free)}
    if not open_seen:
        return idle("no open READY lines")
    if refused:
        return idle("DISPATCH-REFUSED present")
    oldest = max(now - float(v["first"]) for v in open_seen.values())
    if oldest < MERGE_READY_AGE_S:
        return idle(f"oldest READY {int(oldest)}s < {MERGE_READY_AGE_S}s")
    if merge_pid_live:
        return idle("dispatcher-started merge session still running")
    if hb_age is not None and hb_age < MERGE_HB_LIVE_S:
        return idle(f"merge heartbeat {int(hb_age)}s old: a merge is live")
    if any(r["class"] == "integration" and (not str(r["header"].get("pid") or "").isdigit() or alive(int(r["header"]["pid"]))) for r in running):
        return idle("an integration lane is running")
    if slots is None:
        return idle("lane_slot status unreadable")
    free = [s["slot"] for s in slots if s["free"] and slot_lock.is_merge_slot(s["slot"])]   # a merge never borrows a lane slot (12-17 slot03)
    busy = [s for s in slots if not s["free"] and not s["retiring"] and not s["stale"] and not MERGE_WINDOW.search(f"{s.get('claim', '')} {s.get('branch', '')}")]
    if not free:
        return idle("no free merge slot (" + ",".join(slot_lock.MERGE_SLOTS) + "): the merge waits; it never borrows a lane slot")
    if len(busy) >= pc_cap(now):
        return idle(f"{len(busy)} live busy slots >= cap {pc_cap(now)}", free)
    return {"action": "launch", "why": f"{len(open_seen)} READY line(s), oldest {int(oldest / 60)} min, no live merge", "free": free}


def post_push_holds(q: Q, window: str, alive=pid_alive) -> bool:
    """True while a detached post_push for `window` (state/post-push/<window>.json, written by post_push.py --window) is alive: its v0.4 deploy reads
    that merge's slot tree, so the slot is not released to a lane yet (merge_run exits right after its push).
    A present but unreadable file (a writer mid-publish, Astra #134) holds too, until it is HOLD_UNREADABLE_S old (a crashed writer)."""
    p = q.state / "post-push" / f"{window}.json"
    try:
        pid = json.loads(p.read_text(encoding="utf-8")).get("pid")
    except FileNotFoundError:
        return False
    except (OSError, ValueError, AttributeError):
        try:
            return time.time() - p.stat().st_mtime < HOLD_UNREADABLE_S
        except OSError:
            return False
    return isinstance(pid, int) and alive(pid)


HOLD_UNREADABLE_S = 120   # hold files are published atomically now; an unreadable one older than this is left over from a crashed writer


MERGE_FALLBACK_FILE = "merge-use-agent.json"   # written by tools/ops/merge_run.py when it cannot decide (or below when a merge_run died with lines)
AGENT_TIMEDOUT_FILE = "merge-agent-timedout.json"   # item:sha specs an LLM merge held when it hit the 45 min cap: never given to an agent merge again


def agent_timedout(q: Q) -> list[str]:
    try:
        specs = json.loads((q.state / AGENT_TIMEDOUT_FILE).read_text(encoding="utf-8")).get("specs") or []
        return [str(s) for s in specs]
    except (OSError, ValueError, AttributeError):
        return []


def note_agent_timeout(q: Q, specs: list[str]) -> None:
    """12-17 (merge-1217-044303, -065707): an agent merge ran 45 min, was killed unpushed, and its tips went to the next agent merge again."""
    have = agent_timedout(q)
    try:
        q.state.mkdir(parents=True, exist_ok=True)
        (q.state / AGENT_TIMEDOUT_FILE).write_text(json.dumps({"specs": (have + [s for s in specs if s not in have])[-200:]}), encoding="utf-8")
    except OSError:
        pass


def agent_specs(q: Q) -> list[str]:
    """The ONE stack an agent merge may take: the oldest 5 runtime READY tips (tooling rides free) minus every tip that already timed out in an
    agent merge (merge_run, which is bounded, still takes those)."""
    return merge_queue.select(q.ops, merge_queue.MAX_RUNTIME_DEFAULT, exclude=agent_timedout(q))


def flag_agent(q: Q, window: str, reason: str, now: float) -> None:
    """Retired (owner 12-17 10:11 "No slow merges. Either fast or fail and fix."): a merge_run that died or timed out is NOT handed to an LLM
    merge. Its lines are already READY; the next window is merge_run again and the standing sentinel handles the failure. Kept as a no-op."""
    return None


def merge_mode(q: Q) -> tuple[str, str]:
    """-> ("run", why). Always the deterministic tools/ops/merge_run.py (owner 12-17 10:11: never an agent merge; MC2_MERGE_MODE=agent and
    state/merge-use-agent.json are ignored). A leftover flag is moved aside to merge-use-agent.used.json so nothing reads it again."""
    flag = q.state / MERGE_FALLBACK_FILE
    if flag.is_file():
        consume_fallback(q)
        return "run", "stale agent-merge flag ignored (agent merges retired)"
    return "run", ""


def consume_fallback(q: Q) -> None:
    """Called only after the agent launched: a failed launch keeps the request for the next pass."""
    flag = q.state / MERGE_FALLBACK_FILE
    try:
        flag.replace(flag.with_name("merge-use-agent.used.json"))
    except OSError:
        pass


def finished_merge_slots(q: Q, slots: list[dict] | None, now: float, alive=pid_alive) -> list[str]:
    """Slots still claimed by a merge session that is over: its window's heartbeat is gone (`lanes.py hb <w> done` removes it) or older than
    MERGE_HB_LIVE_S, and its pid is not alive, the merge lease is not its, and the slot is clean. Unmerged stacks remain reachable on their branches. Pure."""
    meta = load_meta(q)
    lease = merge_lease.held(str(q.ops), now) or {}
    out = []
    for s in slots or []:
        m = MERGE_WINDOW.search(f"{s.get('claim', '')} {s.get('branch', '')}")
        if s.get("free") or s.get("retiring") or not m or not s.get("clean"):
            continue
        w = m[0]
        if w in str(lease.get("window") or "") or (meta.get("merge_window") == w and isinstance(meta.get("merge_pid"), int) and alive(meta["merge_pid"])):
            continue
        if post_push_holds(q, w, alive):
            continue
        if any(e.state == "CLAIMED" and e.detail == w for e in merge_queue.entries(q.ops)):
            continue   # still holds lines: expire_merge / reap_dead_merge return them and free the slot
        try:
            if now - (q.state / "hb" / w).stat().st_mtime < MERGE_HB_LIVE_S:
                continue
        except OSError:
            pass   # no heartbeat file = done
        out.append(s["slot"])
    return out


def release_finished_merges(q: Q, slots: list[dict] | None, now: float, alive, release) -> list[dict] | None:
    """Release the slots of finished merge sessions (a session that reported kept its slot for hours, 12-14); -> slots with those marked free."""
    candidates = finished_merge_slots(q, [{**s, "clean": True} for s in slots or []], now, alive)
    for s in slots or []:
        if s["slot"] in candidates:
            release_slot(q, s, now, release)
    return slots


def release_slot(q, slot, now, release):
    """Only a successful release changes the snapshot used for this pass."""
    name = slot["slot"]
    if not slot.get("clean", True):
        window = MERGE_WINDOW.search(f"{slot.get('claim', '')} {slot.get('branch', '')}")
        memo = load_meta(q).get("merge_dirty", {})
        key = f"{name}:{window[0] if window else '?'}"
        if key not in memo or now - memo[key] >= 3600:
            w135(q, f"DISPATCH merge slot {name} dirty after {window[0] if window else '?'}: needs a look", now)
            memo[key] = now
            save_meta(q, merge_dirty=memo)
        return False
    try:   # 12-17 11:56: "released slot03: its merge session is finished" while lane 202 still owned it
        slot_lock.check(name, None, "dispatch release", ops=q.ops, now=now)
    except slot_lock.SlotLocked as ex:
        w135(q, f"release REFUSED {name}: {ex}", now)
        return False
    try:
        ok, reason = release(name)
    except Exception as ex:   # noqa: BLE001  a broken release never strands the caller's lease cleanup
        ok, reason = False, f"release raised {ex!r}"[:160]
    if ok:
        slot.update(free=True, stale=False)
        w135(q, f"DISPATCH released {name}: its merge session is finished", now)
    else:
        w135(q, f"DISPATCH release FAILED {name}: {reason}", now)
    return ok


def merge_install_path() -> str:
    """The standing merge install the merge agent must use (merge_install.path(): next to the lean seed, A:/mc2-seed since 12-17)."""
    try:
        import merge_install
        return merge_install.path().as_posix()
    except Exception:  # noqa: BLE001 a prompt never fails on this; the agent's `prepare` prints the real path anyway
        return "the path merge_install.py prepare prints"


def merge_prompt(window: str, ops: Path, in_main=None, specs: list[str] | None = None, timedout: list[str] | tuple = ()) -> str:
    """`specs`: the agent's ONE stack, named explicitly (dispatch.agent_specs); None = the oldest-5 default claim. A frozen stack holding a tip that
    already timed out in an agent merge is not offered for resume."""
    frozen = merge_queue.resumable_frozen(ops, in_main or real_in_main)
    if frozen and any(i == ti and merge_queue.sha_match(sh_, ts) for i, sh_ in merge_queue._keys(frozen["specs"]) for ti, ts in merge_queue._keys(list(timedout))):
        frozen = None
    take = ""
    if frozen:
        rd = f" (report dir {frozen['report_dir']})" if frozen.get("report_dir") else ""
        take = (f"RESUME A FROZEN STACK: a previous merge died or timed out after building stack branch {frozen['branch']}@{frozen['sha']}{rd}. Claim exactly its tips: "
                f"`py -3 A:/Games/mc2-maintools/tools/ops/merge_queue.py claim --window {window} {' '.join(frozen['specs'])}`; gate exactly that sha FIRST "
                f"(rebase only if origin/main moved; rerun only failed or invalidated rows, reuse passing rows); add NO new tips (all other READY lines wait for the next window). "
                f"If the branch or sha no longer resolves, say so and fall back to the oldest-5 claim below. ")
    claim_cmd = (f"`py -3 A:/Games/mc2-maintools/tools/ops/merge_queue.py claim --window {window}{' ' + ' '.join(specs) if specs else ''}` "
                 + ("(exactly these tips: tips that already timed out in an agent merge are left to merge_run; batch gate once, bisect only on a failure)" if specs
                    else "(its default is the oldest 5 runtime tips; batch gate once, bisect only on a failure)"))
    return (f"You are merge window {window}. Follow your agent definition (mc2-merge) exactly. {take}{"Otherwise t" if take else "T"}ake the OLDEST 5 runtime READY lines (tooling/docs-only tips ride free) of "
            f"{(ops / 'merge-queue.txt').as_posix()} as ONE stack: {claim_cmd}. "
            f"Right after the stack is built record it: `py -3 A:/Games/mc2-maintools/tools/ops/merge_queue.py freeze --window {window} --branch <stack branch> --sha <stack tip> --report-dir <dir>` (and `unfreeze` after the push). "
            f"ONE STANDING INSTALL: first `py -3 A:/Games/mc2-maintools/tools/ops/merge_install.py prepare`, then use the path it prints (`{merge_install_path()}`, next to the lean seed) as --install for pc_run and merge_gate (never a new per-window install; incremental deploy only). "  # drive-path: ok PC tool tree path in the merge agent prompt
            f"BIND EVERY RUN TO YOUR CHECKOUT: run pc_run and merge_gate from YOUR slot worktree (the cwd you started in; never A:/Games/mc2-maintools, which is only the tool tree) and always pass "
            f"`--repo <your slot worktree> --expect-head <stack tip>` to `py -3 tools/pc_run.py` (MC2_BOX_MERGE=1 refuses without them) and `--expect-head <stack tip>` to merge_gate. "
            f"RUN EACH CONTRACT ROW ONCE PER SHA: merge_gate's contracts stage is the one contracts run; do not also run an unscoped `pc_run contracts` on the same stack sha (044127 lost 21 min doing both); pc_run rows are build, lint, unit and the game rows. "
            f"Write the heartbeat "
            f"(`py -3 A:/Games/mc2-ops/lanes.py hb {window} \"<note>\"`) at EVERY step. After the push log READY->pushed latency per lane with "
            f"`py -3 A:/Games/mc2-maintools/tools/ops/merge_latency.py finish --sha <push sha> <item>...` (it also flips your READY lines to DONE). Do NOT re-read the queue or add tips once claimed (later lines wait for the next window). ONE stack only: push, run the POST-PUSH ORDER "
            f"including the v0.4 deploy, `lanes.py hb {window} done`, and EXIT. No extra rounds; a session older than 45 min is killed by the dispatcher.")


def real_release(slot: str) -> tuple[bool, str]:
    live_hook("release")
    rc, out = run(PY + [str(MAIN_ROOT / "tools" / "lane_slot.py"), "release", slot], 300, cwd=str(MAIN_ROOT))
    lines = (out or "no output").strip().splitlines()
    return rc == 0, lines[-1] if lines else "no output"


def real_release_lane(slot: str) -> tuple[bool, str]:
    """A dead lane's slot: uncommitted bytes are archived (lane_slot release --discard -> STRAY_DIR), never left to hold the WIP limit."""
    live_hook("release --discard")
    rc, out = run(PY + [str(MAIN_ROOT / "tools" / "lane_slot.py"), "release", slot, "--discard"], 300, cwd=str(MAIN_ROOT))
    lines = [x for x in (out or "no output").strip().splitlines() if x.strip()]
    saved = next((x for x in lines if "diff saved to" in x), "")
    return rc == 0, ((saved + "; ") if saved else "") + (lines[-1] if lines else "no output")


def real_commit_count(branch: str, cwd: str | None = None) -> int | None:
    """Commits on `branch` that origin/main lacks (the lane's work a requeue must not lose); None when git cannot say."""
    try:
        r = console_child.run_console(subprocess.run, ["git", "-C", cwd or str(MAIN_ROOT), "rev-list", "--count", f"origin/main..{branch}"],
                                      capture_output=True, text=True, timeout=30, stdin=subprocess.DEVNULL)
        return int(r.stdout.strip()) if r.returncode == 0 else None
    except (OSError, subprocess.SubprocessError, ValueError):
        return None


def lane_dead(b: dict, now: float, alive=None) -> bool:
    """A running lane is dead when its numeric pid is gone, or it never got one (`pid: starting`) within slot_lock.STARTING_GRACE_S.
    `manual`/blank (hand-started) is never judged dead here."""
    h = b["header"]
    pid = str(h.get("pid") or "").strip()
    if pid.isdigit():
        return not (alive or pid_alive)(int(pid))
    if pid == "starting":
        try:
            started = datetime.fromisoformat(h.get("started", "")).timestamp()
        except ValueError:
            started = b["path"].stat().st_mtime if b["path"].exists() else now
        return now - started >= slot_lock.STARTING_GRACE_S
    return False


def requeue_text(b: dict, note: str) -> str:
    """The brief as it was in ready/ (the 3 header lines move_brief added are dropped) with a `resume:` header line first."""
    lines = b["text"].splitlines(keepends=True)
    added = 0
    while added < 3 and lines and re.match(r"^(slot|pid|started):\s*\S", lines[0]):
        lines.pop(0)
        added += 1
    return f"resume: {note}\n" + "".join(lines)


def reap_zombie_lanes(q: Q, now: float, alive=None, release=None, count=None, slots=None) -> list[str]:
    """12-17: lanes 150 (pid dead since ~00:30), 163 and rebase-198 sat in queue/running with dead pids and no merge-queue line for hours; their
    claimed slots counted as live impl lanes, so nothing dispatched. Every pass: a lane whose pid is dead (ZOMBIE_GRACE_S after first seen) and
    that wrote no merge-queue line goes back to ready/ with a resume note naming its branch and its commit count (acquire checks an existing
    branch out at its own tip: no commit is lost), its slot lock record is cleared and its slot released (uncommitted bytes archived). One with a
    merge-queue line handed back but never moved its brief: it goes to done/. Each reap is a W135 line; one that sat > ZOMBIE_ALARM_S raises
    alarm lane_zombie. -> the W135 texts."""
    release = release or real_release_lane
    count = count or real_commit_count
    meta = load_meta(q)
    seen = dict(meta.get("zombie_seen") or {})
    texts, keep = [], {}
    queue_items = set()
    for e in merge_queue.entries(q.ops):
        queue_items.update(e.raw.split())
    for b in read_queue(q, q.running):
        if not lane_dead(b, now, alive):
            continue
        first = float(seen.get(b["name"], now))
        if now - first < ZOMBIE_GRACE_S:
            keep[b["name"]] = first
            continue
        h = b["header"]
        log = Path(os.environ.get("MC2_DISPATCH_LOGS", "D:/mc2-tmp/dispatch")) / f"{b['name']}.log"  # drive-path: ok
        try:
            quiet = min(first, log.stat().st_mtime)
        except OSError:
            quiet = first
        sat = now - quiet
        branch, slot = h.get("branch", ""), h.get("slot", "")
        if b["name"] in queue_items:
            dest = q.done
            how = "has a merge-queue line (handed back, brief never moved): brief -> done/"
        else:
            n = count(branch, str(Path("A:/Games") / slot) if slot_lock.slot_key(slot) else None) if branch else None  # drive-path: ok
            note = (f"dispatcher reaped this lane {hhmm(now)}: pid {h.get('pid') or '?'} dead, no merge-queue line. Branch {branch or '?'} holds "
                    f"{'?' if n is None else n} commit(s) over origin/main: CONTINUE from them (never reset or recreate the branch).")
            dest = q.ready
            how = f"brief back to READY with a resume note (branch {branch or '?'}, {'?' if n is None else n} commit(s))"
        try:
            dest.mkdir(parents=True, exist_ok=True)
            out = dest / b["path"].name
            out.write_text(requeue_text(b, note) if dest == q.ready else b["text"], encoding="utf-8")
            b["path"].unlink()
        except OSError as ex:
            texts.append(f"REAP FAILED {b['name']}: {ex}")
            w135(q, texts[-1], now)
            continue
        rel = "no slot"
        if slot_lock.slot_key(slot):
            slot_lock.clear(slot, ops=q.ops, branch=branch)
            try:
                ok, why = release(slot_lock.slot_key(slot))
            except Exception as ex:  # noqa: BLE001 -- a failed release is logged; the next pass's release_finished/gc retries
                ok, why = False, repr(ex)[:120]
            rel = f"slot {slot} {'released' if ok else 'release FAILED: ' + why[:120]}"
            if ok:
                for s in slots or []:
                    if s.get("slot") == slot_lock.slot_key(slot):
                        s.update(free=True, stale=False)
        elif slot:
            rel = f"pool root {slot} left to make_wt/gc"
        txt = f"REAPED zombie lane {b['name']}: pid {h.get('pid') or '?'} dead (sat {int(sat // 60)} min); {how}; {rel}"
        w135(q, txt, now)
        texts.append(txt)
        if sat > ZOMBIE_ALARM_S:
            slot_lock.alarm("lane_zombie", f"{b['name']} sat {int(sat // 60)} min in queue/running with a dead pid before the reap ({how})", ops=q.ops, now=now)
    if keep != seen:
        save_meta(q, zombie_seen=keep)
    return texts


def real_kill(pid: int) -> bool:
    """Kill one process tree by pid (taskkill /T /F). Only ever called with the merge session's own recorded pid."""
    live_hook("kill")
    rc, _ = run(["taskkill", "/PID", str(pid), "/T", "/F"], 60)
    return rc == 0


def real_in_main(sha: str) -> bool:
    """True when every commit of `sha` is already in origin/main (`git cherry origin/main <sha>`: all lines start with '-', or no output)."""
    rc, out = run(["git", "cherry", "origin/main", sha], 60, cwd=str(MAIN_ROOT))
    return rc == 0 and all(ln.startswith("-") for ln in out.splitlines() if ln.strip())


def reap_dead_merge(q: Q, now: float, pid: int, window: str, at: float, lease: dict, release, slots, in_main=None, record=None) -> str | None:
    """The dispatcher-started merge session DIED (pid gone or reused) without finishing: its CLAIMED(<window>) lines, its lease and its slot would stay
    stuck forever (12-15 merge-1215-102955: "no free slot", no new merge). Once the merge is older than MERGE_MAX_AGE_S or its pid has been seen dead for
    MERGE_DEAD_GRACE_S: lines already in origin/main (git cherry all '-') -> DONE, the rest -> READY `(merge died unpushed)`; lease (when it still
    names this window), heartbeat and slot freed; W135 line. Never kills anything. -> the W135 text, None while waiting out the grace."""
    in_main = in_main or real_in_main
    meta = record if record is not None else load_meta(q)
    if meta.get("merge_dead_window") != window:
        save_meta(q, merge_dead_window=window, merge_dead_at=now)   # first pass that saw it dead
        dead_since = now
    else:
        dead_since = meta.get("merge_dead_at", now)
    run_done = meta.get("merge_mode") == "run" and not any(e.state == "CLAIMED" and e.detail == window for e in merge_queue.entries(q.ops))
    if not run_done and now - at <= MERGE_MAX_AGE_S and now - dead_since < MERGE_DEAD_GRACE_S:
        return None
    if record is None:
        save_meta(q, merge_expired=window)
    back, landed = [], []
    for e in merge_queue.entries(q.ops):
        if e.state == "CLAIMED" and e.detail == window:
            spec = [f"{e.item}:{e.sha}"]
            try:
                merged = bool(e.sha) and in_main(e.sha)
            except Exception:   # noqa: BLE001  unknown = not provably landed: back to READY
                merged = False
            if merged:
                if merge_queue.transition(q.ops, ("CLAIMED",), f"DONE({e.sha[:12]})", spec, suffix="(merge died; already in origin/main)"):
                    landed.append(e.item)
            elif merge_queue.transition(q.ops, ("CLAIMED",), "READY", spec, suffix=MERGE_DIED_NOTE):
                back.append(e.item)
    if lease.get("session") and (lease.get("window") == window or lease.get("pid") == pid):
        merge_lease.release(str(q.ops), lease["session"])
    try:
        (q.state / "hb" / window).unlink()
    except OSError:
        pass
    for s in slots or []:
        if not s.get("free") and window in f"{s.get('claim', '')} {s.get('branch', '')}" and not post_push_holds(q, window):
            release_slot(q, s, now, release)
    if back and meta.get("merge_mode") == "run" and meta.get("merge_window") == window:
        flag_agent(q, window, f"merge_run {window} died holding {len(back)} line(s)", now)
    txt = (f"MERGE DIED {window} pid {pid} gone (dead {int((now - dead_since) // 60)} min, merge age {int((now - at) // 60)} min): {len(back)} CLAIMED line(s) back to READY "
           f"{MERGE_DIED_NOTE} ({', '.join(back) or 'none'}), {len(landed)} already in origin/main -> DONE ({', '.join(landed) or 'none'}); lease cleared; slot release checked; starting a fresh merge")
    fz = merge_queue.orphan_frozen(q.ops, window, in_main, len(back))
    if fz:
        txt += f"; frozen stack {fz['branch']}@{fz['sha'][:12]} kept for the next merge to gate as-is"
    w135(q, txt, now)
    return txt


def _merge_finished(q: Q, window: str) -> bool:
    """True when the window's heartbeat file is gone (`lanes.py hb <w> done` removes it) and no CLAIMED(<window>) line is left in the queue."""
    if (q.state / "hb" / window).exists():
        return False
    return not any(e.state == "CLAIMED" and e.detail == window for e in merge_queue.entries(q.ops))


def kill_failed(q: Q, now: float, pid: int, window: str, what: str) -> str:
    """Astra #124: the merge's pid may still be working, so it keeps its ownership: no merge_expired mark, CLAIMED lines, lease, heartbeat and slot stay,
    and the next pass retries the kill. One W135 line per window (the retry runs every pass)."""
    txt = f"{what} {window} pid {pid}: kill FAILED; lease, CLAIMED lines and slot kept (ownership never revoked from a live process); retrying next pass"
    if load_meta(q).get("merge_kill_failed") != window:
        save_meta(q, merge_kill_failed=window)
        w135(q, txt, now)
    return txt


def expire_merge(q: Q, now: float, alive=pid_alive, kill=None, release=None, slots: list[dict] | None = None, in_main=None) -> str | None:
    """Merge time cap (owner 12-15): the dispatcher-started merge session recorded in state/dispatch.json (merge_pid/merge_at) that is older than
    MERGE_MAX_AGE_S while alive AND still holding the merge lease under that same pid (never a reused pid) is killed (its own process tree), its
    CLAIMED lines go back to READY with `(merge timeout 45m)`, its lease, heartbeat and slot are freed and a W135 line is written; the same pass then
    starts a fresh merge. -> the W135 text, or None when nothing expired."""
    kill, release = kill or real_kill, release or real_release
    meta = load_meta(q)
    remaining = []
    for old in meta.get("merge_prev", []):
        old_pid, old_window, old_at = old.get("merge_pid"), old.get("merge_window"), old.get("merge_at")
        if isinstance(old_pid, int) and old_window and not alive(old_pid) and not any(e.state == "CLAIMED" and e.detail == old_window for e in merge_queue.entries(q.ops)):
            continue   # dead and holds no lines: nothing to reap (its slot goes via finished_merge_slots)
        if isinstance(old_pid, int) and old_window and isinstance(old_at, (int, float)) and not alive(old_pid):
            old.setdefault("merge_dead_window", old_window)
            old.setdefault("merge_dead_at", now)
            if reap_dead_merge(q, now, old_pid, old_window, old_at, merge_lease.read(str(q.ops)) or {}, release, slots, in_main, record=old):
                continue
        remaining.append(old)
    if remaining or meta.get("merge_prev"):
        save_meta(q, merge_prev=remaining)
    pid, window, at = meta.get("merge_pid"), meta.get("merge_window"), meta.get("merge_at")
    if not (isinstance(pid, int) and isinstance(at, (int, float)) and window) or meta.get("merge_expired") == window:
        return None
    lease = merge_lease.read(str(q.ops)) or {}   # raw read: an over-age lease is "hung, fenced" for held() but is exactly the one to kill
    lease_ours = lease.get("pid") == pid and (lease.get("pid_start") is None or merge_lease.pid_start(pid) == lease["pid_start"])
    if not alive(pid) or (lease.get("pid") == pid and not lease_ours):   # pid gone, or reused by another process (start time differs)
        return reap_dead_merge(q, now, pid, window, at, lease, release, slots, in_main)
    in_main = in_main or real_in_main
    if lease_ours and now - at > MERGE_FINISH_MIN_AGE_S and _merge_finished(q, window):
        # `hb done` + no CLAIMED line left: the merge is over, only its claude -p process lingers (082817 idled 21 min with READY work waiting).
        # Grace first (post-push bookkeeping may still be writing), then kill its OWN pid tree and free lease + slot so the next window starts in this pass.
        if meta.get("merge_fin_window") != window:
            save_meta(q, merge_fin_window=window, merge_fin_at=now)
            return None
        if now - meta.get("merge_fin_at", now) < MERGE_FINISH_GRACE_S:
            return None
        if not kill(pid):
            return kill_failed(q, now, pid, window, "MERGE FINISHED (lingering)")
        save_meta(q, merge_expired=window)
        merge_queue.orphan_frozen(q.ops, window, in_main, 0)
        if lease.get("session"):
            merge_lease.release(str(q.ops), lease["session"])
        for s in slots or []:
            if not s.get("free") and window in f"{s.get('claim', '')} {s.get('branch', '')}" and not post_push_holds(q, window):
                release_slot(q, s, now, release)
        txt = f"MERGE FINISHED {window} pid {pid} (hb done, no CLAIMED lines) but the process lingered {int((now - meta.get('merge_fin_at', now)) // 60)} min: killed; lease cleared; slot release checked; starting a fresh merge"
        w135(q, txt, now)
        return txt
    if now - at <= MERGE_MAX_AGE_S or not lease_ours:
        return None   # alive and young, or the pid is not provably ours (reused)
    if not any(e.state == "CLAIMED" and e.detail == window for e in merge_queue.entries(q.ops)):
        # every line of this window is already flipped (its push landed): finished, not a timeout; never kill its post-push work
        save_meta(q, merge_expired=window)
        merge_queue.orphan_frozen(q.ops, window, in_main, 0)
        if lease.get("session"):
            merge_lease.release(str(q.ops), lease["session"])
        try:
            (q.state / "hb" / window).unlink()
        except OSError:
            pass
        for s in slots or []:
            if not s.get("free") and window in f"{s.get('claim', '')} {s.get('branch', '')}" and not post_push_holds(q, window):
                release_slot(q, s, now, release)
        txt = f"MERGE FINISHED {window} pid {pid} past {MERGE_MAX_AGE_S // 60} min but holds no CLAIMED lines (push landed): not killed, not a timeout; lease cleared; slot release checked; starting a fresh merge"
        w135(q, txt, now)
        return txt
    if not kill(pid):
        return kill_failed(q, now, pid, window, "MERGE TIMEOUT")
    save_meta(q, merge_expired=window)
    back, back_specs = [], []
    for e in merge_queue.entries(q.ops):
        if e.state == "CLAIMED" and e.detail == window:
            if merge_queue.transition(q.ops, ("CLAIMED",), "READY", [f"{e.item}:{e.sha}"], suffix=MERGE_TIMEOUT_NOTE):
                back.append(e.item)
                back_specs.append(f"{e.item}:{e.sha}")
    if back_specs and meta.get("merge_mode") == "agent":
        note_agent_timeout(q, back_specs)   # an agent merge never gets these tips again
    if lease.get("session"):
        merge_lease.release(str(q.ops), lease["session"])
    try:
        (q.state / "hb" / window).unlink()
    except OSError:
        pass
    for s in slots or []:
        if not s.get("free") and window in f"{s.get('claim', '')} {s.get('branch', '')}" and not post_push_holds(q, window):
            release_slot(q, s, now, release)
    if back and meta.get("merge_mode") == "run":
        flag_agent(q, window, f"merge_run {window} timed out holding {len(back)} line(s)", now)
    txt = f"MERGE TIMEOUT {window} pid {pid} older than {MERGE_MAX_AGE_S // 60} min: killed; {len(back)} CLAIMED line(s) back to READY {MERGE_TIMEOUT_NOTE} ({', '.join(back) or 'none'}); starting a fresh merge"
    fz = merge_queue.orphan_frozen(q.ops, window, in_main, len(back))
    if fz:
        txt += f"; frozen stack {fz['branch']}@{fz['sha'][:12]} kept for the next merge to gate as-is"
    w135(q, txt, now)
    return txt


def do_merge_launch(q: Q, now: float, claim=None, start=None, release=None) -> tuple[bool, str]:
    claim, start, release = claim or real_claim, start or real_start, release or real_release
    window = "merge-" + datetime.fromtimestamp(now).strftime("%m%d-%H%M%S")   # seconds: two launches in one minute never share a window name
    if disk_floor_until(q, now) is not None:
        return None, f"{DISK_FLOOR_SKIP}: memo active, {window} waits"
    got, lease = merge_lease.acquire(str(q.ops), window, now=now)   # BEFORE the slot claim (up to 15 min): a second pass must see this one
    if not got:
        return False, f"merge lease held by {lease.get('window') or lease.get('session')}: not launching a second merge"
    ok, slot_path = claim("claude/" + window)
    if not ok and DISK_FLOOR in (slot_path or ""):
        merge_lease.release(str(q.ops), lease["session"])
        return note_disk_floor(q, window, slot_path, now)
    if not ok:
        merge_lease.release(str(q.ops), lease["session"])
        q.refused.write_text(f"claim failed for {window}: {slot_path}\n", encoding="utf-8")
        w135(q, f"REFUSED {window}: slot claim failed: {slot_path[:120]}", now)
        return False, f"merge claim failed: {slot_path}"
    try:   # belt and braces over lane_slot acquire: a merge in a lane slot or on a live lane's slot is refused before anything runs there
        slot_lock.designation_check(slot_path, "claude/" + window, "merge launch", ops=q.ops, now=now)
        slot_lock.check(slot_path, "claude/" + window, "merge launch", ops=q.ops, now=now)
    except slot_lock.SlotLocked as ex:
        merge_lease.release(str(q.ops), lease["session"])
        w135(q, f"REFUSED {window}: {ex}", now)
        return False, str(ex)
    slot_lock.write(slot_path, "merge", "claude/" + window, brief=window, pid="starting", ops=q.ops, now=now)
    exe = shutil.which("claude") or "claude"
    pm = os.environ.get("MC2_DISPATCH_PERMISSION_MODE") or "auto"
    scratch = Path(os.environ.get("MC2_DISPATCH_LOGS", "D:/mc2-tmp/dispatch"))  # drive-path: ok
    mode, why = merge_mode(q)
    specs, timedout = None, agent_timedout(q)
    if mode == "agent":
        specs = agent_specs(q)
        if not specs and why.startswith("merge_run fell back"):   # every READY tip already timed out in an agent merge: merge_run (bounded) takes them
            consume_fallback(q)
            mode, why = "run", "agent fallback dropped: every READY tip already timed out in an agent merge"
    if mode == "run":   # deterministic runner from the tool tree; the stack is built in the slot it is given
        argv = [sys.executable, str(MAIN_ROOT / "tools" / "ops" / "merge_run.py"), "--window", window, "--repo", slot_path, "--ops-dir", str(q.ops)]
    else:
        argv = [exe, "-p", "--model", "sonnet", "--permission-mode", pm, "--agent", "mc2-merge",
                merge_prompt(window, q.ops, specs=specs or None, timedout=timedout) + (f" FALLBACK FROM merge_run ({why[:300]}): resolve that first (a conflicting tip: rebase it by understanding both sides)." if why else "")]
    try:
        pid = start(argv, slot_path, scratch / f"{window}.log")
    except OSError as ex:
        release_slot(q, {"slot": Path(slot_path).name}, now, release)   # the failed launch must not strand the slot or the lease
        merge_lease.release(str(q.ops), lease["session"])
        q.refused.write_text(f"merge launch failed: {ex}\n", encoding="utf-8")
        w135(q, f"REFUSED {window}: launch failed: {str(ex)[:120]}; slot release checked", now)
        return False, f"merge launch failed: {ex}"
    merge_lease.handoff(str(q.ops), lease["session"], pid, window, now)
    slot_lock.write(slot_path, "merge", "claude/" + window, brief=window, pid=pid, ops=q.ops, now=now)
    if mode == "agent" and why.startswith("merge_run fell back"):
        consume_fallback(q)
    hbd = q.state / "hb"
    hbd.mkdir(parents=True, exist_ok=True)   # first heartbeat from the dispatcher: a second pass cannot double-launch before the agent writes its own
    (hbd / window).write_text(json.dumps({"at": datetime.fromtimestamp(now).astimezone().isoformat(), "note": "launched by dispatch"}), encoding="utf-8")
    previous = load_meta(q)
    history = previous.get("merge_prev", [])
    if previous.get("merge_window") and previous.get("merge_expired") != previous.get("merge_window"):
        history = (history + [{k: previous.get(k) for k in ("merge_pid", "merge_window", "merge_at", "merge_mode")}])[-5:]
    save_meta(q, merge_pid=pid, merge_window=window, merge_at=now, merge_mode=mode, merge_prev=history)
    with q.w135.open("ab") as f:
        f.write(f"{hhmm(now)} MERGE LAUNCHED {window} slot {Path(slot_path).name} pid {pid} mode={mode} (auto-start: READY waiting, no live merge{'; ' + why[:120] if why else ''})\n".encode("utf-8"))
    return True, f"launched {window} in {Path(slot_path).name} pid {pid}"


# ------------------------------------------------------------------------------------------------------------- actions
def w135(q: Q, text: str, now=None):
    q.w135.parent.mkdir(parents=True, exist_ok=True)
    with q.w135.open("ab") as f:
        f.write(f"{hhmm(now)} DISPATCH {text}\n".encode("utf-8"))


def write_wake(q: Q, d: dict):
    b = d["brief"]
    q.state.mkdir(parents=True, exist_ok=True)
    q.wake.write_text(f"!SLOT FREE + READY: {b['path'].as_posix()} (free {','.join(d['free'])}; class {b['class']}; branch {b['header'].get('branch')}). "
                      f"Launch it (lane_slot acquire, Agent), then `py -3 tools/ops/dispatch.py started {b['name']} --slot slotNN`.\n", encoding="utf-8")


def load_meta(q: Q) -> dict:
    try:
        m = json.loads(q.meta.read_text(encoding="utf-8"))
        return m if isinstance(m, dict) else {}
    except (OSError, ValueError):
        return {}


def save_meta(q: Q, **kv) -> None:
    q.state.mkdir(parents=True, exist_ok=True)
    q.meta.write_text(json.dumps({**load_meta(q), **kv}), encoding="utf-8")


def skip_note(q: Q, d: dict, have_ready: bool, now=None) -> tuple[bool | None, str]:
    """A silent stall (12-13: the service never reached the dispatcher for a day, and idle looked the same as broken) must be visible: when briefs
    wait and the pass is idle for any reason other than 'no launchable READY brief' (AWAIT/DRAFT/LOOK are normal), report the reason ONCE per change.
    -> (None, '') when nothing is new, else (True, 'skipped: <why>')."""
    why = d["why"]
    gated = [x for x in d["skipped"] if not re.search(r": (status=|LOOK/owner|no branch|unknown class)", x)]   # WIP / RED / merge-inventory holds
    if not have_ready or (why.startswith("no launchable READY brief") and not gated):
        reason = ""
    elif why.startswith("no launchable READY brief"):
        reason = "; ".join(gated)
    else:
        reason = why
    if load_meta(q).get("skip", "") == reason:
        return None, ""
    save_meta(q, skip=reason)
    if not reason:
        return None, ""
    w135(q, f"SKIPPED: {reason}", now)
    return True, f"skipped: {reason}"


def move_brief(q: Q, b: dict, dest: Path, extra: dict | None = None) -> Path:
    dest.mkdir(parents=True, exist_ok=True)
    text = "".join(f"{k}: {v}\n" for k, v in (extra or {}).items()) + b["text"]
    out = dest / b["path"].name
    out.write_text(text, encoding="utf-8")
    try:
        b["path"].unlink()
    except OSError:
        if b["path"].exists():   # never leave the brief in two queues
            out.unlink(missing_ok=True)
        raise
    return out


def branch_base_args(branch: str, runner=None) -> list[str]:
    """--base args for lane_slot acquire. A branch that already exists (local: lane_slot checks it out at its own tip, so no --base, which
    would be refused when it differs from origin/main; origin only: --base origin/<branch> creates the local branch at that tip) keeps its
    commits. Only a brand-new branch is cut from origin/main. Never --reset-branch."""
    runner = runner or run
    if runner(["git", "rev-parse", "--verify", "-q", f"refs/heads/{branch}"], 60, cwd=str(MAIN_ROOT))[0] == 0:
        return []
    if runner(["git", "rev-parse", "--verify", "-q", f"refs/remotes/origin/{branch}"], 60, cwd=str(MAIN_ROOT))[0] == 0:
        return ["--base", f"origin/{branch}"]
    return ["--base", "origin/main"]


def real_claim(branch: str) -> tuple[bool, str]:
    live_hook("claim")
    rc, out = run(PY + [str(MAIN_ROOT / "tools" / "lane_slot.py"), "acquire", "--branch", branch, *branch_base_args(branch), "--no-warm"], CLASS_LIMITS["integration" if "/merge-" in branch else "impl"]["claim_s"], cwd=str(MAIN_ROOT))
    lines = [x.strip() for x in (out or "").splitlines() if x.strip()]
    return rc == 0 and bool(lines), (lines[-1] if lines else (out or "no output")[-160:])


def real_claim_pool(branch: str, name: str = "") -> tuple[bool, str]:
    """A pool worktree (D:/mc2-tmp/wt-pool-NN) for a farm-host lane: its builds and games run on the laptop or Mac, so it takes no PC slot."""
    live_hook("claim_pool")
    name = name or branch.split("/")[-1]
    rc, out = run(PY + [str(MAIN_ROOT / "tools" / "make_wt.py"), "claim", "--name", name, "--branch", branch, *branch_base_args(branch)], CLASS_LIMITS["impl"]["claim_s"], cwd=str(MAIN_ROOT))
    lines = [x.strip() for x in (out or "").splitlines() if x.strip()]
    return rc == 0 and bool(lines), (lines[-1] if lines else (out or "no output")[-160:])


def real_start(argv: list[str], cwd: str, log: Path) -> int:
    live_hook("start")
    from smoke_lib import drive_guard   # DriveRefused is an OSError: the callers' launch-failed path releases the slot and writes DISPATCH-REFUSED
    drive_guard.check(log.parent, drive_guard.FAST)
    log.parent.mkdir(parents=True, exist_ok=True)
    with log.open("ab") as lf:
        p = subprocess.Popen(argv, cwd=cwd, env=console_child.scratch_env(), stdin=subprocess.DEVNULL, stdout=lf, stderr=subprocess.STDOUT,  # background-launch: allow headless claude lane, no window, no focus; never the game
                             creationflags=NT_FLAGS if os.name == "nt" else 0)  # background-launch: allow headless claude lane, no window, no focus; not the game
    return p.pid


def lane_prompt(run_path: Path, branch: str, name: str) -> str:
    """The headless lane's only instruction. A `claude -p` lane has no parent to read its final report, so the hand-back step is spelled out here: lanes 11, 84 and
    90 (12-13) committed locally and exited with no READY line, and nothing in their briefs or lane-rules.md told them to write one (root cause, merge-1213h)."""
    return (f"Your lane brief is the file {run_path.as_posix()}. Read it fully, then execute it exactly; follow lane-rules.md in the ops dir. "
            f"HAND-BACK (mandatory, whatever the brief says; nobody reads your final message): commit by explicit path on branch {branch} (never push, never open a PR), "
            f"then append exactly one line to {(run_path.parent.parent.parent / 'merge-queue.txt').as_posix()} "
            f"(`py -3 {(MAIN_ROOT / 'tools/ops/merge_queue.py').as_posix()} ready --wt . --summary \"<summary; proofs as ABSOLUTE log path + [sha, MEASURED|ESTIMATE|NOT RUN]>\" {name}` "
            f"after `py -3 tools/pc_run.py -- lint contracts unit` PASSED at your final commit; it takes the sha from HEAD, refuses a dirty tree, writes NO-OP for a branch with no commits, "
            f"HOLD-OWNER-LOOK for a look or NOT FOR MAIN brief, else READY, and moves your brief to done/), release your slot, and end with the report. "
            f"A lane that exits without that line is treated as failed. If the brief says push, ignore it: commit locally, never push. "
            f"STEP 0: confirm the change is not already on origin/main (cite sha + file:line); if it is, `merge_queue.py ready --kind NO-OP` and stop. "
            f"Jobs that may run over 8 min (contracts, deploy_payload, merge_gate): `py -3 tools/detached_job.py start ...`, then `detached_job.py wait NAME --timeout 540`, repeated. "
            f"DON'T use Bash run_in_background for them.")


def _os_lock(path: Path):
    """Non-blocking exclusive OS lock on `path` (created if absent). -> fd, or None when another live process holds it."""
    try:
        fd = os.open(str(path), os.O_CREAT | os.O_RDWR)
    except OSError:
        return None
    try:
        if os.name == "nt":
            import msvcrt  # noqa: PLC0415
            msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
        else:
            import fcntl  # noqa: PLC0415
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        os.close(fd)
        return None
    return fd


def _os_unlock(fd: int) -> None:
    try:
        os.close(fd)   # closing releases the lock
    except OSError:
        pass


def _reclaim_stale_pass_lock(q: Q, path: Path, now: float) -> bool:
    """Remove a dead/unreadable dispatch.pass.lock. False when a live owner holds it or another contender is reclaiming.
    Reclaim is serialized by an OS-held lock on the .reclaim file and the lock is re-read under it, so a lock replaced by a live owner after our
    first read is never taken (rename-by-name could steal that replacement)."""
    mutex = path.with_name(path.name + ".reclaim")
    mfd = _os_lock(mutex)   # OS-held byte lock: released by the OS when the holder dies, so there is no staleness check to race (review facdaf8b91)
    if mfd is None:
        return False
    try:
        try:
            d = json.loads(path.read_text(encoding="utf-8"))
        except FileNotFoundError:
            return True
        except (OSError, ValueError):
            d = None
            try:   # a creator may still be writing its pid: only an old unreadable lock is dead
                if time.time() - path.stat().st_mtime < 30:
                    return False
            except OSError:
                pass
        if isinstance(d, dict) and not merge_lease.stale_reason(d, str(q.ops), now):
            return False
        try:
            path.unlink()
        except FileNotFoundError:
            pass
        except OSError:
            return False
        return True
    finally:
        _os_unlock(mfd)   # the mutex file is never deleted: unlinking is what let a contender steal a replacement


def take_pass_lock(q: Q, now: float) -> dict | None:
    """Exclusive dispatch.pass.lock around the launch branch (two passes must not launch one brief twice). None when a live pass holds it."""
    path = q.state / "dispatch.pass.lock"
    q.state.mkdir(parents=True, exist_ok=True)
    pid = os.getpid()
    mine = {"pid": pid, "pid_start": merge_lease.pid_start(pid), "at": now, "session": uuid.uuid4().hex[:12]}
    for _ in range(3):
        try:
            fd = os.open(str(path), os.O_CREAT | os.O_EXCL | os.O_WRONLY)
        except FileExistsError:
            if not _reclaim_stale_pass_lock(q, path, now):
                return None
            continue
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(mine, f)
        return mine
    return None


def release_pass_lock(q: Q, mine: dict) -> None:
    path = q.state / "dispatch.pass.lock"
    try:
        if json.loads(path.read_text(encoding="utf-8")).get("session") == mine["session"]:
            path.unlink()
    except (OSError, ValueError):
        pass


BRANCH_CLAIMED = re.compile(r"which another lane claims|is already checked out at|is already used by worktree")
# 12-17 17:10: a farm lane's pool claim hit "all 4 pool roots are busy" (tools/make_wt.py) and wrote DISPATCH-REFUSED, which idles merges
# too (decide_merge): a pushed main sat with READY tips and no merge. A full pool is capacity, not a fault: memo the brief's branch, no refusal.
POOL_BUSY = re.compile(r"claim: all [0-9]+ pool roots are busy\b")
BRANCH_BUSY_S = 10 * 60   # a branch seen claimed is not retried for this long (each retry is a slow acquire)


def busy_branches(q: Q, now: float) -> dict:
    return {k: v.get("by", "?") for k, v in load_meta(q).get("branch_busy", {}).items() if isinstance(v, dict) and v.get("until", 0) > now}


# ------------------------------------------------------------------------------------------------------------- serial-branch hand-off
STRANDED_ALARM = "lane_branch_stranded"


def real_git(wt: str, args: list[str], timeout: int = 120) -> tuple[int | None, str]:
    """`git -C wt args`. A test never reaches it (live_hook); a mutation of a live tree from a test is refused (slot_lock)."""
    live_hook(f"git {' '.join(args[:2])}")
    slot_lock.refuse_live_from_test(wt, args, "handoff")
    return run(["git", "-C", wt, *args], timeout)


def branch_holder(branch: str, git) -> tuple[str | None, str]:
    """-> (worktree path that has `branch` checked out | None, error text)."""
    rc, out = git(str(MAIN_ROOT), ["worktree", "list", "--porcelain"], 60)
    if rc != 0:
        return None, f"git worktree list failed: {(out or '').strip()[-120:]}"
    path = None
    for ln in (out or "").splitlines():
        if ln.startswith("worktree "):
            path = ln[9:].strip()
        elif ln.strip() == f"branch refs/heads/{branch}" and path:
            return path, ""
    return None, ""


def handoff_branch(q: Q, branch: str, now: float, git=None, why: str = "") -> tuple[bool | None, str]:
    """12-17 12:52-13:31: MC1 lane 163 finished on the shared chain branch claude/mc1-port with 6 commits unpushed and the branch still checked
    out in D:/mc2-tmp/wt-pool-01, so 164 (same branch, `after: 163`) was skipped 40 min as "branch claimed" while the branch_busy memo renewed.
    When a READY brief names `branch` and no running lane does, the finished lane's tree that holds it (a pool root or mc2-slotNN) is handed
    off: push the branch to origin if it is ahead (never force), detach the tree (clean trees only), drop the branch_busy memo, one W135 line.
    A dirty tree or a failed push/detach raises alarm lane_branch_stranded naming the worktree and changes nothing.
    -> (True, text) handed off / branch free, (False, text) stranded or not ours to touch, (None, text) nothing to do."""
    git = git or real_git
    if not any(b["header"].get("branch") == branch for b in read_queue(q, q.ready)):
        return None, f"no READY brief names {branch}"
    running = read_queue(q, q.running)
    live = next((b["name"] for b in running if b["header"].get("branch") == branch), None)
    if live:
        return None, f"{branch} held by running lane {live}"
    wt, err = branch_holder(branch, git)
    if err:
        return False, err
    if wt and not (is_pool_root(wt) or slot_lock.slot_key(wt)):
        return False, f"{branch} is checked out in {wt}, not a lane tree: left alone"
    if wt and any(Path(wt).name == str(b["header"].get("slot") or "") for b in running):
        return None, f"{wt} belongs to a running lane"

    def stranded(what: str) -> tuple[bool, str]:
        txt = f"{branch} stranded in {wt}: {what}; nothing changed ({why or 'hand-off'})"
        slot_lock.alarm(STRANDED_ALARM, txt, ops=q.ops, now=now)
        return False, txt

    did = []
    if wt:
        rc, out = git(wt, ["status", "--porcelain", "--untracked-files=no"], 60)
        if rc != 0:
            return stranded(f"git status failed: {(out or '').strip()[-120:]}")
        if (out or "").strip():
            return stranded(f"dirty tree ({len(out.strip().splitlines())} tracked files modified)")
        rc, head = git(wt, ["rev-parse", "HEAD"], 60)
        head = (head or "").strip()
        rc_o, old = git(wt, ["rev-parse", "--verify", "-q", f"refs/remotes/origin/{branch}"], 60)
        old = (old or "").strip() if rc_o == 0 else ""
        rc_n, n = git(wt, ["rev-list", "--count", f"{old}..HEAD"], 60) if old else (0, "?")
        n = (n or "").strip()
        if not old or rc_n != 0 or n != "0":
            rc, out = git(wt, ["push", "origin", f"refs/heads/{branch}:refs/heads/{branch}"], 300)
            if rc != 0:
                return stranded(f"push failed: {(out or '').strip()[-160:]}")
            did.append(f"pushed origin {branch} {old[:10] or '(new)'}..{head[:10]} ({n} commit(s))")
        else:
            did.append(f"origin {branch} already at {old[:10]}")
        rc, out = git(wt, ["checkout", "--detach"], 120)
        if rc != 0:
            return stranded(f"detach failed: {(out or '').strip()[-160:]}")
        did.append(f"{wt} detached at {head[:10]}")
    memo = dict(load_meta(q).get("branch_busy") or {})
    if memo.pop(branch, None) is not None:
        save_meta(q, branch_busy=memo)
        did.append("branch_busy memo dropped")
    if not did:
        return True, f"{branch} free"
    nxt = ",".join(b["name"] for b in read_queue(q, q.ready) if b["header"].get("branch") == branch)
    txt = f"HANDOFF {branch} ({why or 'finished lane'}): {'; '.join(did)}; next {nxt}"
    w135(q, txt, now)
    return True, txt


DISK_FLOOR = "acquire: DISK-FLOOR"   # tools/lane_slot.py DISK_FLOOR_PREFIX: a drive under its acquire floor (wait for gc, never a refusal)
DISK_FLOOR_S = 10 * 60
DISK_FLOOR_SKIP = "disk floor"


def disk_floor_until(q: Q, now: float) -> dict | None:
    m = load_meta(q).get("disk_floor")
    return m if isinstance(m, dict) and m.get("until", 0) > now else None


def note_disk_floor(q: Q, name: str, why: str, now: float) -> tuple[None, str]:
    """Brief 190: a claim refused by a disk floor skips the launch and memos it for DISK_FLOOR_S (the watchdog's install gc frees the drive);
    it never writes DISPATCH-REFUSED (12-17 04:29: one floor refusal stopped every lane AND merge until someone deleted the file).
    One W135 line per memo period, not per pass."""
    m = re.search(r"DISK-FLOOR\s+([A-Za-z]:)", why or "")
    drive = m[1].upper() if m else "?"
    if disk_floor_until(q, now) is None:
        w135(q, f"SKIPPED {name}: {drive} under floor ({(why or '')[:140]}); retry after {DISK_FLOOR_S // 60} min, no refusal", now)
    save_meta(q, disk_floor={"until": now + DISK_FLOOR_S, "drive": drive, "by": name})
    return None, f"{DISK_FLOOR_SKIP}: skipped {name} ({drive} under floor)"


def do_launch(q: Q, d: dict, now: float, claim=real_claim, start=real_start, claim_pool=real_claim_pool, git=None) -> tuple[bool, str]:
    b = d["brief"]
    h = b["header"]
    q.state.mkdir(parents=True, exist_ok=True)
    if disk_floor_until(q, now) is not None:
        return None, f"{DISK_FLOOR_SKIP}: memo active, {b['name']} waits"
    ok, slot_path = (claim_pool(h["branch"], b["name"]) if farm_host(b) else claim(h["branch"]))
    if not ok and BRANCH_CLAIMED.search(slot_path or ""):   # 12-17 incident: a FINISHED lane's tree kept the chain branch: hand it off, claim once more
        hok, _ = handoff_branch(q, h["branch"], now, git, why=f"{b['name']} found it claimed")
        if hok:
            ok, slot_path = (claim_pool(h["branch"], b["name"]) if farm_host(b) else claim(h["branch"]))
    if not ok and DISK_FLOOR in (slot_path or ""):
        return note_disk_floor(q, b["name"], slot_path, now)
    pool_full = not ok and POOL_BUSY.search(slot_path or "")
    if not ok and (pool_full or BRANCH_CLAIMED.search(slot_path or "")):   # wait, never a refusal (each blocked ALL dispatch AND merges 12-17)
        m = re.search(r"checked out (?:in|at) '?([^\s',]+)", slot_path)
        by = "pool full" if pool_full else (m[1] if m else "?")
        memo = {k: v for k, v in load_meta(q).get("branch_busy", {}).items() if isinstance(v, dict) and v.get("until", 0) > now}
        memo[h["branch"]] = {"until": now + BRANCH_BUSY_S, "by": by}
        save_meta(q, branch_busy=memo)
        if pool_full:
            w135(q, f"SKIPPED {b['name']}: all pool roots busy; waits {BRANCH_BUSY_S // 60} min, no refusal", now)
            return None, f"skipped {b['name']}: pool full"
        w135(q, f"SKIPPED {b['name']}: branch {h['branch']} claimed by another lane ({by}); waits, no refusal", now)
        return None, f"skipped {b['name']}: branch claimed"
    if not ok:
        q.refused.write_text(f"claim failed for {b['name']}: {slot_path}\n", encoding="utf-8")
        w135(q, f"REFUSED {b['name']}: slot claim failed: {slot_path[:120]}", now)
        return False, f"claim failed: {slot_path}"
    model = h.get("model") or "sonnet"
    pm = h.get("permission-mode") or os.environ.get("MC2_DISPATCH_PERMISSION_MODE") or "auto"
    exe = shutil.which("claude") or "claude"
    scratch = Path(os.environ.get("MC2_DISPATCH_LOGS", "D:/mc2-tmp/dispatch"))  # drive-path: ok
    started = datetime.fromtimestamp(now).isoformat(timespec="seconds")
    if not farm_host(b):   # the slot's lock record names this lane from before its brief moves until it finishes (scripts/slot_lock.py)
        slot_lock.write(slot_path, "lane", h["branch"], brief=b["name"], pid="starting", ops=q.ops, now=now)
    try:
        run_path = move_brief(q, b, q.running, {"slot": Path(slot_path).name, "pid": "starting", "started": started})   # the lane reads it from here
    except OSError as ex:
        q.refused.write_text(f"brief move failed for {b['name']}: {ex}\n", encoding="utf-8")
        w135(q, f"REFUSED {b['name']}: brief move failed: {str(ex)[:120]}; slot {slot_path} claimed, release it", now)
        return False, "brief move failed"
    prompt = lane_prompt(run_path, h["branch"], b["name"])
    try:
        pid = start([exe, "-p", "--model", model, "--permission-mode", pm, prompt], slot_path, scratch / f"{b['name']}.log")
    except OSError as ex:
        run_path.replace(q.ready / run_path.name)
        q.refused.write_text(f"launch failed for {b['name']}: {ex}\n", encoding="utf-8")
        w135(q, f"REFUSED {b['name']}: launch failed: {str(ex)[:120]}; slot {slot_path} claimed, release it", now)
        return False, f"launch failed: {ex}"
    run_path.write_text(run_path.read_text(encoding="utf-8").replace("pid: starting", f"pid: {pid}", 1), encoding="utf-8")
    if not farm_host(b):
        slot_lock.write(slot_path, "lane", h["branch"], brief=b["name"], pid=pid, ops=q.ops, now=now)
    w135(q, f"LAUNCHED {b['name']} slot {Path(slot_path).name} pid {pid} model {model} pm {pm}" + (f" ({d['why'][:200]})" if d.get("why") else ""), now)
    return True, f"launched {b['name']} in {Path(slot_path).name} pid {pid}"


def merge_step(q: Q, mode: str, now: float, slots, alive, claim, start, logged_in, trigger, blocked: bool = False, kill=None, release=None, in_main=None):
    """Auto-start merge pass (before lane dispatch; the merge is the integration slot, never held by lane WIP). -> a step() result when it acted, else None.
    A RED/UNVERIFIED main (`blocked`) admits only recovery READY lines."""
    if mode in ("launch", "auto"):   # dry and wake are observational: never kill, requeue or free a merge (Astra #123)
        expire_merge(q, now, alive, kill, release, slots, in_main)   # marks the expired merge's slot free in `slots`
    open_seen = track_ready(q, merge_ready_lines(q, blocked), now)
    meta = load_meta(q)
    pid = meta.get("merge_pid")
    live = bool(isinstance(pid, int) and alive(pid)) or merge_lease.held(str(q.ops), now) is not None
    d = decide_merge(open_seen, merge_hb_age(q, now), live, read_queue(q, q.running), slots, q.refused.exists(), now, alive)
    if d["action"] != "launch":
        return None
    if mode == "auto":
        if logged_in():
            mode = "launch"
        else:
            if now - meta.get("trig_at", 0) < TRIGGER_GAP_S:
                return None, ""
            ok, why = trigger()
            if ok:
                save_meta(q, trig_at=now)
                w135(q, f"TRIGGERED merge: schtasks /Run {TASK_NAME} ({d['why']}; CLI not logged in here)", now)
                return True, f"triggered {TASK_NAME}: merge"
            return None, ""   # the merge is due: hold lanes this pass (a lane would take the slot the merge needs)
    if mode == "dry":
        w135(q, f"DRY-RUN would launch a merge session ({d['why']})", now)
        return True, "dry-run: would launch a merge session"
    if mode == "launch":
        return do_merge_launch(q, now, claim, start)
    return None


def overlap_reader(git_read):
    """The no-overlap guard's git reader: the injected one, else the real read-only git, except under pytest (a test that wants the guard
    injects a fake reader; no test reads the live git dir)."""
    if git_read is not None:
        return git_read
    if os.environ.get("PYTEST_CURRENT_TEST") and os.environ.get("MC2_DISPATCH_LIVE_OK") != "1":
        return None
    return real_git_read


def step(ops=OPS_DEFAULT, mode=None, now=None, slots=None, blocked=None, alive=pid_alive, claim=real_claim, start=real_start, logged_in=cli_logged_in, trigger=real_trigger, release=real_release, claim_pool=real_claim_pool, kill=real_kill, in_main=None, release_lane=None, git=None, git_read=None) -> tuple[bool | None, str]:
    """One dispatcher pass. -> (None, '') when nothing worth reporting (idle, or the same wake already announced), else (ok, text)."""
    now = now or time.time()
    mode = (mode or os.environ.get("MC2_CW_DISPATCH") or "auto").lower()
    if mode in ("0", "off", "no", ""):
        return None, ""
    mode = {"1": "auto", "on": "auto"}.get(mode, mode)
    q = Q(ops)
    slots = read_slots() if slots is None else slots
    blocked = q.blocked.exists() if blocked is None else blocked
    if mode in ("auto", "launch"):
        slots = release_finished_merges(q, slots, now, alive, release)
        if release_lane is None:   # an injected `release` (tests) is never bypassed by the real --discard release
            release_lane = real_release_lane if release is real_release else release
        reap_zombie_lanes(q, now, alive, release_lane, slots=slots)   # 12-17: dead lanes held the impl WIP limit for hours
    mres = merge_step(q, mode, now, slots, alive, claim, start, logged_in, trigger, blocked, kill, release, in_main)
    if mres is not None:
        return mres
    reader = overlap_reader(git_read)
    fs = FileSets(q, reader) if reader else None   # one cache per pass (every decide_now below reuses its diffs)

    def decide_now():
        return decide(read_queue(q, q.ready), read_queue(q, q.running), slots, blocked, merge_inventory(q),
                      q.refused.exists(), alive, merge_lease.held(str(q.ops), now) is not None, now, done_names(q), busy_branches(q, now),
                      overlap=fs.check if fs else None)
    d = decide_now()
    if mode != "dry":
        note_overlaps(q, d, now)
    if d["action"] != "launch":
        if q.wake.exists():
            q.wake.unlink()
        return skip_note(q, d, bool(q.ready.is_dir() and any(q.ready.glob("*.md"))), now)
    b = d["brief"]
    if mode == "auto":
        if logged_in():
            mode = "launch"
        else:   # service context (SYSTEM, no CLI login): ask the per-user task to run `once --mode launch`; it re-checks every gate, so a repeat is harmless
            if now - load_meta(q).get("trig_at", 0) < TRIGGER_GAP_S:
                return None, ""
            ok, why = trigger()
            if ok:
                save_meta(q, trig_at=now)
                if q.wake.exists():
                    q.wake.unlink()
                w135(q, f"TRIGGERED {b['name']}: schtasks /Run {TASK_NAME} (slot free {','.join(d['free'])}; CLI not logged in here)", now)
                return True, f"triggered {TASK_NAME}: {b['name']}"
            mode = "wake"   # task missing or /Run failed: the orchestrator picks it up from the wake file
    if mode == "dry":
        w135(q, f"DRY-RUN would launch {b['name']} (class {b['class']}, branch {b['header'].get('branch')}, free {','.join(d['free'])})", now)
        return True, f"dry-run: would launch {b['name']}"
    if mode == "wake":
        write_wake(q, d)
        seen = load_meta(q).get("woke")
        if seen != b["name"]:   # one W135 line per brief, not per pass
            save_meta(q, woke=b["name"], at=now)
            w135(q, f"WAKE slot free ({','.join(d['free'])}) + READY {b['name']}: wrote state/DISPATCH-WAKE.md for the orchestrator", now)
            return True, f"wake: {b['name']} ready, slot free"
        return None, ""
    if mode == "launch":
        lock = take_pass_lock(q, now)
        if lock is None:
            return None, "pass in progress"
        try:
            txt = ""
            for _ in range(8):   # a branch-claimed skip (ok None) moves on to the next brief in the same pass
                if not b["path"].exists():   # another pass moved it between our read and the lock
                    return None, txt
                ok, txt = do_launch(q, d, now, claim, start, claim_pool, git)
                if ok is not None or txt.startswith(DISK_FLOOR_SKIP):   # a disk floor stops the whole pass (every claim would hit it)
                    return ok, txt
                d = decide_now()
                if d["action"] != "launch":
                    return None, txt
                b = d["brief"]
            return None, txt
        finally:
            release_pass_lock(q, lock)
    return False, f"unknown mode {mode}"


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ops-dir", default=OPS_DEFAULT)
    ap.add_argument("--log", help="append stdout/stderr here (the windowless scheduled task has no console)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("status")
    o = sub.add_parser("once")
    o.add_argument("--mode")
    for n in ("started", "finish"):
        s = sub.add_parser(n)
        s.add_argument("brief")
        if n == "started":
            s.add_argument("--slot", required=True)
            s.add_argument("--pid", default="")
    a = ap.parse_args(argv)
    if a.log:
        Path(a.log).parent.mkdir(parents=True, exist_ok=True)
        sys.stdout = sys.stderr = open(a.log, "a", encoding="utf-8", buffering=1)
        print(f"--- {datetime.now().isoformat(timespec='seconds')} {os.environ.get('USERNAME', '?')} dispatch {' '.join(argv if argv is not None else sys.argv[1:])}")
    q = Q(a.ops_dir)
    if a.cmd == "status":
        slots = read_slots()
        fs = FileSets(q, real_git_read)
        d = decide(read_queue(q, q.ready), read_queue(q, q.running), slots, q.blocked.exists(), merge_inventory(q), q.refused.exists(),
                   merge_leased=merge_lease.held(str(q.ops)) is not None, done=done_names(q), busy_branches=busy_branches(q, time.time()), overlap=fs.check)
        print(f"{d['action']}: {d['why']}" + (f" -> {d['brief']['name']}" if d["brief"] else ""))
        for s in d["skipped"]:
            print("  skipped " + s)
        return 0
    if a.cmd == "once":
        ok, txt = step(a.ops_dir, a.mode)
        print(txt or "idle")
        return 0 if ok is not False else 1
    want = Path(a.brief).name
    src = next((b for b in read_queue(q, q.ready if a.cmd == "started" else q.running) if want in (b["name"], b["path"].name)), None)
    if not src:
        if a.cmd == "finish":
            done = q.done / (want if want.endswith(".md") else want + ".md")
            if done.exists():
                print(f"ALREADY-FINISHED {done.as_posix()}")
                return 0
        print(f"no such brief: {a.brief}")
        return 1
    if a.cmd == "started":
        if src["class"] == "integration":
            lease = merge_lease.held(str(q.ops))
            if lease:
                print(f"merge lease held by {lease.get('window') or lease.get('session')}: not starting a second integration lane")
                return 1
        try:
            move_brief(q, src, q.running, {"slot": a.slot, "pid": a.pid or "manual", "started": datetime.now().isoformat(timespec="seconds")})
        except OSError as ex:
            print(f"{a.cmd} failed: {ex}")
            return 1
        w135(q, f"STARTED {src['name']} slot {a.slot} (by the orchestrator)")
        if q.wake.exists():
            q.wake.unlink()
    else:
        try:
            move_brief(q, src, q.done)
        except OSError as ex:
            print(f"{a.cmd} failed: {ex}")
            return 1
        w135(q, f"FINISHED {src['name']}")
        print(f"FINISHED {src['name']}")
        if src["header"].get("branch"):   # 12-17: a finished chain lane must not strand its branch (unpushed + checked out) for the next brief
            hok, htxt = handoff_branch(q, src["header"]["branch"], time.time(), why=f"{src['name']} finished")
            if hok is not None:
                print(htxt)
    return 0


if __name__ == "__main__":
    sys.exit(main())

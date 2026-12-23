"""Silence watchdog for merge/gate/pc_run rows (owner 12-17 12:18: "make sure the contracts checks fail/hang loudly").

merge-1217-115639: the contracts row printed nothing for 600 s and died at its cap with no clue what it was waiting on; with the row caps
now 5x (fdc67c3361) a silent hang would burn the whole merge budget. A row is HUNG when, for SILENT_S seconds, it has printed nothing
(our own watchers' heartbeat lines excluded) AND its process tree has neither used CPU_EPS_S of CPU nor started or ended a process.
A slow row that keeps printing or computing is never touched: the row caps cover those. A HUNG row is killed and fails LOUD with
`HANG row=<row> silent=<s>`, its last 20 output lines, the live process tree with command lines and a py-spy dump of every Python in it,
and a state/gate-hang.jsonl record that the ClaudeWatch watchdog raises as the NOW alarm `gate_hang`.

MC2_ROW_SILENT_S overrides the 180 s default (0 turns the watchdog off); a per-row override needs a measured reason next to it.

GUARD row-clock 12-21 (merge-1221-223438: 17 of 17 contracts passed in 1021 s, then the 1200 s row cap killed the harness build that shares the
row, and two innocent tips were handed back; merge-1221-183906: a save row queued for the game lease died as a HANG): time a row spends queued
for the host game lease counts against neither its silence limit nor its row limit, and a merge_gate stage can have a limit of its own (RowClock).
"""
from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import time
from datetime import datetime
from pathlib import Path

import console_child

DEFAULT_SILENT_S = 180.0
CPU_EPS_S = 2.0
RC_HANG = 125
TAIL_LINES = 20
_DEFAULT_HANG_LOG = Path("A:/Games/mc2-ops/state/gate-hang.jsonl")   # drive-path: ok the live NOW alarm log; MC2_GATE_HANG_LOG redirects it
HANG_LOG = _DEFAULT_HANG_LOG   # MC2_GATE_HANG_LOG (read per record) redirects it
# Heartbeats our own watchers print around a child: they prove the watcher is alive, not that the row is.
HEARTBEAT_RE = re.compile(r"^\s*(lane_merge: pid=\d+ running secs=|\[row_watchdog\] )")
LEASE_PAUSE_MAX_S = 30 * 60.0   # backstop: each lease wait already gives up after its own bound (600 s) and fails naming the holder   # pc_run raises it for a lane's games, which may wait 90 min
STAGE_LINE = re.compile(r"^\[merge_gate\] ([\w.-]+)$")   # merge_gate prints it when a stage starts running (a reused stage prints more)
_LEASE_FILE = "A:/Games/mc2-opengl/.host_game_lease.json"   # drive-path: ok smoke_lib/host_lease.py LEASE_PATH (the orch copy of this file has no smoke_lib/host_lease)
WAIT_MARK_STALE_S = 120.0   # = smoke_lib/bounded_wait.MARK_STALE_S: a waiting process rewrites its file every few seconds
_FREEZE_FILE = "A:/Games/mc2-ops/state/build-freeze.json"   # drive-path: ok smoke_lib/build_freeze.record_path()
_TOKEN_DIR = "A:/Games/mc2-ops/build_tokens"  # drive-path: ok build_tokens.token_dir()


def silent_limit(override: float | None = None) -> float:
    if override is not None:
        return float(override)
    try:
        return float(os.environ.get("MC2_ROW_SILENT_S") or DEFAULT_SILENT_S)
    except ValueError:
        return DEFAULT_SILENT_S


def _tree(pid: int) -> list:
    try:
        import psutil  # noqa: PLC0415
        root = psutil.Process(pid)
        return [root] + root.children(recursive=True)
    except Exception:  # noqa: BLE001 - a vanished or unreadable tree samples as empty
        return []


def tree_sample(pid: int) -> tuple[frozenset, float]:
    """(pids in the tree, summed CPU seconds of the live ones)."""
    pids, cpu = set(), 0.0
    for p in _tree(pid):
        try:
            t = p.cpu_times()
            cpu += t.user + t.system
            pids.add(p.pid)
        except Exception:  # noqa: BLE001
            pass
    return frozenset(pids), cpu


def lease_waiting(pid: int) -> bool:
    """A process of `pid`'s tree has a ticket in the host game lease queue (host_lease.acquire drops it the moment the lease is granted), or is in a
    bounded wait for the owner's game, a lease or a busy folder (smoke_lib/bounded_wait: a .row-wait-<pid>-<thread> file beside the lease)."""
    base = Path(os.environ.get("MC2_HOST_LEASE_PATH") or (_LEASE_FILE if os.name == "nt" else Path.home() / ".cache/mc2/host_game_lease.json"))
    queued = set()
    for mark in base.parent.glob(base.stem + ".row-wait-*-*"):
        try:
            if time.time() - mark.stat().st_mtime <= WAIT_MARK_STALE_S:
                queued.add(int(mark.suffix.split("-")[2]))
        except (OSError, ValueError):   # the wait ended in this moment
            continue
    try:
        tickets = json.loads(base.with_suffix(".queue.json").read_text(encoding="utf-8")).get("tickets") or []
        queued |= {t.get("pid") for t in tickets}
    except (OSError, ValueError, AttributeError, TypeError):   # no queue, or caught in the middle of its replace: this poll counts as working time
        pass
    return bool(queued) and any(p.pid in queued for p in _tree(pid))


def token_waiting(pid: int) -> bool:
    """A process of `pid`'s tree is queued for host build tokens, or ("demand") for a build tree another build holds. build_tokens prints that every
    30 s, but check-contracts keeps each row's output to itself: a contracts run whose last row was queued died as a HANG (pc_run of e8e38b3f, 12-21
    23:45). build_tokens ends the wait after 20 min, the tree lock after 50."""
    queued = set()
    for path in Path(os.environ.get("MC2_BUILD_TOKEN_DIR") or _TOKEN_DIR).glob("ticket-*.lock"):
        try:
            with path.open("rb") as f:
                f.seek(1)   # byte 0 is the owner's lock
                rec = json.load(f)
            if rec.get("state") in ("waiter", "demand"):
                queued.add(rec.get("pid"))
        except (OSError, ValueError, AttributeError):   # granted or released in this moment
            continue
    return bool(queued) and any(p.pid in queued for p in _tree(pid))


def frozen(pid: int) -> bool:
    """Processes of `pid`'s tree are held suspended: by a timing run (smoke_lib/build_freeze: their pids are in its record until it resumes them),
    or a borrowing build's ninja by a merge build or a game (build_borrow: paused-<pid>.json `ninjas` in the token folder until it goes on)."""
    held = set()
    try:
        rec = json.loads(Path(os.environ.get("MC2_BUILD_FREEZE_PATH") or _FREEZE_FILE).read_text(encoding="utf-8"))
        held |= {p.get("pid") for p in rec.get("procs") or []}
    except (OSError, ValueError, AttributeError, TypeError):   # no freeze
        pass
    for note in Path(os.environ.get("MC2_BUILD_TOKEN_DIR") or _TOKEN_DIR).glob("paused-*.json"):
        try:
            held |= {n[0] for n in json.loads(note.read_text(encoding="utf-8"))["ninjas"]}
        except (OSError, ValueError, KeyError, TypeError, IndexError):   # being written, or resumed in this moment
            continue
    return bool(held) and any(p.pid in held for p in _tree(pid))


def queued(pid: int) -> bool:
    """Waiting its turn for something this PC has only so much of, or held by a freeze: not hung, and no time of the row's own limit (RowClock)."""
    return lease_waiting(pid) or token_waiting(pid) or frozen(pid)


class RowClock:
    """A row's limit. PC load never fails a run (owner): time queued for the host game lease, for build tokens or a build tree, or frozen, does not
    count (merge-1223-145647: the harnesses stood 354 s of their 600 s in the line for tokens, whose holders a timing run had frozen, and the window
    died). `stages` {merge_gate stage: seconds}: that stage's start line starts a clock of its own, so a stage never runs on what the one before it
    left over (the contracts cap stays the contracts' own)."""

    def __init__(self, limit: float, stages: dict | None = None, clock=time.monotonic, waiting=queued):
        self.limit, self.stages, self.clock, self.waiting = limit, dict(stages or {}), clock, waiting
        self.stage, self.paused = "", 0.0
        self.began = self.start = self.last = clock()

    def tick(self, pid: int, lines=()) -> None:
        now = self.clock()
        if self.waiting(pid):
            self.paused = min(LEASE_PAUSE_MAX_S, self.paused + now - self.last)
        self.last = now
        for ln in lines:
            m = STAGE_LINE.match(ln.strip())
            if m and m[1] in self.stages and m[1] != self.stage:
                self.stage, self.limit, self.start, self.paused = m[1], self.stages[m[1]], now, 0.0

    def left(self) -> float:
        return self.limit - (self.clock() - self.start - self.paused)

    def __str__(self) -> str:
        return (f"{self.limit:.0f}s" + (f" in stage {self.stage}" if self.stage else "")
                + (f" (plus {self.paused:.0f}s queued for the game lease or build tokens, or frozen, not counted)" if self.paused >= 1 else ""))


class Silence:
    """output() on every line the row prints; poll() -> seconds silent once over the limit (no output, no CPU, no process churn), else None.
    A row queued for the game lease or for build tokens is waiting its turn, not hung: its silence starts over. That is asked from half the limit on:
    asked at the limit only, a row whose wait ended just before the look was killed for a silence that was the wait (12-22)."""

    def __init__(self, pid: int, limit: float | None = None, clock=time.monotonic, sample=tree_sample, waiting=queued):
        self.pid, self.limit, self.clock, self.sample, self.waiting = pid, silent_limit(limit), clock, sample, waiting
        self.mark = clock()
        self.snap = sample(pid)
        self.fresh = False

    def output(self) -> None:   # cheap: called per line; poll() re-samples the tree
        self.mark = self.clock()
        self.fresh = True

    def silent_for(self) -> float:
        return self.clock() - self.mark

    def poll(self) -> float | None:
        snap = self.sample(self.pid)
        if self.fresh or snap[0] != self.snap[0] or snap[1] - self.snap[1] >= CPU_EPS_S:
            if not self.fresh:
                self.mark = self.clock()
            self.fresh, self.snap = False, snap
            return None
        silent = self.clock() - self.mark
        if self.limit <= 0 or silent < self.limit / 2:
            return None
        if self.waiting(self.pid):
            self.mark = self.clock()
            return None
        return silent if silent >= self.limit else None


def tail_lines(path, n: int = TAIL_LINES) -> list[str]:
    try:
        with open(path, "rb") as f:
            f.seek(0, 2)
            f.seek(max(0, f.tell() - 64 * 1024))
            text = f.read().decode("utf-8", "replace")
    except OSError:
        return []
    return [ln for ln in text.splitlines() if ln.strip() and not HEARTBEAT_RE.match(ln)][-n:]


def _py_spy() -> str | None:
    return shutil.which("py-spy")


def hang_report(row: str, pid: int, silent: float, tail: list[str], limit: float) -> str:
    out = [f"HANG row={row} silent={silent:.0f}s (no output, < {CPU_EPS_S:.0f} CPU-s and no process started or ended in its tree for "
           f"{limit:.0f} s; MC2_ROW_SILENT_S)", f"--- last {len(tail[-TAIL_LINES:])} output lines ---", *tail[-TAIL_LINES:],
           "--- live process tree ---"]
    procs = _tree(pid)
    for p in procs:
        try:
            out.append(f"pid={p.pid} ppid={p.ppid()} {p.name()} :: {' '.join(p.cmdline())[:400]}")
        except Exception as ex:  # noqa: BLE001
            out.append(f"pid={getattr(p, 'pid', '?')} (unreadable: {type(ex).__name__})")
    spy = _py_spy()
    for p in [p for p in procs if _is_python(p)][:4]:
        if not spy:
            out.append("--- py-spy not on PATH: no Python stacks ---")
            break
        try:
            r = console_child.run_console(subprocess.run, [spy, "dump", "--pid", str(p.pid)], capture_output=True, text=True, timeout=30,
                                          stdin=subprocess.DEVNULL)
            out += [f"--- py-spy dump pid={p.pid} ---", (r.stdout or r.stderr or "").rstrip()[-4000:]]
        except Exception as ex:  # noqa: BLE001
            out.append(f"--- py-spy dump pid={p.pid} failed: {type(ex).__name__}: {ex} ---")
    return "\n".join(out)


def _is_python(p) -> bool:
    try:
        return p.name().lower().startswith("python")
    except Exception:  # noqa: BLE001
        return False


def kill_tree(pid: int) -> None:
    console_child.run_console(subprocess.run, ["taskkill", "/PID", str(pid), "/T", "/F"], capture_output=True, stdin=subprocess.DEVNULL)


def record(row: str, silent: float, log: str = "", where: str = "") -> None:
    """One state/gate-hang.jsonl line: the watchdog's `gate_hang` NOW alarm reads it. Never raises."""
    log_file = Path(os.environ.get("MC2_GATE_HANG_LOG") or HANG_LOG) if HANG_LOG == _DEFAULT_HANG_LOG else HANG_LOG
    try:
        log_file.parent.mkdir(parents=True, exist_ok=True)
        with log_file.open("a", encoding="utf-8") as f:
            f.write(json.dumps({"t": datetime.now().isoformat(timespec="seconds"), "row": row, "silent": round(silent),
                                "log": str(log), "where": where}) + "\n")
    except OSError:
        pass


class LogProgress:
    """Rows that write straight to a log file: grew() is True when lines other than heartbeats were appended since the last call; `lines` are the
    lines that call completed."""

    def __init__(self, path):
        self.path, self.off, self.lines, self._part = path, 0, [], ""

    def grew(self) -> bool:
        self.lines = []
        try:
            with open(self.path, "rb") as f:
                f.seek(self.off)
                data = f.read()
        except OSError:
            return False
        self.off += len(data)
        *self.lines, self._part = (self._part + data.decode("utf-8", "replace")).split("\n")
        return any(ln.strip() and not HEARTBEAT_RE.match(ln) for ln in data.decode("utf-8", "replace").splitlines())


def watch(proc, log, row: str, timeout: float, limit: float | None = None, poll_s: float = 5.0, where: str = "",
          clock: RowClock | None = None) -> tuple[int, str]:
    """Wait for `proc`, whose output goes to the binary file `log`. -> (rc, "ok" | "timeout" | "hang"). A hang or timeout kills the tree.
    `clock` (default: `timeout` from now) decides the timeout; the caller can read it afterwards for the stage and the time that did not count."""
    clock = clock or RowClock(timeout)
    prog, sil = LogProgress(log.name), Silence(proc.pid, limit)
    while True:
        try:
            return proc.wait(timeout=max(0.05, min(poll_s, clock.left()))), "ok"
        except subprocess.TimeoutExpired:
            pass
        if prog.grew():
            sil.output()
        clock.tick(proc.pid, prog.lines)
        silent = sil.poll()
        if silent is not None:
            report = hang_report(row, proc.pid, silent, tail_lines(log.name), sil.limit)
            kill_tree(proc.pid)
            proc.wait()
            _append(log, report)
            record(row, silent, log.name, where)
            return RC_HANG, "hang"
        if clock.left() <= 0:
            kill_tree(proc.pid)
            proc.wait()
            return 124, "timeout"


def _append(log, text: str) -> None:
    log.flush()
    log.seek(0, 2)   # the child shared the handle: write after its output, never over it
    log.write(("\n" + text + "\n").encode("utf-8", "replace"))
    log.flush()

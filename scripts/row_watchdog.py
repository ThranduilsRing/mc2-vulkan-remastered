"""Silence watchdog for merge/gate/pc_run rows (owner 12-17 12:18: "make sure the contracts checks fail/hang loudly").

merge-1217-115639: the contracts row printed nothing for 600 s and died at its cap with no clue what it was waiting on; with the row caps
now 5x (fdc67c3361) a silent hang would burn the whole merge budget. A row is HUNG when, for SILENT_S seconds, it has printed nothing
(our own watchers' heartbeat lines excluded) AND its process tree has neither used CPU_EPS_S of CPU nor started or ended a process.
A slow row that keeps printing or computing is never touched: the row caps cover those. A HUNG row is killed and fails LOUD with
`HANG row=<row> silent=<s>`, its last 20 output lines, the live process tree with command lines and a py-spy dump of every Python in it,
and a state/gate-hang.jsonl record that the ClaudeWatch watchdog raises as the NOW alarm `gate_hang`.

MC2_ROW_SILENT_S overrides the 180 s default (0 turns the watchdog off); a per-row override needs a measured reason next to it.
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


class Silence:
    """output() on every line the row prints; poll() -> seconds silent once over the limit (no output, no CPU, no process churn), else None."""

    def __init__(self, pid: int, limit: float | None = None, clock=time.monotonic, sample=tree_sample):
        self.pid, self.limit, self.clock, self.sample = pid, silent_limit(limit), clock, sample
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
        return silent if self.limit > 0 and silent >= self.limit else None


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
    """Rows that write straight to a log file: grew() is True when lines other than heartbeats were appended since the last call."""

    def __init__(self, path):
        self.path, self.off = path, 0

    def grew(self) -> bool:
        try:
            with open(self.path, "rb") as f:
                f.seek(self.off)
                data = f.read()
        except OSError:
            return False
        self.off += len(data)
        return any(ln.strip() and not HEARTBEAT_RE.match(ln) for ln in data.decode("utf-8", "replace").splitlines())


def watch(proc, log, row: str, timeout: float, limit: float | None = None, poll_s: float = 5.0, where: str = "") -> tuple[int, str]:
    """Wait for `proc`, whose output goes to the binary file `log`. -> (rc, "ok" | "timeout" | "hang"). A hang or timeout kills the tree."""
    t0 = time.monotonic()
    prog, sil = LogProgress(log.name), Silence(proc.pid, limit)
    while True:
        try:
            return proc.wait(timeout=max(0.05, min(poll_s, timeout - (time.monotonic() - t0)))), "ok"
        except subprocess.TimeoutExpired:
            pass
        if prog.grew():
            sil.output()
        silent = sil.poll()
        if silent is not None:
            report = hang_report(row, proc.pid, silent, tail_lines(log.name), sil.limit)
            kill_tree(proc.pid)
            proc.wait()
            _append(log, report)
            record(row, silent, log.name, where)
            return RC_HANG, "hang"
        if time.monotonic() - t0 >= timeout:
            kill_tree(proc.pid)
            proc.wait()
            return 124, "timeout"


def _append(log, text: str) -> None:
    log.flush()
    log.seek(0, 2)   # the child shared the handle: write after its output, never over it
    log.write(("\n" + text + "\n").encode("utf-8", "replace"))
    log.flush()

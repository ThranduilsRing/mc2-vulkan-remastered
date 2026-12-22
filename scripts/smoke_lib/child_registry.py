# scripts/smoke_lib/child_registry.py
"""Which game processes did the harness start, and which of them may it end?

WHY THIS EXISTS (launch-site audit 2026-10-10)
----------------------------------------------
Two kill paths could end a process the harness did not start:
  * `os.kill(pid, 0)` is a liveness probe on POSIX but TerminateProcess(pid, 0) on Windows; a lane-lock
    checker used it on a pid read from another lane's lock file.
  * `--kill-existing` ended every mc2.exe whose image path matched the target, including a game the owner
    started from the same install.
A harness may end a process only when it is provably an orphan of ITS OWN earlier run. `nofocus.spawn` records
every engine child it creates (pid, process creation time, image path, runner pid). A record authorises a kill
only while the pid is alive, its creation time and image path still match (pid reuse never matches), and the
runner that started it is dead. Everything else is reported, never killed.

`pid_alive` is the one liveness probe: OpenProcess + GetExitCodeProcess on Windows, never `os.kill`.
"""
from __future__ import annotations

import json
import os
import sys
import time
from pathlib import Path
from typing import Callable, List, Optional

try:
    from .host_os import pid_alive, process_create_time, engine_processes, image_path, end_process, _norm
except ImportError:
    from host_os import pid_alive, process_create_time, engine_processes, image_path, end_process, _norm

def default_registry_dir(root: Path, platform: str = sys.platform) -> Path:
    """Dev checkouts (a .git at the root) keep the machine-wide registry so cross-worktree orphan reaping works;
    a shipped package (no .git) keeps a per-root one. MC2_CHILD_REGISTRY_DIR overrides both."""
    if platform != "win32":
        return Path.home() / ".cache/mc2/smoke_children"
    git = root / ".git"
    if git.is_file():
        # Linked worktrees can live on a different drive from the main checkout.
        marker, _, target = git.read_text(encoding="utf-8").strip().partition(": ")
        if marker == "gitdir" and target:
            root = (root / target).resolve()
    if git.exists():
        return Path(root.anchor) / "Games/mc2-opengl/.smoke_children"
    return root / ".smoke_children"


_DEFAULT_DIR = default_registry_dir(Path(__file__).resolve().parents[2])
REGISTRY_DIR = Path(os.environ.get("MC2_CHILD_REGISTRY_DIR") or _DEFAULT_DIR)

_PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
_STILL_ACTIVE = 259


#: Image names of the engines the host lease serialises (the game, its ASan twin, the mission editor); lower case.
ENGINE_IMAGES = frozenset({"mc2.exe", "mc2-asan.exe", "mc2", "editrel.exe", "mission editor.exe"})


def _record_path(pid: int) -> Path:
    return REGISTRY_DIR / f"{int(pid)}.json"


def record(pid: int, exe, role: str = "engine", runner_pid: Optional[int] = None,
           lease_holder: Optional[dict] = None) -> None:
    """Remember that THIS process started `pid`. Never raises: bookkeeping must not fail a launch."""
    if "pytest" in sys.modules and REGISTRY_DIR == _DEFAULT_DIR:
        return
    try:
        REGISTRY_DIR.mkdir(parents=True, exist_ok=True)
        runner = int(runner_pid if runner_pid is not None else os.getpid())
        rec = {"pid": int(pid), "exe": _norm(Path(str(exe)).resolve()), "role": role,
               "runner_pid": runner, "runner_created": process_create_time(runner),
               "create_time": process_create_time(int(pid)), "recorded": time.time(), "lease_holder": lease_holder}
        _record_path(pid).write_text(json.dumps(rec), encoding="utf-8")
    except Exception:
        pass


def read_record(pid: int) -> Optional[dict]:
    try:
        return json.loads(_record_path(pid).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None


def forget(pid: int) -> None:
    try:
        _record_path(pid).unlink()
    except OSError:
        pass


def runner_gone(rec: dict, *, alive: Callable[[int], bool] = pid_alive, created: Callable[[int], Optional[int]] = process_create_time) -> bool:
    """True only when it is certain that the process which started the game has ended. A pid that lives counts as the runner unless both start times
    are known and differ (a record from before 12-22 has none)."""
    pid = int(rec.get("runner_pid", 0))
    if not alive(pid):
        return True
    then = rec.get("runner_created")
    now = created(pid) if then is not None else None
    return now is not None and now != then


def may_kill(pid: int, *, alive: Callable[[int], bool] = pid_alive,
             created: Callable[[int], Optional[int]] = process_create_time,
             image: Callable[[int], Optional[str]] = image_path,
             rec: Optional[dict] = None) -> "tuple[bool, str]":
    """-> (allowed, reason). Allowed only for a live orphan of an earlier harness run."""
    rec = rec if rec is not None else read_record(pid)
    if rec is None:
        return False, "not started by a harness run (no record)"
    if rec.get("role") == "user":
        return False, "started for a person at this PC"
    if not alive(pid):
        return False, "already gone"
    if not runner_gone(rec, alive=alive, created=created):
        return False, f"its runner (pid {rec.get('runner_pid')}) is still running"
    want_ct = rec.get("create_time")
    if want_ct is None or created(pid) != want_ct:
        return False, "creation time differs from the record (pid reused)"
    if image(pid) != rec.get("exe"):
        return False, "image path differs from the record"
    return True, "orphan of a dead harness run"


def kill_if_orphan(pid: int, **kw) -> "tuple[bool, str]":
    """Terminate `pid` only when may_kill() allows it. Returns (killed, reason)."""
    if "pytest" in sys.modules and REGISTRY_DIR == _DEFAULT_DIR:
        return False, "a test ends no game of the real registry"
    ok, why = may_kill(pid, **kw)
    if not ok:
        return False, why
    if sys.platform == "win32":      # through one handle: between a check and a kill by number, the number can pass to somebody else's game
        rec = kw.get("rec") or read_record(pid) or {}
        if not end_process(pid, rec.get("create_time"), rec.get("exe")):
            return False, "it ended by itself, or Windows refused"
        forget(pid)
        return True, why
    try:
        from .. import proc
    except ImportError:
        import proc
    proc.kill(pid)
    forget(pid)
    return True, why


def prune() -> List[int]:
    """Drop records of processes that no longer exist. Returns the pids removed."""
    gone = []
    try:
        names = [p for p in REGISTRY_DIR.glob("*.json")]
    except OSError:
        return gone
    for p in names:
        try:
            pid = int(p.stem)
        except ValueError:
            continue
        if not pid_alive(pid):
            forget(pid)
            gone.append(pid)
    return gone

"""One tidy tool at a time per build tree: a lock file plus a cooperative stop request.

WHAT: `<tree>/.tidy.lock` holds the pid and creation time of the tool that is rewriting sources and building in that tree.
`<tree>/.tidy.stop` asks a looping tool to finish its current batch and exit.
WHY: two tidy runs over one tree edit the same headers and rebuild the same objects (the second run's baseline build died on the first
run's object files), and the only way out used to be killing compilers by image name, which also ends the other lane's builds. A refused
start and a stop request replace both.
"""
from __future__ import annotations

import contextlib
import json
import os
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from smoke_lib import child_registry  # noqa: E402  (pid liveness and creation time without os.kill)
import console_child  # noqa: E402

LOCK_NAME = ".tidy.lock"
STOP_NAME = ".tidy.stop"


class TidyBusy(RuntimeError):
    pass


def _read(path):
    try:
        with open(path, encoding="utf-8") as fh:
            return json.load(fh)
    except (OSError, ValueError):
        return None


def holder_alive(rec) -> bool:
    """True when the process that wrote `rec` is still the same live process (a reused pid is not the holder)."""
    if not rec:
        return False
    pid = int(rec.get("pid", 0))
    if not child_registry.pid_alive(pid):
        return False
    created, now = rec.get("created"), child_registry.process_create_time(pid)
    return created is None or now is None or int(created) == int(now)


class TidyLock:
    """Context manager: `with TidyLock(tree_abs): ...`. Raises TidyBusy when a live tool already holds the tree."""

    def __init__(self, tree_abs: str):
        self.path = os.path.join(tree_abs, LOCK_NAME)

    def __enter__(self):
        os.makedirs(os.path.dirname(self.path), exist_ok=True)
        for _ in range(3):
            try:
                fd = os.open(self.path, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
            except FileExistsError:
                rec = _read(self.path)
                if holder_alive(rec):
                    raise TidyBusy(f"{self.path} is held by pid {rec.get('pid')} ({' '.join(map(str, rec.get('argv', [])))}), "
                                   f"started {time.strftime('%H:%M:%S', time.localtime(rec.get('since', 0)))}; wait for it, or run "
                                   f"with --stop-after-batch to make a looping holder stop after its current batch")
                try:
                    os.unlink(self.path)         # the holder died without releasing
                except OSError:
                    pass
                continue
            with os.fdopen(fd, "w", encoding="utf-8") as fh:
                json.dump({"pid": os.getpid(), "created": child_registry.process_create_time(os.getpid()),
                           "argv": sys.argv[:4], "since": time.time()}, fh)
            return self
        raise TidyBusy(f"could not take {self.path}")

    def __exit__(self, *exc):
        rec = _read(self.path)
        if rec and int(rec.get("pid", 0)) == os.getpid():
            try:
                os.unlink(self.path)
            except OSError:
                pass
        return False


def request_stop(tree_abs: str) -> str:
    """Ask the tool holding `tree_abs` to stop after its current batch. -> a one-line report."""
    rec = _read(os.path.join(tree_abs, LOCK_NAME))
    if not holder_alive(rec):
        return "no tidy tool is running in this tree; nothing to stop"
    with open(os.path.join(tree_abs, STOP_NAME), "w", encoding="utf-8") as fh:
        fh.write(str(time.time()))
    return f"stop requested: pid {rec['pid']} will exit after its current batch"


def stop_requested(tree_abs: str) -> bool:
    return os.path.exists(os.path.join(tree_abs, STOP_NAME))


def clear_stop(tree_abs: str) -> None:
    try:
        os.unlink(os.path.join(tree_abs, STOP_NAME))
    except OSError:
        pass


@contextlib.contextmanager
def tree_lock(wt: str):
    """An OS lock on a file in the git folder while the tool runs; a second tool, or a changed or staged file at the start, raises TidyBusy."""
    def git(*args) -> str:
        r = subprocess.run(["git", "-C", wt, *args], capture_output=True, text=True, errors="replace", **console_child.child_kwargs(redirected=True))
        if r.returncode:
            raise TidyBusy(f"git {' '.join(args)} failed in {wt}: {r.stderr.strip()}")
        return r.stdout
    with open(os.path.join(git("rev-parse", "--absolute-git-dir").strip(), "tidy-tree.lock"), "a+b") as fh:   # closing releases the lock
        try:
            if os.name == "nt":
                import msvcrt
                msvcrt.locking(fh.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(fh, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            raise TidyBusy(f"another tidy tool is running in {wt}; one at a time per tree") from None
        changed = [ln[3:] for ln in git("status", "--porcelain", "--untracked-files=no").splitlines()]
        if changed:
            raise TidyBusy("the tree has changed or staged files, commit or restore them first: " + " ".join(changed))
        yield


def write_whole(full: str, data: bytes, expect: bytes) -> None:
    """Replace `full` by `data` through a sibling temp file, only while it holds `expect`; a stop leaves the old bytes or the new ones.
    The file is first moved aside, so a save made between the caller's check and the swap is never overwritten: it is put back, or kept
    beside the file when yet another save has made the file meanwhile."""
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(full), prefix=".tidy-")
    away = tmp + ".away"
    try:
        with os.fdopen(fd, "wb") as fh:
            fh.write(data)
        os.chmod(tmp, os.stat(full).st_mode & 0o7777)       # mkstemp makes it 0600
        os.replace(full, away)
        ours = open(away, "rb").read() == expect
        try:
            os.link(tmp if ours else away, full)             # fails when a save has made the file meanwhile
        except FileExistsError:
            raise SystemExit(f"{full} was edited by somebody during the run, left as it is (the version it held is kept in {away})") from None
        os.unlink(away)
        if not ours:
            raise SystemExit(f"{full} was edited by somebody during the run, left as it is")
    finally:
        if not os.path.exists(full) and os.path.exists(away):
            os.replace(away, full)                           # a stop between the two moves
        if os.path.exists(tmp):
            os.unlink(tmp)

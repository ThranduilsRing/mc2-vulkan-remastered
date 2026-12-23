"""Lane builds work in the merge's build places while no merge build needs them, and stop within one build step when one starts.

WHY (12-22): 12 of the 24 places are kept for merge builds, which used them 73 minutes of a day, while lane builds queued 554 minutes for a place.

HOW: a borrowing build holds none of the places (build_tokens.acquire(borrow=...), ticket field `borrowed`), so a merge build takes them at once, also
one from an older checkout. Its Keeper looks once a second. While a merge build is queued or at work, the owner plays, or a GPU timing run is on, it
suspends the build's ninja.exe: that starts no further step of any kind, and the steps at work (a compile: median 1.6 s, 95 % under 12 s) end by
themselves. When the lane share has room the build moves there and goes on, merge or not.

A builder that dies leaves a suspended ninja behind. Its note (paused-<pid>.json in the token folder) lets the next build end it: resumed, it would
build on without the tree lock and without places, for a result nobody waits for.
"""
from __future__ import annotations

import json
import os
import threading
import time
from pathlib import Path

import build_tokens

HOST_EVERY_S = 5.0    # how often a running borrower asks for a game or a timing run
SAY_EVERY_S = 60.0    # a paused build says so: a silent one reads as hung


def host_free() -> bool:
    """No owner game and no GPU timing run. An answer that cannot be had is a no. MC2_BUILD_BORROW=0 turns borrowing off."""
    if os.environ.get("MC2_BUILD_BORROW") == "0":
        return False
    try:
        from smoke_lib import host_lease
        return not (host_lease.timing_reservation() or host_lease.owner_engines()
                    or any(rec.get("exclusive") and host_lease._holder_alive(rec) for _, rec in host_lease._records() if rec))
    except Exception as exc:   # noqa: BLE001
        print(f"[build-borrow] cannot tell whether a game runs ({type(exc).__name__}: {exc}); not borrowing", flush=True)
        return False


def _ninjas(root_pid):
    """The ninja processes below a process, as psutil objects."""
    import psutil
    try:
        return [p for p in psutil.Process(root_pid).children(recursive=True) if _name(p) in ("ninja.exe", "ninja")]
    except psutil.Error:
        return []


def _name(p):
    import psutil
    try:
        return p.name().lower()
    except psutil.Error:
        return ""


def _same(pid, created):
    """The process with this pid and start time, or None."""
    import psutil
    try:
        p = psutil.Process(pid)
        return p if abs(p.create_time() - created) < 0.01 else None
    except psutil.Error:
        return None


#: What a build starts for itself: the step's shell, compilers, linkers and script runners. Nothing else is ever ended, and nothing below it: a step
#: can also start the compile cache server (sccache) or the debug-info server (mspdbsrv), which every other build on this PC then uses.
OWN_PROGRAMS = {"ninja", "cmd", "sh", "cmake", "cl", "link", "lib", "rc", "mt", "cvtres", "ml64", "slangc", "dxc", "glslangvalidator", "py", "python", "python3"}


def _own_steps(p):
    """The build's own programs below `p`, parents first."""
    import psutil
    found = []
    try:
        below = p.children()
    except psutil.Error:
        return found
    for q in below:
        if _name(q).removesuffix(".exe") in OWN_PROGRAMS:
            found += [q, *_own_steps(q)]
    return found


def _end_tree(p):
    """Kill a build's ninja and its own steps (OWN_PROGRAMS); the ninja first, so that it starts nothing more."""
    import psutil
    tree = [p, *_own_steps(p)]
    for q in tree:
        try:
            q.kill()
        except psutil.NoSuchProcess:
            pass
    psutil.wait_procs(tree, timeout=30)   # their open files (.ninja_deps) are free only then


def end_orphans(directory) -> int:
    """End the ninja (with its steps) of every paused build whose builder is gone; pid and start time must both match the note."""
    import psutil
    n = 0
    for note in Path(directory).glob("paused-*.json"):
        try:
            rec = json.loads(note.read_text(encoding="utf-8"))
            if _same(*rec["owner"]):
                continue
            for pid, created in rec["ninjas"]:
                p = _same(pid, created)
                if p:
                    _end_tree(p)
                    n += 1
            note.unlink()
        except (OSError, ValueError, KeyError, TypeError, psutil.Error):   # being written, or already gone
            continue
    return n


def sweep():
    """end_orphans() for a build that has its tree lock and has not touched the tree yet; a fault here never stops the build."""
    try:
        n = end_orphans(build_tokens.token_dir())
        if n:
            print(f"[build-borrow] ended {n} paused ninja whose builder is gone", flush=True)
    except Exception as exc:   # noqa: BLE001
        print(f"[build-borrow] orphan check skipped: {exc}", flush=True)


class Keeper:
    """Runs beside a build in borrowed places until close(). Does nothing for a build in places of its own."""

    def __init__(self, tokens, poll_s=1.0, free=host_free, ninjas=None, say=lambda text: print(f"[build-borrow] {text}", flush=True)):
        self.tokens, self.poll_s, self.free, self.say = tokens, poll_s, free, say
        self.ninjas = ninjas or (lambda: _ninjas(os.getpid()))
        self.stopped, self.done, self.thread = {}, threading.Event(), None
        if getattr(tokens, "borrowed", 0):
            self.note = Path(tokens.directory) / f"paused-{os.getpid()}.json"
            say(f"no lane place is free: building in {tokens.borrowed} places of the merge reserve; a merge build pauses this one")
            self.thread = threading.Thread(target=self._run, daemon=True)
            self.thread.start()

    def _run(self):
        host_at, host, said, since = 0.0, True, 0.0, None
        while not self.done.wait(self.poll_s):
            try:
                state = self.tokens.settle()
                if state == "own":
                    self._resume()
                    self.say("a lane place came free: this build has places of its own now")
                    return
                now = time.monotonic()
                if now - host_at >= HOST_EVERY_S:
                    host, host_at = self.free(), now
                if state == "merge" or not host:
                    self._pause()
                    since = since or now
                    if now - said >= SAY_EVERY_S:
                        self.say(f"paused {now - since:.0f}s for {'a merge build' if state == 'merge' else 'a game or a GPU timing run'}")
                        said = now
                elif since is not None:   # also when no ninja had started yet: the next wait counts from its own start
                    if self.stopped:
                        self._resume()
                        self.say(f"goes on after {now - since:.0f}s")
                    since, said = None, 0.0
            except Exception as exc:   # noqa: BLE001 -- the build goes on; the next look tries again
                self.say(f"{type(exc).__name__}: {exc}")

    def _pause(self):
        import psutil
        for p in self.ninjas():
            if p.pid in self.stopped:
                continue
            try:
                self.stopped[p.pid] = p
                me = psutil.Process()
                self.note.write_text(json.dumps({"owner": [me.pid, me.create_time()],
                                                 "ninjas": [[q.pid, q.create_time()] for q in self.stopped.values()]}), encoding="utf-8")
                p.suspend()   # after the note: whoever finds it can undo this
            except (psutil.Error, OSError):
                self.stopped.pop(p.pid, None)

    def _resume(self):
        import psutil
        for p in self.stopped.values():
            try:
                p.resume()
            except psutil.Error:   # ended
                pass
        self.stopped = {}
        self.note.unlink(missing_ok=True)

    def close(self):
        self.done.set()
        if self.thread is not None:
            self.thread.join()
            self._resume()


def start(tokens):
    """The Keeper of a build that got `tokens` (None: a build without places)."""
    return None if tokens is None else Keeper(tokens)

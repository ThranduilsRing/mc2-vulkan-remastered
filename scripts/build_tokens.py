"""Host-wide build token pool: concurrent lanes share one -j budget instead of each running its own ninja at full width.

WHY: five lanes compiling at once stretched a 1023-step build past 1.5 h (2026-10-27). Each token is a byte-range lock on a slot file
under A:/Games/mc2-ops/build_tokens (MC2_BUILD_TOKEN_DIR overrides); the OS drops the lock when the holder dies, so a crashed build
never leaks a token. The pool size is the host-wide number in A:/Games/mc2-ops/BUILD_POOL (MC2_BUILD_POOL_FILE overrides), else cpu_count - 4.
A:/Games/mc2-ops/JOBS is the per-agent -j number and never sizes the pool.
A build reserves tokens for the work it really has: its -jN width, capped by the `ninja -n` edge count (a no-op build takes none).
Owner builds queue ahead of lane builds, with FIFO within each class; warm (pre-warm) builds queue behind everyone and never backfill.
The head waits up to FULL_WAIT_S for its full width, then starts with what is free (at least the floor: BUILD_POOL's optional second
number, default 3, never above the request). A request behind a head that cannot start with what is free may always backfill at its full
width (12-23 18:18: a head that wanted 8 while 6 were free held up everybody, 12 of 24 places idle). A head older than BACKFILL_AGE_S
starts with AGED_FLOOR tokens, so those that pass it cannot starve it.
A build of EXPRESS_EDGES edges or fewer that cannot start from the pool takes an express place (express<i>.lock) beside it and leaves the line: 44 such
builds waited 132 min for 43 min of work in 3 h (12-23). It holds no token, so the head and older clients see the pool as before.
`status --lanes` maps each ticket to worktree, branch, lane claim and .ninja_log age; `reap` lists orphaned holders (orchestrator
only; it never kills, it prints the command).
Ticket files keep their original keys (pid, worktree, requested, created, state, owner, warm, tokens, admitted); new keys are additive,
so builds started by an older client read and write the same pool.
"""
from __future__ import annotations

import os
import re
import subprocess
import sys
import time
import argparse
import json
from contextlib import contextmanager
from pathlib import Path

OPS = "A:/Games/mc2-ops"
OWNER_WORKTREE = Path("A:/Games/mc2-main")  # drive-path: ok canonical PC worktree identity
OWNER_TOKENS = 6
FULL_WAIT_S = 60.0       # the head waits this long for its full width, then starts with what is free
BACKFILL_AGE_S = 300.0   # a head older than this starts with AGED_FLOOR tokens
AGED_FLOOR = 2
EXPRESS_EDGES = 15       # a build this small may start in an express place
EXPRESS_WIDTH = 3        # its -j; the first place may come on top of a full pool, the second only where the pool has that many tokens unused
EXPRESS_PLACES = 2
HEARTBEAT_S = 30.0       # a queued pooled build prints a line this often: the row watchdog (MC2_ROW_SILENT_S, 180 s) must read a queue wait as alive
STARVE_S = 1200.0        # a pooled build queued longer than this fails loud as build-token starvation (MC2_BUILD_TOKEN_STARVE_S; 0 = no cap)
GRANT_ENV = "MC2_POOL_GRANT"   # set while a parent holds one grant for several builds; children use that width instead of queueing again


def pool_size(pool_file: str | None = None) -> int:
    path = pool_file or os.environ.get("MC2_BUILD_POOL_FILE") or os.path.join(OPS, "BUILD_POOL")
    try:
        with open(path, encoding="utf-8") as fh:
            n = int(fh.read().split()[0])
        if n > 0:
            return min(n, compile_cpu_count())
    except (OSError, ValueError, IndexError):
        pass
    return min(max(1, (os.cpu_count() or 8) - 4), compile_cpu_count())


def compile_cpu_count() -> int:
    """Logical CPUs of the CPU_SPLIT compile mask (default 0xFFF0 = 12): the host-wide -j total never exceeds the cores compiles may use."""
    try:
        tools = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools")
        if tools not in sys.path:
            sys.path.append(tools)
        from lint_slots import parse_cpu_split   # the one CPU_SPLIT grammar (also accepts the old lane= key)
        with open(os.environ.get("MC2_CPU_SPLIT_FILE") or os.path.join(OPS, "CPU_SPLIT"), encoding="utf-8") as fh:
            return max(1, bin(parse_cpu_split(fh.read())["compile"]).count("1"))
    except (OSError, ImportError):
        return 12
    except ValueError as exc:
        sys.exit(f"[build_tokens] {os.path.join(OPS, 'CPU_SPLIT')} is malformed: {exc}. "
                 "Fix that file (keys game0, game1, compile; integer masks); builds cannot size the pool until then.")


def token_dir() -> str:
    return os.environ.get("MC2_BUILD_TOKEN_DIR") or os.path.join(OPS, "build_tokens")


def build_floor() -> int:
    """BUILD_POOL: total [minimum reservation per build]; old one-number files use 3."""
    path = os.environ.get("MC2_BUILD_POOL_FILE") or os.path.join(OPS, "BUILD_POOL")
    try:
        return max(1, int(Path(path).read_text(encoding="utf-8").split()[1]))
    except (OSError, ValueError, IndexError):
        return 3


def merge_reserve(total: int) -> int:
    """BUILD_POOL's optional third number: tokens no lane/owner/warm build may hold, so a merge build (MC2_BOX_MERGE=1, it gates main)
    always starts at once with at least this width (owner 12-17 12:05, core budget). 0 (the old two-number file) = no reserve."""
    path = os.environ.get("MC2_BUILD_POOL_FILE") or os.path.join(OPS, "BUILD_POOL")
    try:
        return max(0, min(total - 1, int(Path(path).read_text(encoding="utf-8").split()[2])))
    except (OSError, ValueError, IndexError):
        return 0


def _lane_held(live) -> int:
    """Tokens held by non-merge builds (older clients' tickets have no merge key and count as lanes)."""
    return sum(int(rec.get("tokens") or 0) for _, rec in live if rec["state"] == "holder" and not rec.get("merge"))


def _merge_live(live) -> bool:
    return any(rec.get("merge") and rec["state"] in ("holder", "waiter") for _, rec in live)


def lendable(live, total: int, reserve: int) -> int:
    """Places of the merge reserve a lane build may work in now: none while a merge build is queued or at work, and all builds together never
    get more than the pool."""
    if _merge_live(live):
        return 0
    holders = [rec for _, rec in live if rec["state"] == "holder"]
    lent = sum(int(rec.get("borrowed") or 0) for rec in holders)
    return max(0, min(reserve, total - sum(int(rec.get("tokens") or 0) for rec in holders)) - lent)


def _try_lock(fh) -> bool:
    try:
        if os.name == "nt":
            import msvcrt
            fh.seek(0)
            msvcrt.locking(fh.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(fh.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        return True
    except OSError:
        return False


class Tokens:
    """Held tokens; close() (or exit) releases them."""

    def __init__(self, handles, waited_s: float, total: int, ticket=None):
        self.handles, self.waited_s, self.total = handles, waited_s, total
        self.ticket = ticket
        self.burst = False   # True when an alone elastic lane build was granted more than it asked for
        self.borrowed = 0    # places of the merge reserve this build works in without holding them; record and directory go with it
        self.record = self.directory = None
        self.express = None  # (lock handle, width) of a small build in an express place

    def __len__(self):
        return len(self.handles) + self.borrowed + (self.express[1] if self.express else 0)

    def settle(self) -> str:
        """For a build in borrowed places: "own" when the lane share had room and the build moved there, "merge" while a merge build is queued or
        at work (the build must not start steps), else "lent". A queued owner or merge build comes first: the freed places are its own."""
        if not self.borrowed:
            return "own"
        with _queue_lock(self.directory):
            live = _live_tickets(self.directory)
            ahead = any(_class_rank(rec) < _class_rank(self.record) for _, rec in _ordered_waiters(live))
            if not ahead and self.total - merge_reserve(self.total) - _lane_held(live) >= self.borrowed:
                held = _take(self.directory, self.total, self.borrowed)
                if len(held) == self.borrowed:
                    self.handles, self.borrowed = held, 0
                    self.record.update(tokens=len(held), borrowed=0)
                    _write_ticket(self.ticket, self.record)
                    return "own"
                for fh in held:
                    fh.close()
            return "merge" if _merge_live(live) else "lent"

    def close(self):
        for fh in self.handles:
            fh.close()  # closing the handle drops the lock
        self.handles = []
        if self.express:
            self.express[0].close()
            self.express = None
        if self.ticket is not None:
            self.ticket.close()
            self.ticket = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def _lock_file(path):
    fh = open(path, "a+b")
    # Windows allows locking past EOF. Initializing byte zero before acquiring
    # the lock races another opener that already locked the empty file.
    if _try_lock(fh):
        return fh
    fh.close()
    return None


@contextmanager
def _queue_lock(directory):
    # Only ticket registration, admission and snapshots are serialized, never a build.
    import console_child
    with console_child.hold_priority():   # a merge build takes the same lock: its holder is never an idle, starved process
        fh = _lock_file(Path(directory) / "queue.lock")
        while fh is None:
            time.sleep(0.01)
            fh = _lock_file(Path(directory) / "queue.lock")
        try:
            yield
        finally:
            fh.close()


def _live_tickets(directory):
    """Called under queue.lock; OS locks, rather than PIDs, prove liveness (including PID reuse)."""
    live = []
    for path in sorted(Path(directory).glob("ticket-*.lock")):
        probe = _lock_file(path)
        if probe is not None:
            probe.close()
            path.unlink()  # no live owner; a crash at any point cannot strand the queue
        else:
            with path.open("rb") as stream:
                stream.seek(1)  # byte zero is locked on Windows; metadata lives beyond it
                live.append((path, json.load(stream)))
    return live


def _write_ticket(ticket, record):
    ticket.seek(1)
    ticket.truncate()
    ticket.write(json.dumps(record).encode("utf-8"))
    ticket.flush()


def _class_rank(rec):
    """Smaller goes first: owner, merge, lane, warm."""
    return (not rec.get("owner", False), not rec.get("merge", False), bool(rec.get("warm", False)))


def _ordered_waiters(live):
    """Owners first, then merge windows (MC2_BOX_MERGE=1: a merge's build/deploy queued 87 s behind lanes, 12-17), then lanes, then warm
    builds; FIFO (ticket number) inside each class."""
    return sorted(((path, rec) for path, rec in live if rec["state"] == "waiter"),
                  key=lambda item: (*_class_rank(item[1]), item[0]))


def _norm(path) -> str:
    return os.path.normcase(os.path.abspath(str(path))).replace("\\", "/").rstrip("/")


def status(directory: str | None = None, total: int | None = None) -> dict:
    directory = directory or token_dir()
    os.makedirs(directory, exist_ok=True)
    now = time.time()
    with _queue_lock(directory):
        live = _live_tickets(directory)
        holders = [dict(rec, held_s=max(0, now - rec["admitted"])) for _, rec in live if rec["state"] == "holder"]
        waiters = [dict(rec, waiting_s=max(0, now - rec["created"])) for _, rec in _ordered_waiters(live)]
        demand = [dict(rec, waiting_s=max(0, now - rec["created"])) for _, rec in live if rec["state"] == "demand"]
    return {"pool_size": total or pool_size(), "build_floor": build_floor(), "holders": holders, "waiters": waiters, "demand": demand}


def _new_ticket(directory, record):
    """Called under queue.lock: register a ticket file and write its record; returns (path, handle)."""
    live = _live_tickets(directory)
    number = max((int(path.stem.split("-")[1]) for path, _ in live), default=0) + 1
    path = Path(directory) / f"ticket-{number:020d}.lock"
    ticket = _lock_file(path)
    _write_ticket(ticket, record)
    return path, ticket


def is_merge_build() -> bool:
    """A build of a merge window, or of the check of main while no window runs: merges wait for that check (12-22: its tests stood 1202 s in the line
    behind lanes with the merge's 12 places free, and main stayed without a verdict)."""
    if os.environ.get("MC2_BOX_MERGE") == "1":
        return True
    if not os.environ.get("MC2_MERGE_PRIORITY"):
        return False
    try:
        from smoke_lib import lane_pin
    except ImportError:
        from scripts.smoke_lib import lane_pin
    return lane_pin.for_merge()


def _base_record(**extra):
    rec = {"pid": os.getpid(), "worktree": str(Path(__file__).resolve().parent.parent), "created": time.time(),
           "warm": os.environ.get('_MC2_WARM_BUILD') == '1', "merge": is_merge_build()}
    rec.update(extra)
    return rec


class _Demand:
    def __init__(self, handle):
        self.handle = handle

    def close(self):
        if self.handle is not None:
            self.handle.close()
            self.handle = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def register_demand(directory: str | None = None, tree: str | None = None) -> _Demand:
    """A foreground build that waits for something other than tokens (its tree lock) says so, so warm builds yield to it.
    The ticket has state "demand": older clients ignore it, and it never takes tokens."""
    directory = directory or token_dir()
    os.makedirs(directory, exist_ok=True)
    with _queue_lock(directory):
        _, handle = _new_ticket(directory, _base_record(state="demand", requested=0, owner=False, tree=tree))
    return _Demand(handle)


def count_edges(tree: str, targets=(), timeout: float = 120.0) -> int | None:
    """Build edges `ninja -n` would run in <tree> for <targets> (0 = nothing to do), or None when it cannot say."""
    if os.environ.get("MC2_BUILD_EDGES", "1") == "0" or not os.path.isfile(os.path.join(str(tree), "build.ninja")):
        return None
    try:
        import console_child
        from configure_ninja import NINJA
        out = subprocess.run([NINJA, "-C", str(tree), "-n", *targets], capture_output=True, text=True, timeout=timeout,
                             **console_child.child_kwargs(redirected=True))
    except (OSError, subprocess.SubprocessError, ImportError):
        return None
    if out.returncode != 0:
        return None
    if "no work to do" in out.stdout:
        return 0
    steps = re.findall(r"^\[\d+/(\d+)\]", out.stdout, re.M)
    return int(steps[-1]) if steps else None


def elastic_width(total: int, want: int, edges: int | None = None) -> int:
    """Width an ALONE lane build may burst to: half the pool (never below its request), never more than the edges it has to run.
    MC2_ELASTIC_JOBS=0 turns it off; =N sets the cap. Half, not all: the next lane to arrive still gets 6 of 12 tokens at once."""
    raw = os.environ.get("MC2_ELASTIC_JOBS", "").strip()
    if raw == "0":
        return want
    cap = int(raw) if raw.isdigit() else total // 2
    cap = min(cap, total)
    if edges:
        cap = min(cap, max(want, edges))
    return max(want, cap)


class BuildTokenStarvation(RuntimeError):
    """A pooled build waited past starve_limit() for tokens: a starved pool, never a HANG (merge-1221-153327 killed a queued row as HANG)."""


def starve_limit() -> float | None:
    try:
        v = float(os.environ.get("MC2_BUILD_TOKEN_STARVE_S") or STARVE_S)
    except ValueError:
        v = STARVE_S
    return v if v > 0 else None


def _take(directory, total, limit):
    held = []
    for i in range(total):
        fh = _lock_file(Path(directory) / f"slot{i}.lock")
        if fh is not None:
            held.append(fh)
            if len(held) >= limit:
                break
    return held


def _express_place(directory, live, total: int, width: int):
    """The lock of a free express place, or None. All builds together never run more than one place's width above the pool."""
    at_work = sum(int(rec.get(k) or 0) for _, rec in live if rec["state"] == "holder" for k in ("tokens", "borrowed", "express"))
    for i in range(EXPRESS_PLACES):
        if i and at_work + width > total:
            break
        if (fh := _lock_file(Path(directory) / f"express{i}.lock")) is not None:
            return fh
    return None


def acquire(want: int, total: int | None = None, directory: str | None = None, poll_s: float = 2.0, timeout_s: float | None = None,
            on_wait=None, sleep=time.sleep, clock=time.monotonic, *, owner=False, minimum=None, edges=None, tree=None,
            full_wait_s: float | None = None, backfill_age_s: float | None = None, quiet_wait: bool = True, elastic: bool = False,
            on_still_waiting=None, heartbeat_s: float = HEARTBEAT_S, borrow=None) -> Tokens:
    """Admit this ticket when tokens are free. The head of the queue takes its full width, or after full_wait_s whatever is free (at
    least the floor). A ticket behind the head may take its full width at once while the head cannot start; a head older than backfill_age_s starts with AGED_FLOOR.
    A timeout returns an empty set and abandons the ticket. quiet_wait=False skips the quiet-XTX lease wait (the ssh pool: an ssh call is not an XTX build).
    elastic=True: a lane build that is ALONE in the pool (no other holder or waiter) also takes free tokens up to elastic_width(total, want, edges),
    so an idle host is not left at -j4 of 12 while one cold build runs; any later arrival still finds at least half the pool free.
    Merge reserve (BUILD_POOL's third number, merge_reserve()): lane, owner and warm builds together never hold more than total - reserve,
    and an elastic burst is half of that lane share; a merge build (MC2_BOX_MERGE=1) starts at once with what is free (at least the floor,
    or the reserve where that is smaller: lanes can never take it), instead of waiting full_wait_s for the whole pool (12-17 bench: a merge waited 60 s for -j28).
    on_still_waiting(total, busy, waited_s) is called every heartbeat_s while queued (busy = tokens held by admitted builds).
    borrow: a function that says whether the host lets lanes use the merge reserve now (build_borrow.host_free). The head may then start in places of
    the reserve that no merge build uses. It locks none of them, so a merge build finds them free; the caller must run a build_borrow.Keeper, which
    stops the build's next steps while a merge build is there.
    A lane or merge build with 1 to EXPRESS_EDGES `edges` that does not get its tokens at a look takes an express place when one is free.
    """
    total = total or pool_size()
    directory = directory or token_dir()
    full_wait_s = FULL_WAIT_S if full_wait_s is None else full_wait_s
    backfill_age_s = BACKFILL_AGE_S if backfill_age_s is None else backfill_age_s
    os.makedirs(directory, exist_ok=True)
    reserve = merge_reserve(total)
    is_merge = is_merge_build()
    lane_cap = total if is_merge else total - reserve
    ceiling = min(lane_cap, OWNER_TOKENS) if owner else lane_cap
    want = max(1, min(want, ceiling))
    if is_merge and reserve:
        full_wait_s = 0.0   # the reserve guarantees a useful width now; ninja's -j is fixed for the run, so waiting buys nothing
    if edges == 0:   # LOWER BOUND only: ninja -n misses edges dirtied after restat/generator steps (2 reported with 100+ dirty, W135 13:36 -j2); never cap width by it
        want = 1
    floor = min(want, build_floor() if minimum is None else minimum)
    if is_merge and reserve:
        floor = min(floor, reserve)   # 12-22 `24 8 6`: lanes may hold all but the reserve, so a floor above it (8 > 6) left a merge with nothing at all
    warm = os.environ.get('_MC2_WARM_BUILD') == '1'
    small = bool(edges) and edges <= EXPRESS_EDGES and not (owner or warm)
    start, announced, head_since = clock(), False, None
    last_beat, busy = start, 0
    # Builds never wait on the quiet-XTX lease (owner 12-11 22:50): they run BELOW_NORMAL on the compile cores, off the game cores. `quiet_wait` is kept for callers and ignored.
    ticket, held = None, []
    try:
        with _queue_lock(directory):
            record = _base_record(state="waiter", requested=want, owner=owner, edges=edges, tree=tree)
            path, ticket = _new_ticket(directory, record)
        at_head = True
        while True:
            may_borrow = bool(borrow and reserve and at_head and not (is_merge or owner or warm) and borrow())   # outside the lock: it looks at processes
            with _queue_lock(directory):
                live = _live_tickets(directory)
                busy =sum(int(rec.get("tokens") or 0) for _, rec in live if rec["state"] == "holder")
                waiters = _ordered_waiters(live)
                position = next((i for i, (p, _) in enumerate(waiters) if p == path), None)
                room = total if is_merge else max(0, lane_cap - _lane_held(live))
                if position == 0:
                    head_since = clock() if head_since is None else head_since
                    held = _take(directory, total, min(want, room)) if room else []
                    least = min(floor, AGED_FLOOR) if time.time() - waiters[0][1]["created"] >= backfill_age_s else floor
                    ok = len(held) >= want or (clock() - head_since >= full_wait_s and len(held) >= least)
                    burst = min(room, elastic_width(lane_cap, want, edges)) if elastic and not warm and not owner and not is_merge else want
                    if ok and burst > len(held) and not any(p != path and rec["state"] in ("holder", "waiter") and not rec.get("express") for p, rec in live):
                        held += _take(directory, total, burst - len(held))
                elif position is not None and not warm:
                    # Backfill only while the head cannot start with what is free right now; never jump a head that could.
                    head_since = None
                    held = _take(directory, total, total)
                    free = len(held) if waiters[0][1].get("merge") else min(len(held), room)   # the merge reserve is no room for a lane at the head
                    ok = len(held) >= want and want <= room and waiters[0][1].get("requested", 1) > free
                    for fh in held[want:]:
                        fh.close()
                    held = held[:want]
                else:
                    head_since, ok = None, False
                at_head = position == 0
                if not ok and at_head and may_borrow and want <= lendable(live, total, reserve):
                    record.update(state="holder", tokens=0, borrowed=want, admitted=time.time())
                    _write_ticket(ticket, record)
                    for fh in held:
                        fh.close()
                    result = Tokens([], clock() - start, total, ticket)
                    result.borrowed, result.record, result.directory = want, record, directory
                    ticket, held = None, []
                    return result
                if not ok and small and (place := _express_place(directory, live, total, min(want, EXPRESS_WIDTH))):
                    record.update(state="holder", tokens=0, express=min(want, EXPRESS_WIDTH), admitted=time.time())
                    _write_ticket(ticket, record)
                    result = Tokens([], clock() - start, total, ticket)
                    result.express, ticket = (place, record["express"]), None
                    return result   # `held`, less than it asked for, goes back in the finally
                if ok:
                    record.update(state="holder", tokens=len(held), admitted=time.time())
                    _write_ticket(ticket, record)
                    result = Tokens(held, clock() - start, total, ticket)
                    result.burst = len(held) > want
                    ticket, held = None, []  # ownership transferred to Tokens
                    return result
                for fh in held:
                    fh.close()
                held = []
            if not announced and on_wait:   # before the deadline check: on a busy PC a short timeout_s can be over at the first look
                on_wait(total)
                announced = True
            if timeout_s is not None and clock() - start >= timeout_s:
                return Tokens([], clock() - start, total)
            if on_still_waiting and clock() - last_beat >= heartbeat_s:
                last_beat = clock()
                on_still_waiting(total, busy, last_beat - start)
            sleep(poll_s)
    finally:
        for fh in held:
            fh.close()
        if ticket is not None:
            ticket.close()


def _width_of(command):
    """(index of the width token, requested width, form) in a build command line, or None."""
    for i, a in enumerate(command):
        if a == "--parallel" and i + 1 < len(command) and command[i + 1].lstrip("j").isdigit():
            return i + 1, int(command[i + 1].lstrip("j")), "parallel"
        if re.fullmatch(r"-j\d+", a):
            return i, int(a[2:]), "j"
    return None


def _build_tree_and_targets(command):
    """(tree, targets) of a `cmake --build <tree> --target ...` or `ninja -C <tree> ...` command line."""
    if "--build" in command:
        targets = []
        if "--target" in command:
            for a in command[command.index("--target") + 1:]:
                if a.startswith("-"):
                    break
                targets.append(a)
        i = command.index("--build")
        return (command[i + 1] if i + 1 < len(command) else None), targets
    if "-C" in command and command.index("-C") + 1 < len(command):
        i = command.index("-C")
        return command[i + 1], [a for a in command[i + 2:] if not a.startswith("-")]
    return None, []


def _pooled_acquire(want, label, **kw) -> Tokens:
    """acquire() for the pooled_* helpers: announce the queue, print a heartbeat every HEARTBEAT_S (the row watchdog must never read a
    queue wait as a HANG: merge-1221-153327), and raise BuildTokenStarvation past starve_limit() instead of waiting forever."""
    cap = starve_limit()
    tokens = acquire(want, timeout_s=cap,
                     on_wait=lambda total: print(f"[build-tokens] host pool of {total} jobs is busy; queued for {label}", flush=True),
                     on_still_waiting=lambda total, busy, waited: print(
                         f"[build-tokens] still queued for {label} ({busy}/{total} busy, waited {waited:.0f}s)", flush=True), **kw)
    if not len(tokens):
        msg = (f"[build-tokens] BUILD-TOKEN STARVATION: {label} queued {tokens.waited_s:.0f}s for the host pool of {tokens.total} jobs "
               f"(cap {cap:.0f}s, MC2_BUILD_TOKEN_STARVE_S); see `py -3 scripts/build_tokens.py status --lanes`")
        print(msg, flush=True)
        raise BuildTokenStarvation(msg)
    return tokens


@contextmanager
def pooled_command(command, owner=False, label="build"):
    """Run one build command line (cmake --build or ninja) inside the host pool. Yields the command with its width set to the grant,
    or unchanged when the pool is off or the build is a no-op. Under a parent's grant it only caps the width."""
    command = list(command)
    if os.environ.get("MC2_BUILD_TOKENS", "1") == "0":
        yield command
        return
    found = _width_of(command)
    if found is None:   # no width asked for: the multi-config (MSBuild) trees, which the pool does not size
        yield command
        return
    want = found[1]

    def apply(width):
        out = list(command)
        i, _, form = found
        out[i] = str(width) if form == "parallel" else f"-j{width}"
        return out

    held = os.environ.get(GRANT_ENV)
    if held and held.isdigit():
        yield apply(max(1, min(want, int(held))))
        return
    tree, targets = _build_tree_and_targets(command)
    edges = count_edges(tree, targets) if tree else None
    if edges == 0:
        yield command
        return
    with _pooled_acquire(want, label, owner=owner, edges=edges, tree=tree) as tokens:
        width = max(1, len(tokens))
        if tokens.waited_s >= 1:
            print(f"[build-tokens] {label} waited {tokens.waited_s:.0f}s, running -j{width}", flush=True)
        yield apply(width)


@contextmanager
def pooled_grant(want: int, owner=False, label="build steps"):
    """One ticket for several builds run by this process (lane_finish_check): children see MC2_POOL_GRANT and take that width
    instead of queueing again. A no-op when the pool is off or a grant is already held."""
    if os.environ.get("MC2_BUILD_TOKENS", "1") == "0" or os.environ.get(GRANT_ENV):
        yield
        return
    with _pooled_acquire(want, label, owner=owner) as tokens:
        os.environ[GRANT_ENV] = str(max(1, len(tokens)))
        try:
            yield
        finally:
            os.environ.pop(GRANT_ENV, None)


# ---- orphan visibility and reaping -------------------------------------------------------------------------------------

def _branch_of(worktree) -> str:
    try:
        git = Path(worktree) / ".git"
        gitdir = git
        if git.is_file():
            gitdir = (Path(worktree) / git.read_text(encoding="utf-8").split(":", 1)[1].strip()).resolve()
        head = (gitdir / "HEAD").read_text(encoding="utf-8").strip()
        return head[len("ref: refs/heads/"):] if head.startswith("ref: refs/heads/") else f"(detached {head[:9]})"
    except (OSError, IndexError):
        return "?"


def _ninja_log_age(worktree, tree=None, now=None):
    tree = tree or os.environ.get("MC2_NINJA_TREE") or "build64-ninja"
    path = tree if os.path.isabs(tree) else os.path.join(worktree, tree)
    try:
        return max(0.0, (now or time.time()) - os.path.getmtime(os.path.join(path, ".ninja_log")))
    except OSError:
        return None


def _claims():
    """{normalized worktree: lane name} of fresh lane-registry claims, or None when the registry cannot be read."""
    try:
        tools = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools")
        if tools not in sys.path:
            sys.path.append(tools)
        from repo_intel import lane_registry
        repo = OWNER_WORKTREE if OWNER_WORKTREE.exists() else Path(__file__).resolve().parent.parent
        data = lane_registry.list_lanes(repo)
        return {_norm(l["worktree"]): l["name"] for l in data["lanes"] if not l.get("stale") and l.get("worktree")}
    except Exception:   # noqa: BLE001 -- an unreadable registry must read as "unknown", never as "no claims"
        return None


def lanes_status(directory=None, total=None, now=None) -> dict:
    """status() with each ticket mapped to its branch, fresh lane claim ("" = none, None = registry unreadable) and .ninja_log age."""
    snap = status(directory, total)
    claims = _claims()
    for key in ("holders", "waiters", "demand"):
        for rec in snap[key]:
            wt = rec.get("worktree", "")
            rec["branch"] = _branch_of(wt)
            rec["claim"] = None if claims is None else claims.get(_norm(wt), "")
            rec["ninja_log_age_s"] = _ninja_log_age(wt, rec.get("tree"), now)
    return snap


def reap_candidates(snap, stall_s: float):
    """Holders with no live lane claim whose .ninja_log has not advanced for stall_s (no log: held at least stall_s).
    An unreadable registry (claim None) never qualifies."""
    out = []
    for rec in snap["holders"]:
        if rec.get("claim") != "" or rec["pid"] == os.getpid():
            continue
        age = rec.get("ninja_log_age_s")
        if rec["held_s"] >= stall_s and (age is None or age >= stall_s):
            out.append(rec)
    return out


def _lane_columns(rec) -> str:
    claim = "?" if rec["claim"] is None else (rec["claim"] or "NONE")
    age = rec["ninja_log_age_s"]
    return f" branch={rec['branch']} claim={claim} ninja_log_age={'n/a' if age is None else f'{age / 60:.0f}min'}"


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["status", "reap"])
    parser.add_argument("--lanes", action="store_true", help="status: map each ticket to branch, lane claim, hold time and .ninja_log age")
    parser.add_argument("--stall-min", type=float, default=30.0, help="reap: minutes without .ninja_log progress (default 30)")
    parser.add_argument("--dry-run", action=argparse.BooleanOptionalAction, default=True,
                        help="reap: list only (default); --no-dry-run (orchestrator) prints the commands to run. reap never kills anything itself")
    args = parser.parse_args(argv)
    if args.command == "reap":
        if not args.dry_run and Path(__file__).resolve().parent.parent != OWNER_WORKTREE.resolve() and os.environ.get("MC2_ORCHESTRATOR") != "1":
            sys.exit("reap: orchestrator only (run from the owner worktree, or set MC2_ORCHESTRATOR=1); --dry-run is open to everyone")
        snap = lanes_status()
        found = reap_candidates(snap, args.stall_min * 60)
        print(f"reap ({'dry-run' if args.dry_run else 'commands'}): {len(found)} orphan holder(s) of {len(snap['holders'])}; "
              f"no live lane claim and .ninja_log stalled >= {args.stall_min:g} min")
        for rec in found:
            age = rec["ninja_log_age_s"]
            print(f"  pid={rec['pid']} tokens={rec['tokens']} wt={rec['worktree']} branch={rec['branch']} held {rec['held_s'] / 60:.0f} min, "
                  f".ninja_log {'absent' if age is None else f'{age / 60:.0f} min old'}")
            print(f"    {'would run' if args.dry_run else 'run'}: taskkill /PID {rec['pid']} /T /F   (check the pid is that worktree's ninja_build.py first)")
        return 0
    snapshot = lanes_status() if args.lanes else status()
    cols = _lane_columns if args.lanes else (lambda rec: "")
    print(f"Pool: {snapshot['pool_size']} tokens; per-build floor: {snapshot['build_floor']}")
    for holder in snapshot["holders"]:
        print(f"Holder pid={holder['pid']} worktree={holder['worktree']} tokens={holder['tokens']}"
              f"{''.join(f' {k}={holder[k]}' for k in ('borrowed', 'express') if holder.get(k))} held for {holder['held_s']:.1f}s{cols(holder)}")
    for position, waiter in enumerate(snapshot["waiters"], 1):
        print(f"Waiter {position} pid={waiter['pid']} worktree={waiter['worktree']} requested={waiter['requested']} "
              f"waiting for {waiter['waiting_s']:.1f}s{cols(waiter)}")
    for d in snapshot["demand"]:
        print(f"Demand pid={d['pid']} worktree={d['worktree']} (waiting for its tree lock) for {d['waiting_s']:.1f}s{cols(d)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

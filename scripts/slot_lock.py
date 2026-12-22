"""slot_lock -- the hard lock on a slot worktree (A:/Games/mc2-slotNN). Owner 12-17 12:08: "hard caps on all of these issues. they cannot be
allowed to reoccur. lanes need to be locked from merge slot overrides".

12-17: lane 202 was dispatched into mc2-slot03 at 11:33; at 11:36 merge-1217-113612 took the same slot, cherry-picked its stack over the live
lane's tree, its ninja waited 12 min on the lane's tree lock (905 s), contracts timed out, the merge died, and at 11:56 the dispatcher
"released" slot03 under the lane ("its merge session is finished") and the merge checked out origin/main there: the lane's worktree was wiped.

One record per slot: <ops>/state/slot-locks/<mc2-slotNN>.json {"kind": "lane"|"merge", "brief", "pid", "branch", "at"}.
Every path that acquires, releases, checks out, resets, cleans or deletes a slot worktree calls check() first (tools/lane_slot.py acquire/
release/discard/refresh-free, tools/ops/dispatch.py launch/release/reap, tools/ops/merge_run.py prepare and every reset, scripts/ninja_build.py
warm --base). check() raises SlotLocked while a LIVE LANE owns the slot and the actor is not that lane, and records the alarm
`slot_override_refused` (state/guard-alarms/, surfaced in NOW by the watchdog) plus a W135 line. There is no override switch.

A lane owner is live while its brief is still in queue/running naming the slot and its pid is alive (or not known yet: `starting` younger than
STARTING_GRACE_S, `manual`/blank = hand-started, live until it finishes). A queue/running brief naming the slot is an owner even with no
record (hand-started lanes, a lost record): the lock fails closed. A dead pid owns nothing (dispatch reaps that lane: tools/ops/dispatch.py).

Merges use only MERGE_SLOTS and lanes never get them: a merge never borrows a lane slot (if no merge slot is free the merge waits).
"""
from __future__ import annotations

import json
import os
import re
import time
from datetime import datetime
from pathlib import Path

MERGE_SLOTS = ("slot01", "slot02")   # the only slots a merge window (claude/merge-MMDD-HHMM[SS]) may claim; lanes never get them
MERGE_BRANCH = re.compile(r"merge-\d{4}-\d{4,6}\b")   # same as dispatch.MERGE_WINDOW
STARTING_GRACE_S = 15 * 60   # a `pid: starting` brief older than this never got its pid: the launch died
ALARM_TTL_S = 3600           # the watchdog shows a guard alarm this long after its last firing
SLOT_NAME = re.compile(r"(?:mc2-)?(slot\d\d)$", re.I)


class SlotLocked(SystemExit):
    """A live lane owns the slot. A SystemExit so a CLI caller exits non-zero with the message; library callers catch it by name."""


def ops_dir(ops=None) -> Path:
    """MC2_SLOT_LOCK_OPS (test conftests point it at tmp_path) > MC2_OPS_DIR > the live ops dir."""
    return Path(ops or os.environ.get("MC2_SLOT_LOCK_OPS") or os.environ.get("MC2_OPS_DIR") or "A:/Games/mc2-ops")  # drive-path: ok


def slot_key(slot) -> str | None:
    """'slot03' for 'A:/Games/mc2-slot03', 'mc2-slot03', 'slot03'; None for anything that is not a pool slot (pool roots, temp trees)."""
    m = SLOT_NAME.search(str(slot or "").replace("\\", "/").rstrip("/").split("/")[-1])
    return m[1].lower() if m else None


LIVE_TREE = re.compile(r"^a:/games/(mc2-slot\d\d|mc2-maintools)(/|$)", re.I)   # the live pool + the live tools tree
GIT_MUTATIONS = {"reset", "checkout", "switch", "clean", "cherry-pick", "merge", "rebase", "stash", "restore", "am", "apply", "commit", "update-ref", "pull"}
GIT_GLOBAL_WITH_ARG = {"-C", "-c", "--git-dir", "--work-tree", "--namespace", "--config-env", "--super-prefix", "--attr-source"}
GIT_GLOBAL_FLAGS = {"-p", "-P", "--paginate", "--no-pager", "--bare", "--no-replace-objects", "--no-lazy-fetch", "--literal-pathspecs",
                    "--glob-pathspecs", "--noglob-pathspecs", "--icase-pathspecs", "--no-optional-locks", "--no-advice", "--exec-path"}


def is_live_tree(path) -> bool:
    return bool(LIVE_TREE.match(os.path.normpath(str(path or "")).replace("\\", "/") + "/"))


def git_verb(args) -> str | None:
    """The git subcommand after the global options (`-c k=v reset` -> reset; Astra #62: the first non-dash argument was `k=v`). None when an
    unrecognised global option comes first: the verb cannot be known, so the caller refuses."""
    it = iter(map(str, args))
    for a in it:
        if a in GIT_GLOBAL_WITH_ARG:
            next(it, None)
        elif a.startswith("--") and a.split("=", 1)[0] in GIT_GLOBAL_WITH_ARG | {"--exec-path"}:
            continue
        elif a in GIT_GLOBAL_FLAGS:
            continue
        elif a.startswith("-"):
            return None
        else:
            return a
    return ""


def refuse_live_from_test(path, args, action: str = "git") -> None:
    """12-17 12:17-12:28: test runs (dispatch step() with the real release) detached live lane 150's slot03 four times. While pytest runs (the
    env var reaches every child), no git mutation may touch a live pool slot or the live tools tree. Raises SlotLocked (exit non-zero)."""
    if not os.environ.get("PYTEST_CURRENT_TEST") or os.environ.get("MC2_SLOT_LIVE_OK") == "1" or not is_live_tree(path):
        return
    verb = git_verb(args)
    if verb is None or verb in GIT_MUTATIONS or (verb == "worktree" and any(a in ("add", "remove", "move", "prune") for a in args)) or (verb == "branch" and any(a in ("-D", "-d", "-f", "-M", "-m") for a in args)):
        raise SlotLocked(f"slot_test_leak: {action} {' '.join(map(str, args))[:80]} on LIVE {path} from a test ({os.environ['PYTEST_CURRENT_TEST']}) refused")


def is_merge_slot(slot) -> bool:
    return slot_key(slot) in MERGE_SLOTS


def is_merge_branch(branch) -> bool:
    return bool(MERGE_BRANCH.search(str(branch or "")))


def slot_allowed(slot, branch) -> bool:
    """Merge branches only in merge slots, everything else only outside them. Non-slot paths (pool roots, temp trees) are not policed here."""
    key = slot_key(slot)
    return key is None or (key in MERGE_SLOTS) == is_merge_branch(branch)


def lock_path(slot, ops=None) -> Path:
    return ops_dir(ops) / "state" / "slot-locks" / f"mc2-{slot_key(slot)}.json"


def pid_alive(pid: int) -> bool:
    if pid <= 0:
        return False
    if os.name == "nt":
        import ctypes  # noqa: PLC0415
        k = ctypes.windll.kernel32
        k.OpenProcess.restype = ctypes.c_void_p
        h = k.OpenProcess(0x1000, False, int(pid))
        if not h:
            return False
        code = ctypes.c_ulong()
        k.GetExitCodeProcess(ctypes.c_void_p(h), ctypes.byref(code))
        k.CloseHandle(ctypes.c_void_p(h))
        return code.value == 259
    return os.path.exists(f"/proc/{int(pid)}")   # POSIX hosts only (never the PC); never os.kill (TerminateProcess on Windows)


def write(slot, kind: str, branch: str, brief: str = "", pid="", ops=None, now=None) -> Path | None:
    """Record the slot's owner (atomic replace). None for a non-slot path."""
    if slot_key(slot) is None:
        return None
    p = lock_path(slot, ops)
    p.parent.mkdir(parents=True, exist_ok=True)
    tmp = p.with_suffix(f".tmp-{os.getpid()}")
    tmp.write_text(json.dumps({"kind": kind, "brief": brief, "pid": str(pid), "branch": branch, "at": now or time.time()}), encoding="utf-8")
    os.replace(tmp, p)
    return p


class Unknown(Exception):
    """Ownership state that exists but cannot be read (Astra #61): never the same as absent."""


def read(slot, ops=None) -> dict | None:
    try:
        return read_strict(slot, ops)
    except Unknown:
        return None


def read_strict(slot, ops=None) -> dict | None:
    """The lock record; None only when there is none. Raises Unknown when it exists but cannot be read or parsed."""
    if slot_key(slot) is None:
        return None
    p = lock_path(slot, ops)
    try:
        d = json.loads(p.read_text(encoding="utf-8"))
    except FileNotFoundError:
        return None
    except (OSError, ValueError) as exc:
        raise Unknown(f"lock record {p} unreadable ({exc})") from None
    if not isinstance(d, dict):
        raise Unknown(f"lock record {p} is not an object")
    return d


def clear(slot, ops=None, branch: str | None = None) -> bool:
    """Drop the record (only when it names `branch`, if given). True when a record was removed."""
    rec = read(slot, ops)
    if rec is None or (branch is not None and rec.get("branch") != branch):
        return False
    try:
        lock_path(slot, ops).unlink()
        return True
    except OSError:
        return False


def _header(text: str) -> dict:
    """The header block (key lines up to the first blank/non-key line, as dispatch.parse_brief): first non-empty value of each key (a running
    brief repeats blank `slot:`/`pid:` template lines below the dispatcher's)."""
    h = {}
    for ln in text.splitlines():
        m = re.match(r"^([A-Za-z][\w-]*):[ \t]*(.*)$", ln)
        if not ln.strip() or not m:
            break
        k = m[1].lower()
        if m[2].strip() and k not in h:
            h[k] = m[2].strip()
    return h


def _started(h: dict, fallback: float) -> float:
    try:
        return datetime.fromisoformat(h.get("started", "")).timestamp()
    except ValueError:
        return fallback


def pid_live(pid, started: float, now: float, alive=None) -> bool:
    """A numeric pid: alive(pid). `starting`: live for STARTING_GRACE_S after `started`. Blank/`manual`/other: live (hand-started; fail closed)."""
    s = str(pid or "").strip()
    if s.isdigit():
        return (alive or pid_alive)(int(s))
    if s == "starting":
        return now - started < STARTING_GRACE_S
    return True


def running_briefs(ops=None) -> list[tuple[str, dict]]:
    """The readable queue/running briefs (an unreadable one or listing is skipped: ownership decisions use _running_strict)."""
    return _running_strict(ops)[0]


def _running_strict(ops=None) -> tuple[list[tuple[str, dict]], list[str], str]:
    """(readable briefs, names of unreadable briefs, why the dir could not be listed or '')."""
    d = ops_dir(ops) / "queue" / "running"
    out, unreadable = [], []
    try:
        files = sorted(d.glob("*.md")) if d.is_dir() else []
    except OSError as exc:
        return out, unreadable, f"cannot list {d} ({exc})"
    for f in files:
        try:
            text = f.read_text(encoding="utf-8", errors="replace")
            mtime = f.stat().st_mtime
        except FileNotFoundError:
            continue   # finished (moved to done/) between the listing and the read: confirmed absent
        except OSError:
            unreadable.append(f.stem)
            continue
        h = _header(text)
        h.setdefault("started", "")
        h["_mtime"] = mtime
        out.append((f.stem, h))
    return out, unreadable, ""


def lane_owner(slot, ops=None, alive=None, now=None) -> dict | None:
    """The live lane that owns `slot` ({kind, brief, pid, branch, src}) or None. Sources: the slot's lock record (kind lane, its brief still in
    queue/running) and every queue/running brief naming the slot. A merge record never makes the slot lane-owned. Ownership that cannot be
    read (an unlistable queue/running, an unreadable brief or lock record) fails closed (Astra #61): an owner with src `unknown` and the
    reason in `brief`, unless a readable source already names the lane."""
    key = slot_key(slot)
    if key is None:
        return None
    now = now or time.time()
    briefs, unreadable, why = _running_strict(ops)
    running = {name for name, _ in briefs} | set(unreadable)
    try:
        rec = read_strict(slot, ops)
    except Unknown as exc:
        rec, why = None, why or str(exc)
    by_name = dict(briefs)
    if rec and rec.get("kind") == "lane" and (not rec.get("brief") or rec["brief"] in running) \
            and slot_key(by_name.get(rec.get("brief"), {}).get("slot") or key) == key:   # a brief relaunched elsewhere no longer owns this slot
        h = by_name.get(rec.get("brief"), {})
        pid = rec.get("pid") or h.get("pid", "")
        if str(pid) == "starting" and str(h.get("pid", "")).isdigit():
            pid = h["pid"]   # the brief got its real pid after the record was written
        if pid_live(pid, float(rec.get("at") or now), now, alive):
            return {"kind": "lane", "brief": rec.get("brief", ""), "pid": str(pid), "branch": rec.get("branch", ""), "src": "lock"}
    for name, h in briefs:
        if slot_key(h.get("slot")) == key and pid_live(h.get("pid", ""), _started(h, h["_mtime"]), now, alive):
            return {"kind": "lane", "brief": name, "pid": h.get("pid", ""), "branch": h.get("branch", ""), "src": "running"}
    if unreadable and not why:
        why = "unreadable queue/running brief(s) " + ",".join(unreadable)
    if why:
        return {"kind": "lane", "brief": f"ownership cannot be determined: {why}", "pid": "", "branch": "", "src": "unknown"}
    return None


def alarm(name: str, detail: str, ops=None, now=None) -> None:
    """state/guard-alarms/<name>.json (the watchdog turns a fresh one into an ALARM in NOW) + a W135 line. Never raises."""
    now = now or time.time()
    try:
        d = ops_dir(ops) / "state" / "guard-alarms"
        d.mkdir(parents=True, exist_ok=True)
        p = d / f"{name}.json"
        try:
            old = json.loads(p.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            old = {}
        hits = (old.get("hits") or [])[-19:] + [{"at": now, "detail": detail[:300]}]
        p.write_text(json.dumps({"name": name, "at": now, "detail": detail[:300], "hits": hits}), encoding="utf-8")
        with (ops_dir(ops) / "W135-queue.txt").open("ab") as f:
            f.write(f"{datetime.fromtimestamp(now).strftime('%H:%M')} GUARD {name.upper()} {detail[:300]}\n".encode("utf-8"))
    except OSError:
        pass


def _caller_is(pid) -> bool:
    """True when this process is `pid` or runs under it (a lane's own tool call). Unknown -> False (fail closed)."""
    if not str(pid or "").isdigit():
        return False
    try:
        import psutil  # noqa: PLC0415
        me = psutil.Process(os.getpid())
        return int(pid) in {me.pid, *(p.pid for p in me.parents())}
    except Exception:  # noqa: BLE001
        return False


def check(slot, actor_branch: str | None, action: str, ops=None, alive=None, now=None, caller_is=None) -> None:
    """Refuse (SlotLocked + alarm slot_override_refused) when a live lane owns `slot` and the actor is not that lane. `actor_branch` None = an
    actor with no branch (a release, a refresh, the dispatcher): only the owner lane's own process tree passes then. Non-slot paths pass."""
    owner = lane_owner(slot, ops, alive, now)
    if owner is None:
        return
    if actor_branch and owner["branch"] and actor_branch == owner["branch"]:
        return
    if actor_branch is None and (caller_is or _caller_is)(owner["pid"]):
        return
    msg = (f"slot_override_refused: {action} on mc2-{slot_key(slot)} by {actor_branch or 'a branchless actor'} refused: live lane "
           f"{owner['brief'] or '?'} (branch {owner['branch'] or '?'}, pid {owner['pid'] or '?'}, from {owner['src']}) owns it")
    alarm("slot_override_refused", msg, ops, now)
    raise SlotLocked(msg)


def designation_check(slot, branch: str, action: str, ops=None, now=None) -> None:
    """Refuse a merge branch outside MERGE_SLOTS and a lane branch inside them (alarm slot_override_refused)."""
    if slot_allowed(slot, branch):
        return
    which = "a merge may use only " + ",".join(MERGE_SLOTS) if is_merge_branch(branch) else "lanes never get merge slots " + ",".join(MERGE_SLOTS)
    msg = f"slot_override_refused: {action} of mc2-{slot_key(slot)} for {branch} refused: {which}"
    alarm("slot_override_refused", msg, ops, now)
    raise SlotLocked(msg)

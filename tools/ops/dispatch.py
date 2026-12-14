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

Gates (OPERATING-MODEL section 3), all must hold: a free slot (lane_slot status), live busy slots < cap 6, class limits (3 impl / 1 integration /
1 urgent / 1 flex; busy slots the dispatcher did not start count as impl, the orchestrator launches those), ready-to-merge inventory < 3 for
impl/flex, main not RED (state/MERGE_BLOCKED blocks everything except urgent/integration).

Modes: dry = log only. wake = write state/DISPATCH-WAKE.md ("!SLOT FREE + READY: <brief>"; now.py prints it at the top of NOW.md) and nothing else.
launch = claim the slot (lane_slot acquire), start `claude -p --model M --permission-mode PM <brief>` detached in the slot, move the brief to
running/, append to W135. auto = launch when the claude CLI has its own login (`claude auth status` loggedIn), else run the on-demand user task `mc2-dispatch` (schtasks /Run, max once per 2 min, W135 TRIGGERED), else wake. Every action is one
W135 line `HH:MM DISPATCH ...`. A refused or failed launch writes state/DISPATCH-REFUSED and stops launching until the file is removed.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

HERE = Path(__file__).resolve().parent
OPS_DEFAULT = os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops")  # drive-path: ok
MAIN_ROOT = Path(os.environ.get("MC2_WD_MAIN", "A:/Games/mc2-maintools"))  # drive-path: ok
LIMITS = {"impl": 3, "integration": 1, "urgent": 1, "flex": 1}
CAP = 6
MERGE_INVENTORY_MAX = 3
NEVER = re.compile(r"^(await|draft|look|hold)", re.I)
DONE_SKIP = re.compile(r"\b(DONE|SKIP|MERGED)\b")
OWNER_HOLD = re.compile(r"\bLOOK\b")
SLOT_ROW = re.compile(r"^(slot\d+)\s+(\S.*?)\s{2,}(True|False)\s+(True|False)\s+(True|False)\s+(yes|no)\b(.*)$")
PY = ["py", "-3"] if os.name == "nt" and shutil.which("py") else [sys.executable]
NT_FLAGS = 0x08000000 | 0x00000008 | 0x00000200  # no window, detached, new process group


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
    return {"path": path, "name": path.stem, "num": int(m[1]) if m else 10**9, "header": h, "text": text,
            "class": (h.get("class") or "impl").lower()}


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
                         "stale": "STALE:" in rest})
    return rows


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
    try:
        lines = q.mq.read_text(encoding="utf-8-sig", errors="replace").splitlines()
    except OSError:
        return 0
    return len([x for x in lines if x.strip() and not x.lstrip().startswith("#") and not DONE_SKIP.search(x) and not OWNER_HOLD.search(x)])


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
    rc, out = run(["schtasks", "/Run", "/TN", TASK_NAME], 30)
    return rc == 0, (out or "").strip()[:200]


# ------------------------------------------------------------------------------------------------------------- decision (pure)
def decide(ready: list[dict], running: list[dict], slots: list[dict] | None, blocked: bool, inventory: int, refused: bool,
           alive=pid_alive) -> dict:
    """-> {"action": "launch"|"idle", "brief": b|None, "why": str, "free": [...], "skipped": [...]}. Never touches the disk."""
    def idle(why, free=(), skipped=()):
        return {"action": "idle", "brief": None, "why": why, "free": list(free), "skipped": list(skipped)}
    if refused:
        return idle("DISPATCH-REFUSED present: remove it to resume")
    if slots is None:
        return idle("lane_slot status unreadable")
    free = [s["slot"] for s in slots if s["free"]]
    busy = [s for s in slots if not s["free"] and not s["retiring"] and not s["stale"]]
    live = [r for r in running if not str(r["header"].get("pid") or "").isdigit() or alive(int(r["header"]["pid"]))]   # hand-started (pid "manual") counts until `finish`
    by_class = {c: sum(1 for r in live if r["class"] == c) for c in LIMITS}
    by_class["impl"] += max(0, len(busy) - len(live))   # busy slots the dispatcher did not start are the orchestrator's impl lanes
    if not free:
        return idle("no free slot")
    if len(busy) >= CAP:
        return idle(f"{len(busy)} live busy slots >= cap {CAP}", free)
    skipped = []
    for b in ready:
        ok, why = launchable(b)
        if not ok:
            skipped.append(f"{b['name']}: {why}")
            continue
        c = b["class"]
        over = by_class[c] >= LIMITS[c]
        if c == "impl" and over and by_class["impl"] < LIMITS["impl"] + LIMITS["flex"] and by_class["flex"] < LIMITS["flex"]:
            over = False   # the flexible slot takes a 4th impl lane
        if over:
            skipped.append(f"{b['name']}: {c} at WIP limit")
        elif blocked and c not in ("urgent", "integration"):
            skipped.append(f"{b['name']}: main RED (MERGE_BLOCKED)")
        elif inventory >= MERGE_INVENTORY_MAX and c in ("impl", "flex"):
            skipped.append(f"{b['name']}: {inventory} tips ready to merge (max {MERGE_INVENTORY_MAX}); feed the merge agent first")
        else:
            return {"action": "launch", "brief": b, "why": "slot free + READY brief", "free": free, "skipped": skipped}
    return idle("no launchable READY brief" + (f" ({'; '.join(skipped)})" if skipped else ""), free, skipped)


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
        pass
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
    rc, out = run(PY + [str(MAIN_ROOT / "tools" / "lane_slot.py"), "acquire", "--branch", branch, *branch_base_args(branch), "--no-warm"], 900, cwd=str(MAIN_ROOT))
    lines = [x.strip() for x in (out or "").splitlines() if x.strip()]
    return rc == 0 and bool(lines), (lines[-1] if lines else (out or "no output")[-160:])


def real_start(argv: list[str], cwd: str, log: Path) -> int:
    log.parent.mkdir(parents=True, exist_ok=True)
    with log.open("ab") as lf:
        p = subprocess.Popen(argv, cwd=cwd, stdin=subprocess.DEVNULL, stdout=lf, stderr=subprocess.STDOUT,  # background-launch: allow headless claude lane, no window, no focus; never the game
                             creationflags=NT_FLAGS if os.name == "nt" else 0)  # background-launch: allow headless claude lane, no window, no focus; not the game
    return p.pid


def lane_prompt(run_path: Path, branch: str, name: str) -> str:
    """The headless lane's only instruction. A `claude -p` lane has no parent to read its final report, so the hand-back step is spelled out here: lanes 11, 84 and
    90 (12-13) committed locally and exited with no READY line, and nothing in their briefs or lane-rules.md told them to write one (root cause, merge-1213h)."""
    return (f"Your lane brief is the file {run_path.as_posix()}. Read it fully, then execute it exactly; follow lane-rules.md in the ops dir. "
            f"HAND-BACK (mandatory, whatever the brief says; nobody reads your final message): commit by explicit path on branch {branch} (never push, never open a PR), "
            f"then append exactly one line to {(run_path.parent.parent.parent / 'merge-queue.txt').as_posix()} "
            f"(`echo \"READY <MM-DD> {name} {branch} <tip sha> (<summary; proofs as ABSOLUTE log path + [sha, MEASURED|ESTIMATE|NOT RUN]>)\" >> <that file>`; use HOLD-OWNER-LOOK instead of READY for a look change), "
            f"release your slot, and end with the report. A lane that exits without that line is treated as failed.")


def do_launch(q: Q, d: dict, now: float, claim=real_claim, start=real_start) -> tuple[bool, str]:
    b = d["brief"]
    h = b["header"]
    q.state.mkdir(parents=True, exist_ok=True)
    ok, slot_path = claim(h["branch"])
    if not ok:
        q.refused.write_text(f"claim failed for {b['name']}: {slot_path}\n", encoding="utf-8")
        w135(q, f"REFUSED {b['name']}: slot claim failed: {slot_path[:120]}", now)
        return False, f"claim failed: {slot_path}"
    model = h.get("model") or "sonnet"
    pm = h.get("permission-mode") or os.environ.get("MC2_DISPATCH_PERMISSION_MODE") or "auto"
    exe = shutil.which("claude") or "claude"
    scratch = Path(os.environ.get("MC2_DISPATCH_LOGS", "G:/mc2-tmp/dispatch"))  # drive-path: ok
    started = datetime.fromtimestamp(now).isoformat(timespec="seconds")
    run_path = move_brief(q, b, q.running, {"slot": Path(slot_path).name, "pid": "starting", "started": started})   # the lane reads it from here
    prompt = lane_prompt(run_path, h["branch"], b["name"])
    try:
        pid = start([exe, "-p", "--model", model, "--permission-mode", pm, prompt], slot_path, scratch / f"{b['name']}.log")
    except OSError as ex:
        run_path.replace(q.ready / run_path.name)
        q.refused.write_text(f"launch failed for {b['name']}: {ex}\n", encoding="utf-8")
        w135(q, f"REFUSED {b['name']}: launch failed: {str(ex)[:120]}; slot {slot_path} claimed, release it", now)
        return False, f"launch failed: {ex}"
    run_path.write_text(run_path.read_text(encoding="utf-8").replace("pid: starting", f"pid: {pid}", 1), encoding="utf-8")
    w135(q, f"LAUNCHED {b['name']} slot {Path(slot_path).name} pid {pid} model {model} pm {pm}", now)
    return True, f"launched {b['name']} in {Path(slot_path).name} pid {pid}"


def step(ops=OPS_DEFAULT, mode=None, now=None, slots=None, blocked=None, alive=pid_alive, claim=real_claim, start=real_start, logged_in=cli_logged_in, trigger=real_trigger) -> tuple[bool | None, str]:
    """One dispatcher pass. -> (None, '') when nothing worth reporting (idle, or the same wake already announced), else (ok, text)."""
    now = now or time.time()
    mode = (mode or os.environ.get("MC2_CW_DISPATCH") or "auto").lower()
    if mode in ("0", "off", "no", ""):
        return None, ""
    mode = {"1": "auto", "on": "auto"}.get(mode, mode)
    q = Q(ops)
    slots = read_slots() if slots is None else slots
    d = decide(read_queue(q, q.ready), read_queue(q, q.running), slots, q.blocked.exists() if blocked is None else blocked, merge_inventory(q),
               q.refused.exists(), alive)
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
        ok, txt = do_launch(q, d, now, claim, start)
        return ok, txt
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
        d = decide(read_queue(q, q.ready), read_queue(q, q.running), slots, q.blocked.exists(), merge_inventory(q), q.refused.exists())
        print(f"{d['action']}: {d['why']}" + (f" -> {d['brief']['name']}" if d["brief"] else ""))
        for s in d["skipped"]:
            print("  skipped " + s)
        return 0
    if a.cmd == "once":
        ok, txt = step(a.ops_dir, a.mode)
        print(txt or "idle")
        return 0 if ok is not False else 1
    src = next((b for b in read_queue(q, q.ready if a.cmd == "started" else q.running) if a.brief in (b["name"], b["path"].name)), None)
    if not src:
        print(f"no such brief: {a.brief}")
        return 1
    if a.cmd == "started":
        move_brief(q, src, q.running, {"slot": a.slot, "pid": a.pid or "manual", "started": datetime.now().isoformat(timespec="seconds")})
        w135(q, f"STARTED {src['name']} slot {a.slot} (by the orchestrator)")
        if q.wake.exists():
            q.wake.unlink()
    else:
        move_brief(q, src, q.done)
        w135(q, f"FINISHED {src['name']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

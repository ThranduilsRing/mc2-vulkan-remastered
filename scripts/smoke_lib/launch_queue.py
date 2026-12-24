# scripts/smoke_lib/launch_queue.py
"""The launch queue's off switch, its history and its view (A:/Games/mc2-ops/plans/launch-queue-1221/SPEC.md, sections 3 and 6).

OFF SWITCH: the file <ops>/LAUNCH-QUEUE-OFF, read at every launch. A word of PARTS in it turns off that part; a file without one (an empty
file) turns everything off. Off means the behaviour before the launch queue. `order`: who goes first, and a run that waits for its install
folder without the card. `history`: rows and view. `checks`: slice 2, and VOID for a run whose card was taken away.
HISTORY: <ops>/state/launch-history.jsonl, one JSON row per hold of the card (and per run that never got it). A time nobody observed is null,
never a guess. While a run is open its row stands in <ops>/state/launch-open/; the next launch closes the rows of runs that were killed
(ENV:runner-died, ENV:machine-restart). Writing it never stops a run. `launch_queue.py [hours]` sums it up.
VIEW: <ops>/state/LAUNCH-QUEUE.txt, rewritten when the line changes; `host_lease.py line` prints it live.
NO TIMING (owner 12-23 15:20: "I don't think we need any more 4k speed numbers"): while the file <ops>/NO_TIMING exists, a run of class timing
asks for no card: refuse_timing() ends it at once, naming the line its report writes and the file. Every other class, 4K pictures too, is untouched.
"""
from __future__ import annotations

import atexit
import json
import os
import re
import socket
import subprocess
import sys
import time
from pathlib import Path

try:
    from . import child_registry, host_lease
except ImportError:                       # imported as a top-level module from scripts/, or by host_lease.py running as a script
    import child_registry                 # type: ignore
    import host_lease                     # type: ignore

PARTS = frozenset({"order", "history", "checks", "guard", "headless", "refuse", "wait"})
HISTORY_MAX = 5 * 2**20
FIELDS = ("id", "class", "lane", "sha", "exe_sha", "install", "seal", "tool", "host", "batch", "queued", "checked", "granted", "game_start",
          "ready", "game_exit", "released", "wait_s", "card_s", "waited_behind", "outcome", "reason", "log", "rerun_of", "contended")
CLASSES = {"run_visual_capture": "look", "capture": "look", "run_frame_sequence": "look", "capture_vfx_oracle": "look", "run_tool_capture": "look",
           "profile_4k": "timing", "measure": "timing", "tracy_capture_compare": "timing", "run_battle_bench": "timing"}
NO_TIMING_LINE = "timing: not run, owner 12-23 15:20"
_warned = False


class RunRefused(host_lease.HostLeaseBusy):
    """The lane has had its game runs (orchestration repo, tools/ops/run_budget.py). Not a busy card: the text says what to do instead of asking again."""
    rc = host_lease.QUIET_RC


class TimingRefused(host_lease.HostLeaseBusy):
    """<ops>/NO_TIMING exists: a timing run ends before it asks for the card. Not a busy card: waiting or asking again changes nothing."""
    rc = host_lease.QUIET_RC


def ops_dir() -> Path:
    return Path(os.environ.get("MC2_OPS_DIR") or "A:/Games/mc2-ops")  # drive-path: ok the ops folder, as in host_lease.lease_hog_alarm


def _private() -> bool:
    """A test (private lease file) that names no MC2_OPS_DIR: the live ops folder is not its business. Asks the variable, not redirected(): tests of the
    real host's rules replace that function, and four of them wrote rows into the live history on 12-22."""
    return bool(os.environ.get(host_lease.PATH_ENV) or "pytest" in sys.modules) and not os.environ.get("MC2_OPS_DIR")


def part_on(part: str) -> bool:
    """False when LAUNCH-QUEUE-OFF turns `part` off. A file that is there but cannot be read turns everything off: the old behaviour is the safe one."""
    if _private():
        return True
    try:
        text = (ops_dir() / "LAUNCH-QUEUE-OFF").read_text(encoding="utf-8", errors="replace")
    except FileNotFoundError:
        return True
    except OSError:
        return False
    off = PARTS & set(re.findall(r"[a-z]+", text.lower()))
    return bool(off) and part not in off


def _no_history() -> bool:
    """No rows and no view: a test without its own ops folder, the off word, or a PC that has no ops folder (every launcher writes rows since slice 1;
    on Linux "A:/Games/mc2-ops" is a relative path and would be created inside the checkout)."""
    return _private() or not ops_dir().is_dir() or not part_on("history")


def tool_name(argv0: str) -> str:
    return re.split(r"[\\/]", argv0 or "?")[-1].removesuffix(".py")


def game_class(tool: str) -> str:
    """merge, or what the tool measures; MC2_GAME_CLASS overrides. Never guessed from an install path; an unknown tool is a check."""
    merge = os.environ.get("MC2_IN_GATE") == "1" or os.environ.get("MC2_BOX_MERGE") == "1"
    return os.environ.get("MC2_GAME_CLASS") or ("merge" if merge else CLASSES.get(tool, "check"))


def refuse_timing(tool: str | None = None) -> None:
    """Raise TimingRefused when this run is of class timing and <ops>/NO_TIMING exists. No file (or a test without its own ops folder): nothing.
    A refused run has a NOT-RUN row in the history, without `granted`: the refusals can be counted there."""
    path, tool = ops_dir() / "NO_TIMING", tool or tool_name(sys.argv[0])
    if _private() or game_class(tool) != "timing" or not path.exists():
        return
    why = (f"{NO_TIMING_LINE}: {path} exists, so the owner wants no timing runs; this run asked for no card. "
           f"Write the line `{NO_TIMING_LINE}` in its report and do not ask again")
    Launch(at_exit=False, tool=tool, lane=Path.cwd().name).end("NOT-RUN", why)
    raise TimingRefused(why)


ORCH_ENV = "MC2_ORCH_ROOT"                # tests: a folder of bundles of their own
COUNTED_ENV = "MC2_RUN_COUNTED"           # the pid of the tool whose run this is: what it starts belongs to the same run
STARTS_PER_RUN = 8                        # so many games of one tool are one run
_counted = {"yes": False, "starts": 0}
_game_logs: list = []                     # (start, log file or None) of the games this process started


def _budget_tool() -> Path | None:
    """run_budget.py of the live bundle; None on a host without one, with a bundle from before it, and for a test that names no bundles of its own."""
    root = os.environ.get(ORCH_ENV)
    if not root and (os.environ.get(host_lease.PATH_ENV) or "pytest" in sys.modules):
        return None
    root = Path(root or "A:/Games/mc2-orch")   # drive-path: ok the orchestration bundles; CURRENT names the live one
    try:
        path = root / (root / "CURRENT").read_text(encoding="utf-8").strip() / "tools" / "ops" / "run_budget.py"
        return path if path.is_file() else None
    except OSError:
        return None


def game_started(log=None) -> None:
    """nofocus.spawn started a game that writes to the file object `log`."""
    name = getattr(log, "name", None)
    _game_logs.append((time.time(), name if isinstance(name, str) and os.path.isfile(name) else None))


def _game_start(games: list) -> dict:
    """{'game_start': when the first game with a log line began}; 0 when every log stayed empty: such a run is not counted (run_budget.py)."""
    seen = [t for t, log in games if not log or not os.path.isfile(log) or os.path.getsize(log)]
    return {"game_start": seen[0] if seen else 0} if games else {}


def refuse_extra(rows=None, start: bool = False, root: str = "") -> None:
    """Raise RunRefused when a lane has had its game runs and gave no reason for one more (owner 12-23 21:43). Asked once per tool, before it queues for the
    card or, headless, before the game starts. `rows`: pc_run's rows, for the whole programs that start no game; an empty list starts nothing; with `root`, its report folder, the
    counter judges the whole list at once. A merge is never asked. `start`: a game starts now.
    The rule and its ledger live in the orchestration repo. No bundle, no answer or an error there: the run goes on, with a line on stderr."""
    if rows == [] or any(os.environ.get(k) == "1" for k in ("MC2_IN_GATE", "MC2_BOX_MERGE")):
        return
    if start:
        _counted["starts"] += 1
        if _counted["starts"] > STARTS_PER_RUN:
            _counted.update(yes=False, starts=1)
    parent = os.environ.get(COUNTED_ENV, "")
    mine = not parent.isdigit() or int(parent) == os.getpid() or int(parent) not in host_lease._ancestor_pids()
    if _no_history() or not mine or (_counted["yes"] and not rows) or not (tool := _budget_tool()):
        return
    name = tool_name(sys.argv[0])
    try:
        # background-launch: allow the counter of the live bundle, windowless
        said = subprocess.run([sys.executable, str(tool), "--ops-dir", str(ops_dir()), "ask", "--pid", str(os.getpid()), "--cwd", os.getcwd(), "--tool", name,
                               "--root", root or os.environ.get("MC2_SMOKE_ARTIFACT_ROOT", ""), "--rows", *(rows or ())], capture_output=True, text=True, encoding="utf-8",
                              errors="replace", stdin=subprocess.DEVNULL, timeout=60, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    except (OSError, subprocess.SubprocessError) as exc:
        print(f"[run-budget] WARN: not counted ({exc}); the run goes on", file=sys.stderr, flush=True)
        _counted["yes"] = True   # not a minute more for each game
        return
    text = said.stdout.strip()
    if said.returncode == 3 and text:
        if not rows:
            Launch(at_exit=False, tool=name, lane=Path.cwd().name).end("NOT-RUN", text)
        raise RunRefused(text)
    if said.returncode or text:
        print(text or f"[run-budget] WARN: not counted (exit {said.returncode}); the run goes on", file=sys.stderr, flush=True)
    if not rows:
        _counted["yes"] = True
        os.environ[COUNTED_ENV] = str(os.getpid())


def _warn(exc: OSError) -> None:
    global _warned
    if not _warned:
        _warned = True
        print(f"[launch-queue] WARN: the launch history was not written ({exc}); the run goes on", file=sys.stderr, flush=True)


def record(row: dict) -> None:
    """Append one row. A test (private lease file) writes only when it names its own MC2_OPS_DIR: the live history is never touched."""
    if _no_history():
        return
    path = ops_dir() / "state" / "launch-history.jsonl"
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        if path.exists() and path.stat().st_size >= HISTORY_MAX:
            try:                          # a name of its own, and rename() instead of replace(): two runs that do this at once overwrite nothing
                os.rename(path, path.with_name(f"launch-history-{time.strftime('%Y%m%d-%H%M%S')}-{os.getpid()}-{time.monotonic_ns()}.jsonl"))
            except OSError:
                pass                      # the other run was faster, or somebody reads the file: the row goes where the name points now
        with path.open("ab") as f:        # one write in append mode: the rows of two runs never mix
            f.write((json.dumps({k: row.get(k) for k in FIELDS}, default=str) + "\n").encode("utf-8"))
    except OSError as exc:
        _warn(exc)


# ---------------------------------------------------------------- open rows
# WHY: a row is written when its run ends, so a killed run left none (slice 2). An open row is a file of its own and needs no lock: only its run
# writes it, and of the launchers that find its run dead, the one whose rename works closes it.

def _open_dir() -> Path:
    return ops_dir() / "state" / "launch-open"


def _machine_started() -> float:
    try:
        import psutil
        return psutil.boot_time()
    except Exception:  # noqa: BLE001 unknown: then the runner simply died
        return 0.0


def close_dead() -> None:
    """Write the rows of runs whose process is gone. Never raises."""
    if _no_history():
        return
    try:
        files = list(_open_dir().glob("*.json"))
    except OSError:
        return
    for path in files:
        held = host_lease._read(path)
        if not held or host_lease._holder_alive(held):
            continue
        mine = path.with_suffix(f".closing-{os.getpid()}")
        try:
            os.replace(path, mine)
        except OSError:
            continue                      # another launcher was faster
        row = held.get("row") if isinstance(held.get("row"), dict) else {}
        try:
            restart = _machine_started() > float(row.get("queued") or 0) > 0
        except (TypeError, ValueError):
            restart = False
        record({**row, "outcome": "ENV:machine-restart" if restart else "ENV:runner-died",
                "reason": f"the runner (pid {held.get('pid')}) ended without closing its row"})
        try:
            mine.unlink()
        except OSError:
            pass


class Launch:
    """One hold of the card: its history row, written once by end(). A run that ends without saying how is UNCLEAR, never a pass."""

    def __init__(self, at_exit: bool = True, **known):
        tool = known.get("tool") or tool_name(sys.argv[0])
        self.row = {"class": game_class(tool), "host": socket.gethostname(), "batch": os.environ.get(host_lease.BATCH_ENV) or None,
                    "queued": round(time.time(), 1), **known, "tool": tool}   # wait_s and waited_behind: null until a wait was measured
        self.row.setdefault("id", f"{self.row['queued']:.0f}-{os.getpid()}")
        self.open = True
        self._games = len(_game_logs)     # the games that start from here on are this row's
        self._since = None                # this run itself holds the card since then
        close_dead()
        self.note()
        if at_exit:
            atexit.register(self.end, "UNCLEAR", "the run ended without a verdict")

    def _file(self) -> Path:
        return _open_dir() / f"{self.row['id']}-{id(self):x}.json"

    def note(self, **more) -> None:
        self.row.update({k: round(v, 1) if isinstance(v, float) else v for k, v in more.items()})
        if not self.open or _no_history():
            return
        try:
            _open_dir().mkdir(parents=True, exist_ok=True)
            path = self._file()
            tmp = path.with_suffix(".tmp")
            tmp.write_text(json.dumps({"pid": os.getpid(), "created": child_registry.process_create_time(os.getpid()), "row": self.row}, default=str),
                           encoding="utf-8")
            host_lease._retry_file_change(os.replace, tmp, path)
        except OSError as exc:
            _warn(exc)

    def waited(self, seconds: float, behind: dict) -> None:
        """Add a wait: how long, and {whom or what it waited for: seconds}."""
        total = dict(self.row.get("waited_behind") or {})
        for who, s in behind.items():
            total[who] = round(total.get(who, 0) + s, 1)
        self.note(wait_s=float(self.row.get("wait_s") or 0) + seconds, waited_behind=total)

    def granted(self) -> None:
        now = time.time()
        member = self.row["batch"] and self.row["tool"] != "batch"      # its card belongs to the batch's holder, which has a row of its own
        self._since = None if member else now
        self.note(granted=now)

    def released(self) -> None:
        """The card is given back. A run that had it twice (a busy install folder) counts both times."""
        if self._since is not None:
            now, since, self._since = time.time(), self._since, None
            self.note(released=now, card_s=float(self.row.get("card_s") or 0) + now - since, **({} if self.row.get("game_start") else _game_start(_game_logs[self._games:])))

    def end(self, outcome, reason: str = "") -> None:
        if self.open:
            self.released()
            self.open = False
            record({**self.row, "outcome": outcome, "reason": reason[:300]})
            try:
                self._file().unlink(missing_ok=True)
            except OSError:
                pass


def publish(text: str) -> None:
    """LAUNCH-QUEUE.txt. Never raises and never waits: a view that is one change behind harms nobody."""
    if _no_history():
        return
    path = ops_dir() / "state" / "LAUNCH-QUEUE.txt"
    tmp = path.with_name(f"{path.name}.{os.getpid()}.tmp")
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        tmp.write_text(text + "\n", encoding="utf-8")
        os.replace(tmp, path)
    except OSError:
        try:
            tmp.unlink(missing_ok=True)
        except OSError:
            pass


def summary(hours: float = 24.0) -> str:
    """Waiting and card time per class from the history. Rows of slice 2 have no wait_s: theirs is granted minus checked (or queued)."""
    since, by = time.time() - hours * 3600, {}
    for path in sorted((ops_dir() / "state").glob("launch-history*.jsonl")):
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            try:
                r = json.loads(line)
                if float(r.get("queued") or 0) < since:
                    continue
            except (ValueError, TypeError, AttributeError):
                continue
            s = by.setdefault(str(r.get("class")), {"waits": [], "card": 0.0, "load": 0.0, "bad": {}, "behind": {}})
            wait, card = r.get("wait_s"), r.get("card_s")
            if wait is None and r.get("granted"):
                wait = max(0.0, r["granted"] - max(r.get("checked") or 0, r["queued"]))
            if wait is not None and (r.get("tool") == "batch" or not r.get("batch")):
                s["waits"].append(wait)
            if card is None and r.get("granted") and r.get("released"):
                card = r["released"] - r["granted"]
            s["card"] += card or 0
            if r.get("ready") and r.get("game_start"):
                s["load"] += r["ready"] - r["game_start"]
            if r.get("outcome") not in ("PASS", None):
                s["bad"][r["outcome"]] = s["bad"].get(r["outcome"], 0) + 1
            for who, sec in (r.get("waited_behind") or {}).items():
                s["behind"][who] = s["behind"].get(who, 0) + sec
    out = [f"game launches of the last {hours:g} h (runs inside a batch wait with the batch)"]
    for cls, s in sorted(by.items()):
        w = sorted(s["waits"])
        top = ", ".join(f"{who} {sec:.0f} s" for who, sec in sorted(s["behind"].items(), key=lambda kv: -kv[1])[:3])
        out.append(f"{cls}: {len(w)} waits, median {w[len(w) // 2] if w else 0:.0f} s, longest {w[-1] if w else 0:.0f} s, total {sum(w) / 60:.1f} min; "
                   f"card {s['card'] / 60:.1f} min, {s['load'] / 60:.1f} of it seen loading; not PASS: {s['bad'] or 'none'}; waited for: {top or '-'}")
    return "\n".join(out)


if __name__ == "__main__":
    print(summary(float(sys.argv[1]) if len(sys.argv) > 1 else 24.0))

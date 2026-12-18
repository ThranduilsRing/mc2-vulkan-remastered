"""The scheduled nightly/weekly gate is RETIRED (owner 12-17 21:03: "personally idk why we have the nightly. we are just merging and
running all of the tests"; 12-16 08:05 LAPTOP = MC1 PORT ONLY; 12-17 12:08 hard caps "they cannot be allowed to reoccur").

Incidents: 12-17 13:03 and 20:56 a test leak on an old mc1-port tooling tree started a real ClaudeWatch farm job that ran
`tools/laptop_gate.py nightly` -> merge_gate --nightly on the PC and popped console windows on the owner's desktop.

Every entry point (laptop_gate nightly/--nightly/--weekly, pc_nightly, merge_gate --nightly/--weekly) refuses unconditionally: there is
no opt-in. It prints a loud REFUSED line, appends an ALARM line to W135-queue.txt plus the guard alarm
state/guard-alarms/nightly_gate_refused.json, and exits nonzero (REFUSED_RC). Re-enabling needs an owner directive and a code change.
"""
import json
import os
import sys
import time
from pathlib import Path

LIVE_OPS = "A:/Games/mc2-ops"   # drive-path: ok
RULE = ("nightly gate RETIRED (owner 12-17 21:03; 12-16 08:05 LAPTOP = MC1 PORT ONLY; 12-17 12:08 hard caps); "
        "per-merge gates run the tests, unmapped files force the full contracts set")
REFUSED_RC = 4
ALARM = "nightly_gate_refused"


def refuse(who, ops=None):
    """Print REFUSED, raise the alarm (W135 ALARM line + guard-alarms json), return REFUSED_RC. Tests set MC2_NIGHTLY_GUARD_OPS."""
    msg = f"{who}: nightly gate REFUSED: {RULE}"
    print("=" * 100, file=sys.stderr, flush=True)
    print(msg, file=sys.stderr, flush=True)
    print("=" * 100, file=sys.stderr, flush=True)
    print(msg, flush=True)
    try:
        ops = Path(ops or os.environ.get("MC2_NIGHTLY_GUARD_OPS") or LIVE_OPS)
        ops.mkdir(parents=True, exist_ok=True)
        with (ops / "W135-queue.txt").open("ab") as f:
            f.write(f"{time.strftime('%m-%d %H:%M')} ALARM NIGHTLY_GATE_REFUSED pid={os.getpid()} ppid={os.getppid()} "
                    f"argv={' '.join(sys.argv)[:200]} :: {msg[:300]}\n".encode("utf-8"))
        d = ops / "state" / "guard-alarms"
        d.mkdir(parents=True, exist_ok=True)
        p = d / f"{ALARM}.json"
        try:
            old = json.loads(p.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            old = {}
        now = time.time()
        hits = (old.get("hits") or [])[-19:] + [{"at": now, "detail": msg[:300]}]
        p.write_text(json.dumps({"name": ALARM, "at": now, "detail": msg[:300], "hits": hits}), encoding="utf-8")
    except OSError:
        pass
    return REFUSED_RC


def check(who, ops=None):
    """Always refuses (nonzero rc): the nightly is retired. Tests of the retired code paths monkeypatch this to 0 in-process."""
    return refuse(who, ops)

"""Verdict for tests/pilot/swap3.pilot: three possess/release swaps keep the lance order state.

Usage: pilot_swap3_verdict.py <out-dir>/mc2_01_pilot.log   (exit 0 PASS, 1 FAIL)
"""
import re
import sys

EVENT = re.compile(r"\[PILOT v1\] tick=(\d+) event=(\w+)(.*)")
LANCE = re.compile(r"at=(\w+) part=(-?\d+) cur=(-?\d+) last=(-?\d+)")
CRASH = re.compile(r"assertion failed|(?<!\w)assert\(|access violation|unhandled exception|fatal error|EXCEPTION_|crash dump", re.I)
SWAPS = 3


def _last(rows):
    """The remembered order per mech: cur drops to 0 when a move completes, last is the kept state."""
    return {part: last for part, (_cur, last) in rows.items()}


def verdict(lines):
    """Return a list of failure strings; empty means PASS."""
    fails = []
    seq = []        # ("possess"|"release"|"view:<name>")
    lance = {}      # (at, ordinal) -> {part: (cur, last)}
    counts = {"possess": 0, "release": 0}
    sent1 = 0       # recipients of the successful move dispatch during swap #1
    refused1 = False
    for ln in lines:
        if CRASH.search(ln):
            fails.append("crash/assert token: " + ln.strip()[:120])
        m = EVENT.search(ln)
        if not m:
            continue
        ev, rest = m.group(2), m.group(3)
        if ev in counts:
            counts[ev] += 1
            seq.append(ev)
        elif ev == "view":
            v = re.search(r"view=(\w+)", rest)
            if v:
                seq.append("view:" + v.group(1))
        elif ev == "lance" and counts["possess"] == 1 and counts["release"] == 0:
            d = re.search(r"order=move mechs=(\d+)", rest)
            if d:
                sent1 += int(d.group(1))
            elif re.search(r"order=move refused", rest):
                refused1 = True
        elif ev == "lance_orders":
            r = LANCE.search(rest)
            if r:
                at = r.group(1)   # the possess rows print before event=possess, the release rows after event=release
                ordinal = counts[at] + (1 if at == "possess" else 0)
                lance.setdefault((r.group(1), ordinal), {})[r.group(2)] = (r.group(3), r.group(4))
    for k in ("possess", "release"):
        if counts[k] != SWAPS:
            fails.append("event=%s count %d, want %d" % (k, counts[k], SWAPS))
    if fails and counts["possess"] != SWAPS:
        return fails
    # each swap: possess, view=cockpit, view=tactical, release (other views in between are allowed)
    for n in range(1, SWAPS + 1):
        a = [k for k, e in enumerate(seq) if e == "possess"][n - 1]
        b = next((k for k in range(a, len(seq)) if seq[k] == "release"), len(seq))
        views = [e for e in seq[a:b] if e.startswith("view:")]
        if "view:cockpit" not in views or "view:tactical" not in views[views.index("view:cockpit"):]:
            fails.append("swap %d: possess -> view=cockpit -> view=tactical -> release order not found" % n)
    want = [("possess", 1), ("release", 1), ("possess", 2), ("possess", 3), ("release", 2), ("release", 3)]
    for key in want:
        if not lance.get(key):
            fails.append("no event=lance_orders rows at=%s #%d" % key)
    if not fails:
        if sent1 <= 0:
            fails.append("no successful F2 move dispatch with recipients during swap 1" + (" (refused)" if refused1 else ""))
        if lance[("possess", 1)] == lance[("release", 1)]:
            fails.append("lancemate rows unchanged between possess#1 and release#1 (F2 order not observed)")
        ref = ("release", 1)
        for b in (("possess", 2), ("release", 2), ("possess", 3), ("release", 3)):
            if _last(lance[ref]) != _last(lance[b]):
                fails.append("lancemate rows differ: %s#%d vs %s#%d" % (ref + b))
    return fails


def main(argv):
    if len(argv) != 2:
        print("usage: pilot_swap3_verdict.py <mc2_01_pilot.log>")
        return 2
    with open(argv[1], encoding="utf-8", errors="replace") as f:
        fails = verdict(f.read().splitlines())
    print("PILOT-SWAP3 " + ("FAIL: " + "; ".join(fails) if fails else "PASS"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

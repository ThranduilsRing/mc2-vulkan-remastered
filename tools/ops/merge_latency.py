#!/usr/bin/env python3
"""merge_latency - READY -> pushed latency per lane (owner 12-14 07:40: fast merges, MERGE_SLOW alarm at > 30 min).

  py -3 tools/ops/merge_latency.py record --item <lane item> --sha <push sha> [--ready-ts EPOCH]
      append one row to <ops>/state/merge-latency.csv: date,item,ready_ts,pushed_ts,minutes,sha. The READY time is the first time the dispatcher
      saw that item's READY line (state/dispatch.json ready_seen; merge-queue lines carry no time of day), or --ready-ts when given.
  py -3 tools/ops/merge_latency.py finish --sha <push sha> <item>...
      the merge session's last step per push: record() each item AND flip its open `READY <date> <item> ...` merge-queue line to `DONE(<sha>) ...`
  py -3 tools/ops/merge_latency.py summary      one line: today's count / median / max minutes + open READY items older than the SLA
"""
from __future__ import annotations

import argparse
import csv
import json
import os
import statistics
import sys
import time
from datetime import datetime
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import merge_queue  # noqa: E402

OPS_DEFAULT = os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops")  # drive-path: ok
SLA_MIN = 20   # owner 12-16 15:16: a merge takes 20 min (was 30)
HEADER = ["date", "item", "ready_ts", "pushed_ts", "minutes", "sha"]


def csv_path(ops) -> Path:
    return Path(ops) / "state" / "merge-latency.csv"


def split_selector(item: str) -> tuple[str, str]:
    """`item` or `item:reviewed_sha` (the merge-queue selector) -> (bare item, sha prefix or '')."""
    bare, _, sha = item.partition(":")
    return bare, sha.strip().lower()


def ready_ts_for(ops, item: str) -> float | None:
    """First-seen time of the READY line for `item` (survives the line leaving the queue for 1 day). `item:sha` picks the line carrying that
    reviewed sha (a re-queued item has several); no sha, or no line with it, falls back to the earliest line of the item."""
    item, sha = split_selector(item)
    try:
        seen = json.loads((Path(ops) / "state" / "dispatch.json").read_text(encoding="utf-8")).get("ready_seen") or {}
    except (OSError, ValueError):
        return None
    mine = [v for v in seen.values() if v.get("item") == item and "first" in v]
    if sha:
        exact = [v for v in mine if sha in str(v.get("line", "")).lower() or any(t.startswith(sha) or sha.startswith(t) for t in str(v.get("line", "")).lower().split() if len(t) >= 7)]
        mine = exact or mine
    ts = [float(v["first"]) for v in mine]
    return min(ts) if ts else None


def record(ops, item: str, sha: str, now: float | None = None, ready_ts: float | None = None) -> dict:
    now = now or time.time()
    ready = ready_ts if ready_ts is not None else ready_ts_for(ops, item)   # takes `item` or `item:sha`
    item = split_selector(item)[0]   # the CSV keys on the bare item (9 of 15 12-16 rows were blank because the selector string never matched)
    row = {"date": datetime.fromtimestamp(now).strftime("%Y-%m-%d"), "item": item, "ready_ts": f"{ready:.0f}" if ready else "",
           "pushed_ts": f"{now:.0f}", "minutes": f"{(now - ready) / 60:.1f}" if ready else "", "sha": sha[:12]}
    p = csv_path(ops)
    p.parent.mkdir(parents=True, exist_ok=True)
    new = not p.exists() or p.stat().st_size == 0
    with p.open("a", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=HEADER)
        if new:
            w.writeheader()
        w.writerow(row)
    return row


def flip_done(ops, items: list[str], sha: str) -> list[str]:
    """Flip the open READY or CLAIMED line of each item (`<item>` or `<item>:<reviewed sha>`; the sha keys the entry when an item was re-queued) in
    merge-queue.txt to `DONE(<sha12>)`; the transition and its parser are merge_queue.py's. -> items flipped."""
    return [e.item for e in merge_queue.done(ops, sha, items)]


def rows(ops) -> list[dict]:
    try:
        with csv_path(ops).open(newline="", encoding="utf-8") as f:
            return list(csv.DictReader(f))
    except OSError:
        return []


def _backfill_minutes(ops, r: dict) -> float | None:
    """A row written without its READY time (old `item:sha` selector bug): recompute from the dispatcher's first-seen time."""
    ready = float(r["ready_ts"]) if (r.get("ready_ts") or "").strip() else ready_ts_for(ops, r["item"])
    return (float(r["pushed_ts"]) - ready) / 60 if ready else None


def stats(ops, now: float | None = None, since_s: float | None = None) -> dict:
    """Latency rows pushed today (local date), or within the last `since_s` seconds. -> {n, median, max, slow: [item...]} in minutes."""
    now = now or time.time()
    today = datetime.fromtimestamp(now).strftime("%Y-%m-%d")
    mins, slow = [], []
    for r in rows(ops):
        try:
            if since_s is not None:
                if now - float(r["pushed_ts"]) > since_s:
                    continue
            elif r["date"] != today:
                continue
            m = float(r["minutes"]) if (r.get("minutes") or "").strip() else _backfill_minutes(ops, r)
        except (KeyError, ValueError, TypeError):
            continue
        if m is None:
            continue
        mins.append(m)
        if m > SLA_MIN:
            slow.append(r["item"])
    return {"n": len(mins), "median": statistics.median(mins) if mins else None, "max": max(mins) if mins else None, "slow": slow}


def open_waiting(ops, lines: list[str], now: float | None = None) -> list[tuple[str, float]]:
    """Open READY lines (merge-queue text) with their wait in minutes, from the dispatcher's first-seen times."""
    import hashlib  # noqa: PLC0415
    now = now or time.time()
    try:
        seen = json.loads((Path(ops) / "state" / "dispatch.json").read_text(encoding="utf-8")).get("ready_seen") or {}
    except (OSError, ValueError):
        seen = {}
    out = []
    for ln in lines:
        v = seen.get(hashlib.sha1(ln.encode("utf-8", "replace")).hexdigest()[:12])
        t = ln.split()
        if v and len(t) > 2:
            out.append((t[2], (now - float(v["first"])) / 60))
    return out


def summary_line(ops, lines: list[str], now: float | None = None) -> tuple[str, bool]:
    """-> ('MERGE latency today n=2 median 12m max 25m; open: a 40m', slow) where slow = a today row or an open READY item exceeds SLA_MIN."""
    st = stats(ops, now)
    waiting = open_waiting(ops, lines, now)
    late = [(i, m) for i, m in waiting if m > SLA_MIN]
    head = (f"MERGE latency today n={st['n']} median {st['median']:.0f}m max {st['max']:.0f}m" if st["n"] else "MERGE latency today n=0")
    if waiting:
        head += "; open: " + ", ".join(f"{i} {m:.0f}m" for i, m in waiting[:4])
    return head, bool(st["slow"] or late)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ops-dir", default=OPS_DEFAULT)
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("record")
    r.add_argument("--item", required=True)
    r.add_argument("--sha", required=True)
    r.add_argument("--ready-ts", type=float)
    f = sub.add_parser("finish")
    f.add_argument("--sha", required=True)
    f.add_argument("items", nargs="+")
    sub.add_parser("summary")
    a = ap.parse_args(argv)
    if a.cmd == "record":
        print(json.dumps(record(a.ops_dir, a.item, a.sha, ready_ts=a.ready_ts)))
        return 0
    if a.cmd == "finish":
        for item in a.items:
            print(json.dumps(record(a.ops_dir, item, a.sha)))
        print("flipped to DONE:", ", ".join(flip_done(a.ops_dir, a.items, a.sha)) or "(none open)")
        return 0
    lines = [x.strip() for x in (Path(a.ops_dir) / "merge-queue.txt").read_text(encoding="utf-8-sig", errors="replace").splitlines() if x.strip().startswith("READY")]
    print(summary_line(a.ops_dir, lines)[0])
    return 0


if __name__ == "__main__":
    sys.exit(main())

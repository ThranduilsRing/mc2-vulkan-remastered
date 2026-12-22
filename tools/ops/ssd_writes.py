#!/usr/bin/env python3
"""ssd_writes - 24 h SSD write budget per drive (SSD-WEAR-1215; owner 12-15 "let's make sure that doesn't happen again").

Windows keeps a per-disk cumulative byte counter since boot (Win32_PerfRawData_PerfDisk_PhysicalDisk.DiskWriteBytesPersec is the RAW
counter: total bytes written since boot, not a rate). Each watchdog pass appends one (time, bytes per drive) sample to
state/ssd-writes.json with the boot time; the 24 h total is the sum of deltas inside the window, and a changed boot time (or a counter
drop) starts a new baseline: the whole post-boot counter counts, never a difference against the pre-boot value. Less than 24 h of samples
is projected linearly to 24 h (no step at any coverage). A monitored drive with no counter is UNKNOWN, never healthy. The watchdog alarms `ssd_writes` in NOW.md/ALARMS when a drive is over its budget and names
the biggest recently written dirs under the scratch roots as the likely writer.

Measured 12-15 before the fixes: G: ~2.0 TB/day (532 GB merge sim clones + ~150 GB unused deployed-seed snapshots + per-window installs),
A: ~0.31 TB/day. Budgets sit a little above the post-fix level so a regression of one of those sources (hundreds of GB/day) trips them.

  py -3 tools/ops/ssd_writes.py            sample now and print the 24 h totals (and the top writers when over budget)
"""
from __future__ import annotations

import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

GB = 1e9
WINDOW_S = 86400
KEEP_S = 2 * WINDOW_S
#: GB per rolling 24 h; MC2_SSD_BUDGET_G / MC2_SSD_BUDGET_A override.
BUDGET_GB = {"G:": float(os.environ.get("MC2_SSD_BUDGET_G", 1500)), "A:": float(os.environ.get("MC2_SSD_BUDGET_A", 500))}
#: Where our tooling writes in bulk: installs, clones, stages, proofs, pool worktrees, slot build dirs.
WRITER_ROOTS = ["D:/mc2-installs", "D:/mc2-tmp", "E:/mc2-live/proofs", "G:/_ab-stage"] + [f"A:/Games/mc2-slot{n:02d}/build64-ninja" for n in range(1, 9)]  # drive-path: ok PC scratch roots


#: wmic hangs for minutes on a wedged host (12-16): a short cap turns that into UNKNOWN, not a stalled tick.
WMIC_TIMEOUT_S = 10


def read_counters(runner=subprocess.run) -> dict:
    """{'G:': bytes written since boot, ...} for every lettered physical disk; {} when wmic is unavailable."""
    try:
        out = runner(["wmic", "path", "Win32_PerfRawData_PerfDisk_PhysicalDisk", "get", "Name,DiskWriteBytesPersec", "/format:csv"],
                     capture_output=True, text=True, errors="replace", timeout=WMIC_TIMEOUT_S, stdin=subprocess.DEVNULL).stdout
    except (OSError, subprocess.SubprocessError):
        return {}
    return parse_wmic(out)


def read_boot(runner=subprocess.run) -> str:
    """This boot's identity (Win32_OperatingSystem.LastBootUpTime, e.g. '20261211010044.500000-360'); '' when unavailable."""
    try:
        out = runner(["wmic", "os", "get", "lastbootuptime"], capture_output=True, text=True, errors="replace", timeout=WMIC_TIMEOUT_S,
                     stdin=subprocess.DEVNULL).stdout
    except (OSError, subprocess.SubprocessError):
        return ""
    return parse_boot(out)


def parse_boot(text: str) -> str:
    m = re.search(r"\d{14}(?:\.\d+)?(?:[-+]\d+)?", (text or "").replace("\x00", ""))
    return m.group(0) if m else ""


def parse_wmic(text: str) -> dict:
    """csv rows Node,DiskWriteBytesPersec,Name ('3 G:' or '1 A: D:' for a disk with two volumes) -> {letter: bytes}."""
    got = {}
    for line in text.splitlines():
        parts = [x.strip() for x in line.strip().split(",")]
        if len(parts) < 3 or not parts[1].isdigit():
            continue
        for tok in parts[2].split()[1:]:
            if len(tok) == 2 and tok[1] == ":":
                got[tok.upper()] = int(parts[1])
    return got


def load(path: Path) -> list:
    try:
        d = json.loads(Path(path).read_text(encoding="utf-8"))
        return d if isinstance(d, list) else []
    except (OSError, ValueError):
        return []


def record(path: Path, now: float, counters: dict, boot: str = "") -> list:
    """Append one sample (with the boot identity), drop samples older than 48 h, persist atomically; returns the kept samples."""
    samples = [s for s in load(path) if now - s.get("t", 0) <= KEEP_S]
    if counters:
        samples.append({"t": now, "w": counters, "b": boot or ""})
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(samples), encoding="utf-8")
    os.replace(tmp, path)
    return samples


def totals(samples: list, now: float, window_s: float = WINDOW_S) -> tuple[dict, float]:
    """({drive: bytes written in the window}, seconds the samples cover). A reboot between two samples (boot identity changed, or the
    counter dropped) makes the later sample a new baseline: its whole value is what was written since that boot."""
    inside = sorted((s for s in samples if now - s.get("t", 0) <= window_s), key=lambda s: s["t"])
    out = {}
    for a, b in zip(inside, inside[1:]):
        for d, v in b["w"].items():
            prev = a["w"].get(d)
            if prev is None:
                continue
            rebooted = bool(a.get("b")) and bool(b.get("b")) and a["b"] != b["b"]
            out[d] = out.get(d, 0) + (v if rebooted or v < prev else v - prev)   # after a reboot the counter restarted from 0
    return out, (inside[-1]["t"] - inside[0]["t"]) if len(inside) >= 2 else 0.0


def over_budget(tot: dict, covered_s: float, budgets: dict = None) -> dict:
    """{drive: GB per 24 h} over budget. Under 24 h of samples the total is projected linearly to 24 h (rate x 24 h), so the forecast is
    continuous in coverage (no cliff at any hour) and a fresh state still catches a burst; under 1 h there is too little to project."""
    budgets = budgets or BUDGET_GB
    if covered_s < 3600:
        return {}
    scale = WINDOW_S / covered_s if covered_s < WINDOW_S else 1.0
    return {d: round(v * scale / GB) for d, v in tot.items() if d in budgets and v * scale / GB > budgets[d]}


def _private_bytes(root: Path, since: float, cap_files: int = 200000) -> int:
    """Bytes of files under root changed since `since` (hardlinked files count 0: they cost no write)."""
    n = total = 0
    for dp, _ds, fs in os.walk(root):
        for f in fs:
            n += 1
            if n > cap_files:
                return total
            try:
                st = os.stat(os.path.join(dp, f))
            except OSError:
                continue
            if st.st_nlink == 1 and max(st.st_mtime, st.st_ctime) >= since:
                total += st.st_size
    return total


def top_writers(now: float, roots=None, limit: int = 5, max_dirs: int = 12) -> list:
    """[(GB, dir)]: the biggest recently written top-level dirs under the scratch roots (only dirs touched in the last 24 h are walked)."""
    since = now - WINDOW_S
    cands = []
    for r in roots or WRITER_ROOTS:
        rp = Path(r)
        if not rp.is_dir():
            continue
        if rp.name == "build64-ninja":
            cands.append(rp)
            continue
        try:
            cands += [c for c in rp.iterdir() if c.is_dir() and c.stat().st_mtime >= since]
        except OSError:
            continue
    cands = sorted(cands, key=lambda c: c.stat().st_mtime, reverse=True)[:max_dirs]
    sized = [(round(_private_bytes(c, since) / GB, 1), c.as_posix()) for c in cands]
    return sorted((s for s in sized if s[0] >= 1), reverse=True)[:limit]


def collect(state_dir: Path, now: float = None, counters: dict = None, boot: str = None) -> dict:
    """One watchdog reading: sample, totals, over-budget drives and (only when over) the top writers. err (-> UNKNOWN) names any
    monitored drive with no counter: a missing drive is never read as healthy."""
    now = now or time.time()
    counters = read_counters() if counters is None else counters
    boot = read_boot() if boot is None else boot
    samples = record(Path(state_dir) / "ssd-writes.json", now, counters, boot)
    tot, covered = totals(samples, now)
    over = over_budget(tot, covered)
    missing = sorted(d for d in BUDGET_GB if d not in counters)
    err = None
    if not counters:
        err = "no disk write counters (wmic)"
    elif missing:
        err = "no disk write counter for monitored drive(s) %s (wmic)" % ", ".join(missing)
    return {"gb": {d: round(v / GB) for d, v in tot.items()}, "covered_h": round(covered / 3600, 1), "over": over,
            "top": top_writers(now) if over else [], "err": err, "boot": boot}


def detail(r: dict) -> str:
    txt = "SSD writes last %sh: %s GB; budget %s" % (r.get("covered_h"), r.get("gb"), {d: int(v) for d, v in BUDGET_GB.items()})
    if r.get("over"):
        txt += "; OVER: %s GB/24h" % r["over"]
    if r.get("top"):
        txt += "; top writers: " + ", ".join(f"{d} {g} GB" for g, d in r["top"])
    return txt


if __name__ == "__main__":
    ops = Path(os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops"))  # drive-path: ok
    res = collect(ops / "state")
    print(detail(res))
    sys.exit(1 if res["over"] else 0)

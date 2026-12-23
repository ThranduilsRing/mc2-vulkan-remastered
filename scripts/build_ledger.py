"""build_ledger.py -- one CSV row per build, with the reason it ran, in A:/Games/mc2-ops/state/build-ledger.csv.

WHY (owner 12-17 12:05): "every time we do a fully cold build or a long build there needs to be a reason". Every scripts/ninja_build.py run
(lane builds, lane_slot warm builds, merge builds) and deploy_payload's pack-assets and tree-cook phases append one row:
time, who, tree, kind (cold|reconfigure|incremental|noop|full), edges run, wall s, sccache hit %, reason (+ jobs, waits, rc, sha).

The reason is auto-detected; an explicit caller reason (MC2_BUILD_REASON) wins. Detected causes, first match listed first:
new tree, CMakeCache missing, compiler/toolchain changed, CMake flags changed, reconfigure (build.ninja regenerated), .ninja_log missing,
header fan-out (N edges because <file> changed), command lines changed, sccache miss storm, tree lock wait, token pool wait.
A build that NEEDS a reason (cold, or wall over LONG_S) and has none gets reason "unknown"; tools/ops/watchdog.py raises the
build_unexplained alarm for such rows (unexplained()), naming the tree.

LONG_S = 300 s: a quarter of the owner's 20-minute merge target (owner 12-16). An incremental sccache build of one lane's change
finishes well inside it (A:/Games/mc2-ops/state/build-ledger.csv shows the spread); a build that eats a quarter of a merge's budget is
a cold build, a header fan-out or a stall, and the orchestrator must see which.

Recording never fails a build: every probe is best-effort and a broken ledger write only prints a warning.
"""
from __future__ import annotations

import csv
import hashlib
import json
import os
import re
import subprocess
import sys
import time
from collections import Counter
from contextlib import contextmanager
from pathlib import Path

LEDGER = "A:/Games/mc2-ops/state/build-ledger.csv"   # drive-path: ok shared ops state on the PC
FIELDS = ["time", "who", "tree", "kind", "edges", "wall_s", "sccache_hit_pct", "reason", "jobs", "lock_wait_s", "token_wait_s", "rc", "sha"]
LONG_S = 300.0
FANOUT_MIN = 20          # edges before a single changed input is called a fan-out
MISS_STORM_PCT = 50.0    # hit rate under this, over at least FANOUT_MIN compiles, is a miss storm
WAIT_NOTE_S = 60.0       # a lock/token wait at least this long is named
UNEXPLAINED = ("", "unknown")
EXPLAIN_MANIFEST = "build.explain.ninja"   # a second name of build.ninja while explain() runs
STATE_NAME = ".build-ledger.json"  # per-tree: toolchain + flags signature of the last recorded build
_FLAG_KEYS = re.compile(r"^(CMAKE_[A-Z_]*FLAGS[A-Z_]*|CMAKE_BUILD_TYPE|MC2_[A-Z0-9_]+|CMAKE_MSVC_[A-Z_]+)(:[A-Z]+)?=", re.M)
_COMPILER = re.compile(r"^CMAKE_(?:CXX|C)_COMPILER(?::[A-Z]+)?=(.*)$", re.M)


def ledger_path() -> Path | None:
    """The ledger file; None when MC2_BUILD_LEDGER=0 (tests: scripts/tests/conftest.py, tools/conftest.py)."""
    env = os.environ.get("MC2_BUILD_LEDGER")
    return None if env == "0" else Path(env or LEDGER)


def _read(path) -> str:
    try:
        return Path(path).read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""


def cache_signature(cache_text: str) -> dict:
    """{"toolchain", "flags"} of a CMakeCache.txt: the compiler paths (they carry the MSVC version directory) and a hash of every flag line."""
    comp = sorted(set(m.strip() for m in _COMPILER.findall(cache_text)))
    flags = sorted(line for line in cache_text.splitlines() if _FLAG_KEYS.match(line) and "_REV:" not in line)
    return {"toolchain": ";".join(comp), "flags": hashlib.sha1("\n".join(flags).encode()).hexdigest()[:12] if flags else ""}


def snapshot(tree_path) -> dict:
    """What the tree looked like before the build (call before configure / lock-free probes only)."""
    t = Path(tree_path)
    log = t / ".ninja_log"
    cache = _read(t / "CMakeCache.txt")
    prev = {}
    try:
        prev = json.loads(_read(t / STATE_NAME) or "{}")
    except ValueError:
        pass
    return {"tree_existed": t.is_dir(), "cache_existed": bool(cache), "log_existed": log.is_file(),
            "log_size": log.stat().st_size if log.is_file() else 0, "build_ninja_mtime": _mtime(t / "build.ninja"),
            "sig": cache_signature(cache) if cache else None, "prev": prev, "t0": time.time()}


def _mtime(p):
    try:
        return os.path.getmtime(p)
    except OSError:
        return None


def explain(tree_path, targets=(), timeout=120.0) -> dict:
    """`ninja -n -d explain` before the build: {"edges": planned edges, "missing": outputs that do not exist, "cmdline": command lines
    changed, "top": (input, n) the most common 'most recent input' behind dirty outputs}. Empty dict when ninja cannot say (or MC2_BUILD_EDGES=0)."""
    if os.environ.get("MC2_BUILD_EDGES", "1") == "0" or not os.path.isfile(os.path.join(str(tree_path), "build.ninja")):
        return {}
    try:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import console_child
        from configure_ninja import NINJA
        # Under its own name the manifest is always due (cmake looks for new source files at every build) and `-n` stops at that one step:
        # until 12-22 no row ever named the changed header. Under another name ninja does not rebuild it and plans the real build.
        twin = os.path.join(str(tree_path), EXPLAIN_MANIFEST)
        if os.path.exists(twin):
            os.remove(twin)
        os.link(os.path.join(str(tree_path), "build.ninja"), twin)
        try:
            out = subprocess.run([NINJA, "-C", str(tree_path), "-f", EXPLAIN_MANIFEST, "-n", "-d", "explain", *targets], capture_output=True,
                                 text=True, timeout=timeout, **console_child.child_kwargs(redirected=True))
        finally:
            os.remove(twin)
    except (OSError, subprocess.SubprocessError, ImportError):
        return {}
    ex = parse_explain(out.stdout, out.stderr)
    if ex["edges"] == 0:   # the old manifest has nothing to do, a new one may: never tell the token pool "no work"
        ex["edges"] = None
    return ex


def parse_explain(stdout: str, stderr: str) -> dict:
    steps = re.findall(r"^\[\d+/(\d+)\]", stdout, re.M)
    edges = 0 if "no work to do" in stdout else (int(steps[-1]) if steps else None)
    inputs = Counter(re.findall(r"older than most recent input (\S+?) \(", stderr))
    missing = len(re.findall(r"^ninja explain: output \S+ doesn't exist", stderr, re.M))
    cmdline = len(re.findall(r"^ninja explain: command line changed for ", stderr, re.M))
    return {"edges": edges, "missing": missing, "cmdline": cmdline, "top": inputs.most_common(1)[0] if inputs else None, "inputs": len(inputs)}


def edges_run(tree_path, snap, planned=None):
    """Lines .ninja_log gained in this build (one per output written), else the planned edge count."""
    log = Path(tree_path) / ".ninja_log"
    try:
        size = log.stat().st_size
    except OSError:
        return planned
    if size < snap.get("log_size", 0):   # ninja recompacted the log: fall back to the plan
        return planned
    try:
        with log.open("rb") as fh:
            fh.seek(snap.get("log_size", 0))
            return sum(1 for line in fh.read().splitlines() if line and not line.startswith(b"#"))
    except OSError:
        return planned


def sccache_stats(env) -> tuple | None:
    """(hits, misses) of the shared sccache server, or None. The server is shared by every build on the host, so a per-build delta is
    approximate while other builds compile at the same time."""
    if not env:
        return None
    try:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import console_child
        from configure_ninja import SCCACHE_EXE
        out = subprocess.run([SCCACHE_EXE, "--show-stats", "--stats-format", "json"], env=dict(os.environ, **env), capture_output=True,
                             text=True, timeout=20, **console_child.child_kwargs(redirected=True))
        st = json.loads(out.stdout)["stats"]
        return sum(st["cache_hits"]["counts"].values()), sum(st["cache_misses"]["counts"].values())
    except Exception:   # noqa: BLE001 -- stats are a nicety; never fail a build for them
        return None


def hit_pct(before, after):
    if not before or not after:
        return None
    hits, misses = after[0] - before[0], after[1] - before[1]
    return None if hits + misses <= 0 else round(100.0 * hits / (hits + misses), 1)


def classify(snap, after_build_ninja_mtime, edges, ex, configured=False) -> str:
    if edges == 0:
        return "noop"
    if not snap["tree_existed"] or not snap["cache_existed"] or not snap["log_existed"]:
        return "cold"
    if ex and ex.get("edges") and ex["edges"] >= 100 and ex.get("missing", 0) >= 0.8 * ex["edges"]:
        return "cold"
    if configured or (after_build_ninja_mtime and snap["build_ninja_mtime"] and after_build_ninja_mtime > snap["build_ninja_mtime"]):
        return "reconfigure"
    return "incremental"


def detect_reason(snap, post_sig, kind, edges, ex, hit, lock_wait_s=0.0, token_wait_s=0.0, notes=()) -> str:
    """The auto-detected cause(s), '; '-joined; '' when nothing explains the build."""
    out = list(n for n in notes if n)
    if not snap["tree_existed"]:
        out.append("new tree")
    elif not snap["cache_existed"]:
        out.append("CMakeCache missing")
    prev, cur = snap.get("prev") or {}, post_sig or snap.get("sig") or {}
    if prev and cur:
        if prev.get("toolchain") and cur.get("toolchain") and prev["toolchain"] != cur["toolchain"]:
            out.append(f"compiler/toolchain changed ({_short(prev['toolchain'])} -> {_short(cur['toolchain'])})")
        if prev.get("flags") and cur.get("flags") and prev["flags"] != cur["flags"]:
            out.append("CMake flags changed")
    if kind == "reconfigure" and not any("CMake" in o or "toolchain" in o for o in out):
        out.append("reconfigure (cmake inputs changed, build.ninja regenerated)")
    if snap["tree_existed"] and snap["cache_existed"] and not snap["log_existed"]:
        out.append(".ninja_log missing (tree wiped or never built)")
    if ex:
        top = ex.get("top")
        if top and (edges or 0) >= FANOUT_MIN and top[1] >= max(2, 0.3 * (ex.get("edges") or edges or 1)):
            out.append(f"header fan-out: {edges} edges because {_rel(top[0])} changed")
        elif top and (edges or 0) >= FANOUT_MIN:   # a rebase or a multi-file change: no one input dominates
            out.append(f"{edges} edges from {ex.get('inputs', 1)} changed inputs (most: {_rel(top[0])} x{top[1]})")
        if ex.get("cmdline", 0) >= FANOUT_MIN:
            out.append(f"command lines changed for {ex['cmdline']} edges")
    if hit is not None and (edges or 0) >= FANOUT_MIN and hit < MISS_STORM_PCT:
        out.append(f"sccache miss storm ({hit:.0f}% hits)")
    if lock_wait_s >= WAIT_NOTE_S:
        out.append(f"tree lock wait {lock_wait_s:.0f}s")
    if token_wait_s >= WAIT_NOTE_S:
        out.append(f"token pool wait {token_wait_s:.0f}s")
    return "; ".join(dict.fromkeys(out))


def _short(toolchain: str) -> str:
    m = re.search(r"MSVC[/\\]([\d.]+)", toolchain)
    return m.group(1) if m else toolchain[-40:]


def _rel(p: str) -> str:
    p = p.replace("\\", "/")
    for marker in ("/mc2-", "/orch-", "/Games/"):
        i = p.find(marker)
        if i >= 0 and "/" in p[i + 1:]:
            return p[i + 1:].split("/", 1)[1]
    return p


def needs_reason(kind: str, wall_s) -> bool:
    try:
        return kind == "cold" or float(wall_s) > LONG_S
    except (TypeError, ValueError):
        return kind == "cold"


def who(root, role=None) -> str:
    """lane|merge|warm|<MC2_BUILD_WHO>|<role>, then the worktree name and branch."""
    role = os.environ.get("MC2_BUILD_WHO") or role or ("merge" if os.environ.get("MC2_BOX_MERGE") == "1" or os.environ.get("MC2_IN_GATE") == "1"
                                                else "warm" if os.environ.get("_MC2_WARM_BUILD") == "1" else "lane")
    branch = ""
    try:
        from build_tokens import _branch_of
        branch = _branch_of(root)
    except Exception:   # noqa: BLE001
        pass
    return f"{role}:{Path(str(root)).name}" + (f"({branch})" if branch and branch != "?" else "")


def head_sha(root) -> str:
    try:
        from build_tokens import _branch_of  # noqa: F401 -- same .git resolution
        git = Path(root) / ".git"
        gitdir = git if git.is_dir() else (Path(root) / git.read_text(encoding="utf-8").split(":", 1)[1].strip()).resolve()
        head = (gitdir / "HEAD").read_text(encoding="utf-8").strip()
        if not head.startswith("ref: "):
            return head[:10]
        ref = head[5:]
        common = gitdir
        if (gitdir / "commondir").is_file():
            common = (gitdir / (gitdir / "commondir").read_text(encoding="utf-8").strip()).resolve()
        for base in (gitdir, common):
            if (base / ref).is_file():
                return (base / ref).read_text(encoding="utf-8").strip()[:10]
        packed = _read(common / "packed-refs")
        m = re.search(rf"^([0-9a-f]{{40}}) {re.escape(ref)}$", packed, re.M)
        return m.group(1)[:10] if m else ""
    except (OSError, IndexError):
        return ""


def record(row: dict, path=None) -> dict:
    """Append one row (missing fields blank). Fills reason 'unknown' when the row needs a reason and has none. Never raises."""
    row = {k: row.get(k, "") for k in FIELDS}
    row["time"] = row["time"] or time.strftime("%Y-%m-%d %H:%M:%S")
    explicit = os.environ.get("MC2_BUILD_REASON", "").strip()
    if explicit:
        row["reason"] = f"caller: {explicit}" + (f" [auto: {row['reason']}]" if row["reason"] else "")
    if not row["reason"]:
        row["reason"] = "unknown" if needs_reason(row["kind"], row["wall_s"]) else ("no-op" if row["kind"] == "noop" else "incremental")
    p = Path(path) if path else ledger_path()
    if p is None:
        return row
    try:
        p.parent.mkdir(parents=True, exist_ok=True)
        new = not p.exists() or p.stat().st_size == 0
        with p.open("a", newline="", encoding="utf-8") as fh:
            w = csv.DictWriter(fh, fieldnames=FIELDS)
            if new:
                w.writeheader()
            w.writerow(row)
        print(f"[build-ledger] {row['kind']} {row['tree']} edges={row['edges']} wall={row['wall_s']}s reason={row['reason']}", flush=True)
    except OSError as exc:
        print(f"[build-ledger] WARNING: could not append to {p}: {exc}", file=sys.stderr, flush=True)
    return row


def save_state(tree_path, sig):
    if not sig:
        return
    try:
        (Path(tree_path) / STATE_NAME).write_text(json.dumps(sig), encoding="utf-8")
    except OSError:
        pass


def finish_ninja(root, tree, snap, ex, rc, jobs, lock_wait_s, token_wait_s, stats_before, stats_after, configured=False, notes=()):
    """ninja_build.py's one call after a build: classify, detect the reason, append the row, remember the tree's signature."""
    try:
        tree_path = f"{root}/{tree}"
        planned = (ex or {}).get("edges")
        edges = edges_run(tree_path, snap, planned)
        cache = _read(Path(tree_path) / "CMakeCache.txt")
        post_sig = cache_signature(cache) if cache else None
        kind = classify(snap, _mtime(Path(tree_path) / "build.ninja"), edges, ex, configured)
        hit = hit_pct(stats_before, stats_after)
        wall = round(time.time() - snap["t0"], 1)
        reason = detect_reason(snap, post_sig, kind, edges, ex, hit, lock_wait_s, token_wait_s, notes)
        row = record({"who": who(root), "tree": tree_path, "kind": kind, "edges": "" if edges is None else edges, "wall_s": wall,
                      "sccache_hit_pct": "" if hit is None else hit, "reason": reason, "jobs": jobs or "",
                      "lock_wait_s": round(lock_wait_s, 1), "token_wait_s": round(token_wait_s, 1), "rc": rc, "sha": head_sha(root)})
        if rc == 0:
            save_state(tree_path, post_sig)
        return row
    except Exception as exc:   # noqa: BLE001 -- the ledger must never fail a build
        print(f"[build-ledger] WARNING: row not recorded: {type(exc).__name__}: {exc}", file=sys.stderr, flush=True)
        return None


@contextmanager
def step(what, root, target):
    """One row for a non-ninja build step (deploy_payload's pack assets / tree cook). The body fills the yielded dict: kind
    (cold|incremental|noop|failed), edges, reason. Wall time is measured here. Never raises out of the ledger itself."""
    row = {"kind": "incremental", "edges": "", "reason": ""}
    t0 = time.time()
    try:
        yield row
    finally:
        try:
            role = "merge" if os.environ.get("MC2_BOX_MERGE") == "1" else "deploy"
            record({"who": f"{who(root, role)} {what}", "tree": str(target).replace("\\", "/"), "kind": row["kind"], "edges": row["edges"],
                    "wall_s": round(time.time() - t0, 1), "reason": row["reason"], "sha": head_sha(root)})
        except Exception as exc:   # noqa: BLE001 -- the ledger never fails a deploy
            print(f"[build-ledger] WARNING: {what} row not recorded: {exc}", file=sys.stderr, flush=True)


def pack_row(status: str, receipt_before: bool) -> dict:
    """kind + reason of deploy_payload.pack_target's status line: a skipped repack is a no-op, a real one is a full (cold) pack."""
    if "skipped" in status or "already packed" in status:
        return {"kind": "noop", "reason": ""}
    if status.startswith("FAIL"):
        return {"kind": "failed", "reason": status[:120]}
    return {"kind": "cold", "reason": "pack inputs changed (receipt key differs)" if receipt_before else "no pack receipt (first pack of this install)"}


# ---- readers (watchdog / status) ------------------------------------------------------------------------------------------

def read_rows(path=None, tail=2000) -> list[dict]:
    p = Path(path) if path else ledger_path()
    if p is None:
        return []
    try:
        with p.open(newline="", encoding="utf-8", errors="replace") as fh:
            rows = list(csv.DictReader(fh))
    except OSError:
        return []
    return rows[-tail:]


def _epoch(t: str):
    try:
        return time.mktime(time.strptime(t, "%Y-%m-%d %H:%M:%S"))
    except (TypeError, ValueError):
        return None


def unexplained(rows, now=None, window_s=4 * 3600) -> list[dict]:
    """Rows of the last window_s that needed a reason (cold, or wall > LONG_S) and carry none (blank or 'unknown')."""
    now = now or time.time()
    out = []
    for r in rows:
        t = _epoch(r.get("time", ""))
        if t is None or now - t > window_s:
            continue
        if needs_reason(r.get("kind", ""), r.get("wall_s")) and (r.get("reason") or "").strip().lower() in UNEXPLAINED:
            out.append(r)
    return out


def alarm_detail(rows) -> str:
    trees = Counter(r.get("tree", "?") for r in rows)
    last = rows[-1]
    return (f"{len(rows)} cold/long build(s) with no reason in {LEDGER_NAME()}: " + ", ".join(f"{t} x{n}" for t, n in trees.most_common(4))
            + f"; latest {last.get('who', '?')} {last.get('kind', '?')} {last.get('wall_s', '?')}s at {last.get('time', '?')[11:16]} "
            "(set MC2_BUILD_REASON or fix the cause; ack with watchdog --ack build_unexplained)")


def LEDGER_NAME() -> str:  # noqa: N802
    return (ledger_path() or Path(LEDGER)).name


def main(argv=None) -> int:
    import argparse
    ap = argparse.ArgumentParser(description="build ledger: recent rows and unexplained cold/long builds")
    ap.add_argument("--hours", type=float, default=24.0)
    a = ap.parse_args(argv)
    rows = [r for r in read_rows() if (_epoch(r.get("time", "")) or 0) >= time.time() - a.hours * 3600]
    for r in rows[-40:]:
        print(f"{r['time']} {r['kind']:<11} {r['wall_s']:>7}s edges={r['edges']:<5} hit={r['sccache_hit_pct'] or '-':<5} {r['who']} {r['tree']}  {r['reason']}")
    bad = unexplained(rows, window_s=a.hours * 3600)
    print(f"{len(rows)} build(s) in {a.hours:g} h; {len(bad)} unexplained (cold or > {LONG_S:.0f}s with no reason)")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())

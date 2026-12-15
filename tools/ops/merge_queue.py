#!/usr/bin/env python3
"""merge_queue - the one parser and the state transitions of A:/Games/mc2-ops/merge-queue.txt.

A queue line is `<STATE>[(<detail>)] <MM-DD> <item> <branch> <reviewed sha> (<summary>)`. States: READY (waiting), CLAIMED(<window>) (a merge session took it),
DONE(<push sha>) (pushed and receipt-checked), HANDBACK(<reason>) (the merge dropped it; the lane or orchestrator owns it again), plus the hand-written
HOLD / SKIP / MERGED / LOOK / AWAIT lines, which are never open. Transitions are done by the tools, keyed by item AND reviewed sha, so a re-queued item
with a new sha is a different entry:

  py -3 tools/ops/merge_queue.py claim --window W [<item>:<sha> ...]       READY -> CLAIMED(W) (all open READY lines when none are named); prints the claimed lines
  py -3 tools/ops/merge_queue.py done --sha <push sha> <item>[:<sha>] ...   READY|CLAIMED -> DONE(<push sha>)   (merge_latency.py finish does this too)
  py -3 tools/ops/merge_queue.py handback --reason R <item>[:<sha>] ...     READY|CLAIMED -> HANDBACK(R)
  py -3 tools/ops/merge_queue.py reconcile                                  CLAIMED lines whose window no longer holds the merge lease go back to READY
                                                                            (DONE(<main sha>) when their reviewed sha is already on origin/main)
  py -3 tools/ops/merge_queue.py ready [--wt DIR] [--kind NO-OP] [--report rows.tsv] --summary TEXT <item>
                                                                            the lane hand-back: sha from HEAD, clean tree, writes READY (HOLD-OWNER-LOOK for a
                                                                            NOT FOR MAIN brief or claude/mc1-port*, NO-OP for a 0-commit branch), then `dispatch finish`
inventory, dispatch and latency all read lines through `parse_line` / `open_ready` here (they used three different eligibility rules before).
"""
from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from datetime import datetime
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
import console_child  # noqa: E402  (windowless console children; scripts/console_child.py)
OPS_DEFAULT = os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops")  # drive-path: ok
_STATE = re.compile(r"^([A-Za-z][A-Za-z-]*)(?:\(([^)]*)\))?")
OWNER_HOLD = re.compile(r"\bLOOK\b")
DONE_SKIP = re.compile(r"\b(DONE|SKIP|MERGED)\b")   # a landed word anywhere on the line (older hand-written lines: `item r 1 MERGED <sha>`)
CLOSED_STATES = ("DONE", "MERGED", "SKIP", "HOLD", "HOLD-OWNER-LOOK", "NO-OP", "HANDBACK")


@dataclass
class Entry:
    state: str      # upper-cased leading word: READY, CLAIMED, DONE, HANDBACK, HOLD...
    detail: str     # the (...) right after the state word
    date: str
    item: str
    branch: str
    sha: str
    raw: str

    @property
    def open(self) -> bool:
        """Counts toward the ready-to-merge inventory: not landed, held or handed back, and not an owner-look line (free-form older lines stay open)."""
        return self.state not in CLOSED_STATES and not DONE_SKIP.search(self.raw) and not OWNER_HOLD.search(self.raw)

    @property
    def launchable(self) -> bool:
        """What the auto-start and a merge session may take: an open READY line."""
        return self.state == "READY" and self.open


def parse_line(line: str) -> Entry | None:
    t = line.split()
    if not t or t[0].startswith("#"):
        return None
    m = _STATE.match(t[0])
    if not m:
        return None
    return Entry(m[1].upper(), m[2] or "", t[1] if len(t) > 1 else "", t[2] if len(t) > 2 else "", t[3] if len(t) > 3 else "",
                 t[4] if len(t) > 4 else "", line.strip())


def read_lines(ops) -> list[str]:
    try:
        return (Path(ops) / "merge-queue.txt").read_text(encoding="utf-8-sig", errors="replace").splitlines()
    except OSError:
        return []


def entries(ops) -> list[Entry]:
    return [e for e in (parse_line(x) for x in read_lines(ops)) if e]


def open_ready(ops) -> list[Entry]:
    return [e for e in entries(ops) if e.launchable]


def inventory(ops) -> int:
    return sum(1 for e in entries(ops) if e.open)


def sha_match(a: str, b: str) -> bool:
    a, b = a.lower(), b.lower()
    return bool(a) and bool(b) and (a.startswith(b) or b.startswith(a))


def _keys(specs: list[str]) -> list[tuple[str, str]]:
    return [tuple((s.split(":", 1) + [""])[:2]) for s in specs]   # type: ignore[misc]


def _hit(e: Entry, keys: list[tuple[str, str]]) -> bool:
    return any(e.item == i and (not s or sha_match(e.sha, s)) for i, s in keys)


def transition(ops, frm: tuple[str, ...], to: str, specs: list[str] | None = None, tries: int = 5, suffix: str = "") -> list[Entry]:
    """Rewrite the state word of every line in `frm` that matches `specs` (item[:sha]; None = all) to `to` (e.g. `DONE(abc)`), one write for the file,
    re-read and retried when a lane appended between our read and write. -> the entries as they were before. One line per key."""
    path = Path(ops) / "merge-queue.txt"
    keys = _keys(specs) if specs is not None else None
    for _ in range(tries):
        raw = path.read_bytes()
        out, hit, used = [], [], set()
        for ln in raw.decode("utf-8", errors="replace").splitlines():
            e = parse_line(ln)
            if e and e.state in frm and not OWNER_HOLD.search(ln) and (keys is None or (_hit(e, keys) and (e.item, e.sha) not in used)):
                used.add((e.item, e.sha))
                hit.append(e)
                ln = to + ln.lstrip()[len(_STATE.match(ln.lstrip())[0]):] + (f" {suffix}" if suffix else "")
            out.append(ln)
        if not hit:
            return []
        tmp = path.with_name(path.name + ".tmp")
        tmp.write_bytes(("\n".join(out) + "\n").encode("utf-8"))
        if path.read_bytes() == raw:
            os.replace(tmp, path)
            return hit
        tmp.unlink()
    raise OSError(f"{path} kept changing; transition not applied")


def claim(ops, window: str, specs: list[str] | None = None) -> list[Entry]:
    return transition(ops, ("READY",), f"CLAIMED({window})", specs)


def done(ops, sha: str, specs: list[str]) -> list[Entry]:
    return transition(ops, ("READY", "CLAIMED"), f"DONE({sha[:12]})", specs)


def handback(ops, reason: str, specs: list[str]) -> list[Entry]:
    why = re.sub(r"[()\s]+", "-", reason).strip("-")[:60]
    return transition(ops, ("READY", "CLAIMED"), f"HANDBACK({why})", specs)


def on_main(sha: str, root: str | None = None) -> str | None:
    """The origin/main sha when the reviewed `sha` is already an ancestor of it (the merge landed but nobody flipped the line), else None."""
    root = root or os.environ.get("MC2_WD_MAIN", "A:/Games/mc2-maintools")  # drive-path: ok
    r = console_child.run_console(subprocess.run, ["git", "-C", root, "merge-base", "--is-ancestor", sha, "origin/main"], capture_output=True, text=True, stdin=subprocess.DEVNULL)
    if r.returncode != 0:
        return None
    return console_child.run_console(subprocess.run, ["git", "-C", root, "rev-parse", "origin/main"], capture_output=True, text=True, stdin=subprocess.DEVNULL).stdout.strip() or None


def reconcile(ops, window_live, landed=on_main) -> list[str]:
    """Abandoned claims: a CLAIMED(<window>) line whose window is not live (`window_live(window) -> bool`) becomes DONE(<main sha>) when its reviewed sha is
    already on main, else READY again. -> report lines."""
    report = []
    for e in entries(ops):
        if e.state != "CLAIMED" or window_live(e.detail):
            continue
        main_sha = landed(e.sha) if e.sha else None
        if main_sha:
            transition(ops, ("CLAIMED",), f"DONE({main_sha[:12]})", [f"{e.item}:{e.sha}"])
            report.append(f"{e.item} {e.sha[:9]}: already on main -> DONE({main_sha[:12]})")
        else:
            transition(ops, ("CLAIMED",), "READY", [f"{e.item}:{e.sha}"])
            report.append(f"{e.item} {e.sha[:9]}: claim by {e.detail} abandoned -> READY")
    return report

# ------------------------------------------------------------------------------------------------------------- lane hand-back
PROOFS_DEFAULT = os.environ.get("MC2_PC_RUN_PROOFS", "G:/mc2-proofs/pc-run")  # drive-path: ok
NOT_FOR_MAIN = re.compile(r"^\s*(?:[-*>#]+\s*)?\**NOT FOR MAIN\b", re.I | re.M)   # a directive line, not a brief that merely mentions the phrase
HOLD_BRANCH = re.compile(r"^(?:claude/)?mc1-port")


def _git(wt: str, *args: str) -> tuple[int, str]:
    r = console_child.run_console(subprocess.run, ["git", "-C", wt, *args], capture_output=True, text=True, stdin=subprocess.DEVNULL)
    return r.returncode, (r.stdout or "").strip()


def lint_pass(report: str | Path, sha: str) -> bool:
    """True when a pc_run report (a rows.tsv, or its directory) is a PASS for the `lint` row and its path names the tested sha (.../<sha8>/<nonce>/rows.tsv)."""
    p = Path(report)
    p = p / "rows.tsv" if p.is_dir() else p
    if sha[:8] not in p.as_posix():
        return False
    try:
        rows = [ln.split("\t") for ln in p.read_text(encoding="utf-8", errors="replace").splitlines()]
    except OSError:
        return False
    return any(len(r) >= 2 and r[0] == "lint" and r[1].strip() == "0" for r in rows)


def find_lint_report(wt: str, sha: str, proofs: str = PROOFS_DEFAULT) -> Path | None:
    """Newest pc_run rows.tsv for this worktree and sha with a passing lint row."""
    base = Path(proofs) / Path(wt).resolve().name / sha[:8]
    hits = sorted(base.glob("*/rows.tsv"), key=lambda f: f.stat().st_mtime, reverse=True) if base.is_dir() else []
    return next((h for h in hits if lint_pass(h, sha)), None)


def brief_text(ops, item: str) -> str:
    for d in ("running", "ready", "done"):
        for f in sorted((Path(ops) / "queue" / d).glob(f"{item}*.md")) if (Path(ops) / "queue" / d).is_dir() else []:
            try:
                return f.read_text(encoding="utf-8", errors="replace")
            except OSError:
                pass
    return ""


def ready(ops, item: str, summary: str, wt: str = ".", kind: str = "", report: str = "", proofs: str = PROOFS_DEFAULT, base: str = "origin/main",
          finish=None) -> tuple[int, str]:
    """The lane hand-back (12-14: three reviews found lanes writing READY lines by hand with a wrong sha, a dirty tree, no lint, an empty branch or a
    NOT FOR MAIN brief). -> (exit code, the line written or the refusal)."""
    rc, sha = _git(wt, "rev-parse", "HEAD")
    rc2, branch = _git(wt, "rev-parse", "--abbrev-ref", "HEAD")
    if rc or rc2 or branch == "HEAD":
        return 1, "refused: not on a lane branch (detached HEAD or not a git worktree)"
    rc, dirty = _git(wt, "status", "--porcelain", "--untracked-files=no")
    if dirty:
        return 1, f"refused: dirty tree ({len(dirty.splitlines())} tracked files modified); commit by explicit path first"
    rc, n = _git(wt, "rev-list", "--count", f"{base}..HEAD")
    commits = int(n) if rc == 0 and n.isdigit() else -1
    if commits < 0:
        return 1, f"refused: cannot count commits {base}..HEAD"
    date = datetime.now().strftime("%m-%d")
    if commits == 0 or kind.upper() == "NO-OP":
        line = f"NO-OP {date} {item} {branch} {sha[:12]} ({summary or 'no commits ahead of ' + base})"
    else:
        held = bool(NOT_FOR_MAIN.search(brief_text(ops, item))) or bool(HOLD_BRANCH.match(branch))
        rep = Path(report) if report else find_lint_report(wt, sha, proofs)
        if rep is None or not lint_pass(rep, sha):
            return 1, f"refused: no pc_run lint PASS report for {sha[:8]} (run `py -3 tools/pc_run.py -- lint contracts unit` at this commit, or pass --report <rows.tsv>)"
        line = f"{'HOLD-OWNER-LOOK' if held else 'READY'} {date} {item} {branch} {sha} ({summary}; pc_run lint PASS {Path(rep).as_posix()} [{sha[:8]}, MEASURED])"
    with (Path(ops) / "merge-queue.txt").open("ab") as f:
        f.write((line + "\n").encode("utf-8"))
    (finish or _finish)(ops, item)
    return 0, line


def _finish(ops, item: str) -> None:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import dispatch  # noqa: PLC0415  (dispatch imports this module: import lazily)
    dispatch.main(["--ops-dir", str(ops), "finish", item])


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ops-dir", default=OPS_DEFAULT)
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("claim")
    c.add_argument("--window", required=True)
    c.add_argument("specs", nargs="*")
    d = sub.add_parser("done")
    d.add_argument("--sha", required=True)
    d.add_argument("specs", nargs="+")
    h = sub.add_parser("handback")
    h.add_argument("--reason", required=True)
    h.add_argument("specs", nargs="+")
    sub.add_parser("reconcile")
    r = sub.add_parser("ready")
    r.add_argument("--wt", default=".")
    r.add_argument("--kind", default="", choices=["", "READY", "NO-OP"])
    r.add_argument("--report", default="")
    r.add_argument("--summary", default="")
    r.add_argument("item")
    a = ap.parse_args(argv)
    if a.cmd == "ready":
        code, txt = ready(a.ops_dir, a.item, a.summary, a.wt, a.kind, a.report)
        print(txt)
        return code
    if a.cmd == "reconcile":
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        import merge_lease  # noqa: PLC0415
        lease = merge_lease.held(a.ops_dir)
        live_window = lease.get("window") if lease else None
        for ln in reconcile(a.ops_dir, lambda w: bool(live_window) and w == live_window) or ["nothing abandoned"]:
            print(ln)
        return 0
    got = (claim(a.ops_dir, a.window, a.specs or None) if a.cmd == "claim" else done(a.ops_dir, a.sha, a.specs) if a.cmd == "done"
           else handback(a.ops_dir, a.reason, a.specs))
    for e in got:
        print(e.raw)
    if not got:
        print(f"no matching open line for {a.specs or 'any READY'}")
    return 0 if got or a.cmd == "claim" else 1


if __name__ == "__main__":
    sys.exit(main())

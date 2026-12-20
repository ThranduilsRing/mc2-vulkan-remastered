"""Shared git helpers for the orchestrator tools (lane_merge) and the tidy tools.

WHAT: run git without a console window and without losing output, read the merge state, parse `git status`, and commit exactly the paths
named (never the whole index).
WHY: each tool carried its own copy of these, with small differences (stderr merged or not, rename handling, how a merge in progress was
detected). A commit that sweeps in someone else's staged change has happened twice (see ORCHESTRATOR-HANDOFF); `commit_paths` is the one
place that rule is written down.
"""
from __future__ import annotations

import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.append(os.path.join(HERE, "..", "scripts"))
import console_child  # noqa: E402  (windowless console children without a conhost each)

#: porcelain XY codes of an unmerged path
UNMERGED = frozenset({"DD", "AU", "UD", "UA", "DU", "AA", "UU"})


class GitError(RuntimeError):
    pass


def git(root: str, *args: str, merge_stderr: bool = False) -> subprocess.CompletedProcess:
    """`git -C root args` as text (UTF-8, undecodable bytes replaced). stderr is separate unless merge_stderr."""
    return console_child.run_console(subprocess.run, ["git", "-C", root, *args], stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT if merge_stderr else subprocess.PIPE,
                          text=True, encoding="utf-8", errors="replace")


def git_out(root: str, *args: str) -> str:
    """stdout of a git command that must succeed (stripped); GitError carries the failure text."""
    r = git(root, *args, merge_stderr=True)
    if r.returncode != 0:
        raise GitError(f"git {' '.join(args)} failed: {r.stdout.strip()}")
    return r.stdout.strip()


def merge_in_progress(root: str) -> bool:
    p = git(root, "rev-parse", "--git-path", "MERGE_HEAD").stdout.strip()
    return bool(p) and os.path.exists(p if os.path.isabs(p) else os.path.join(root, p))


def is_repo(root: str) -> bool:
    return git(root, "rev-parse", "--git-dir").returncode == 0


def status_entries(root: str, untracked: str = "all") -> list[tuple[str, str]]:
    """(XY, path) for every worktree entry; a rename or copy lists both of its paths."""
    raw = git(root, "status", "--porcelain", "-z", f"--untracked-files={untracked}").stdout
    parts = raw.split("\0")
    out: list[tuple[str, str]] = []
    i = 0
    while i < len(parts):
        e = parts[i]
        i += 1
        if len(e) < 4:
            continue
        xy, path = e[:2], e[3:]
        out.append((xy, path))
        if "R" in xy or "C" in xy:
            if i < len(parts) and parts[i]:
                out.append((xy, parts[i]))
            i += 1
    return out


def unmerged_paths(root: str) -> list[str]:
    return [p for xy, p in status_entries(root) if xy in UNMERGED]


def dirty_paths(root: str, tracked_only: bool = False) -> set[str]:
    """Repo-relative paths with any uncommitted state (untracked included unless tracked_only)."""
    return {p for xy, p in status_entries(root, "no" if tracked_only else "all")}


def staged_paths(root: str) -> list[str]:
    return [ln for ln in git_out(root, "diff", "--cached", "--name-only").splitlines() if ln]


def commit_paths(root: str, paths: list[str], message: str, trailer: str | None = None) -> str:
    """Stage `paths` and commit ONLY them (`git commit -- paths`), returning the short sha.

    Refuses to run when anything outside `paths` is staged: `git commit` takes the whole index, and a parallel agent's staged change would
    otherwise ride along."""
    if not paths:
        raise GitError("commit_paths: no paths")
    other = [p for p in staged_paths(root) if p not in {q.replace("\\", "/") for q in paths}]
    if other:
        raise GitError("commit_paths: other paths are staged and would be swept in: " + ", ".join(other[:5]))
    a = git(root, "add", "--", *paths, merge_stderr=True)
    if a.returncode != 0:
        raise GitError("git add failed: " + a.stdout.strip())
    msg = ["-m", message] + (["-m", trailer] if trailer else [])
    c = git(root, "commit", *msg, "--", *paths, merge_stderr=True)
    if c.returncode != 0:
        raise GitError("git commit failed: " + c.stdout.strip())
    return git_out(root, "rev-parse", "--short=9", "HEAD")


#: Sim/save pin files (tests/smoke/sim_determinism/<m>.json, tests/saveload/baselines[/linux]/<m>.json and .text.txt) -> mission stem.
_PIN_RE = re.compile(r"^tests/(?:smoke/sim_determinism|saveload/baselines(?:/linux)?)/([^/]+?)(?:\.text\.txt|\.json)$")


def pin_missions(paths) -> set[str]:
    """Mission stems whose sim/save pin files `paths` touch (data_overlay.json maps to 'data_overlay')."""
    return {m.group(1) for p in paths if (m := _PIN_RE.match(p.replace("\\", "/")))}


def parse_repin_trailers(values: str) -> set[str]:
    """Missions named by `Repin-Sim: <m>[,<m>] -- <reason>` trailer values (\x1f- or newline-separated)."""
    out: set[str] = set()
    for v in re.split(r"[\x1f\n]", values):
        out |= {m.strip() for m in v.split(" -- ", 1)[0].split(",") if m.strip()}
    return out


class RepinDeclarationError(ValueError):
    """A commit message has a Repin-Sim line that names no mission (a declaration that would silently select nothing)."""


#: `Repin-Sim:` (or a bare `Repin-Sim`) at the start of a line, any case; group 1 = the value after the colon.
_REPIN_LINE_RE = re.compile(r"^[ \t]*repin-sim[ \t]*(?::(.*))?$", re.I)


#: A git trailer line (`Token: value`) or a continuation line of one (leading whitespace).
_TRAILER_LINE_RE = re.compile(r"^(?:[A-Za-z0-9-]+[ \t]*:|[ \t]+\S)")


def _trailer_block_start(lines: list[str]) -> int | None:
    """Index of the first line of the final paragraph when git reads it as the trailer block (every line a trailer or a
    continuation, and not the subject paragraph), else None."""
    end = len(lines)
    while end and not lines[end - 1].strip():
        end -= 1
    start = end
    while start and lines[start - 1].strip():
        start -= 1
    if start == 0 or start == end:   # the subject paragraph is never a trailer block
        return None
    return start if all(_TRAILER_LINE_RE.match(ln) for ln in lines[start:end]) else None


def parse_repin_message(message: str, where: str = "commit message") -> set[str]:
    """Missions declared by `Repin-Sim: <m>[,<m>] -- <reason>` lines of a commit message.

    A declaration lives in git's final trailer paragraph (with Co-Authored-By), so lint, lane_merge, merge_run and
    main_red_alarm's `%(trailers)` all read the same thing. A Repin-Sim line anywhere else (a2490b18a9 and 702's
    44736fbce5 put a blank line before Co-Authored-By) is REFUSED with RepinDeclarationError, never read as empty and
    never silently accepted; so is a Repin-Sim line that names no mission."""
    out: set[str] = set()
    lines = message.splitlines()
    start = _trailer_block_start(lines)
    for i, line in enumerate(lines):
        m = _REPIN_LINE_RE.match(line)
        if not m:
            continue
        got = parse_repin_trailers(m.group(1) or "")
        if not got:
            raise RepinDeclarationError(f"{where}: Repin-Sim line names no mission: {line.strip()!r} "
                                        "(want 'Repin-Sim: <mission>[,<mission>] -- <why>')")
        if start is None or i < start:
            raise RepinDeclarationError(f"{where}: Repin-Sim line is not in the final trailer paragraph, so git's trailer parser "
                                        f"cannot see it: {line.strip()!r}. Put it in the last paragraph with Co-Authored-By, no blank "
                                        "line between them (git commit --amend, or an empty commit with --trailer 'Repin-Sim: <m> -- <why>')")
        out |= got
    return out


def commit_repins(root: str, sha: str) -> set[str]:
    """Missions declared by Repin-Sim trailers in one commit's message (see parse_repin_message)."""
    return parse_repin_message(git_out(root, "log", "-1", "--format=%B", sha), f"commit {sha[:10]}")


def declared_repins(root: str, rng: str) -> set[str]:
    """Missions declared by Repin-Sim trailers on any commit in the git range `rng` (a misplaced or empty one raises; see parse_repin_message)."""
    out: set[str] = set()
    for rec in git_out(root, "log", "--format=%H%x00%B%x1e", rng).split("\x1e"):
        sha, _, body = rec.strip("\n").partition("\x00")
        if sha:
            out |= parse_repin_message(body, f"commit {sha[:10]}")
    return out

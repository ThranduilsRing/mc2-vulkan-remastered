#!/usr/bin/env python3
"""draft_feeder - pre-write the patch for every READY brief / approved plan slice so a lane VERIFIES a draft instead of writing from scratch.

Owner 12-16 09:40: "the roadmap already has basically the code that needs to be written, and the implementation agent is just checking
that it works and doing any needed changes." Design: A:/Games/mc2-ops/reviews/merge-and-lane-speed-1216-opus.md section (f).

  py -3 tools/ops/draft_feeder.py status                         index of drafts (drafts/index.csv under the ops dir)
  py -3 tools/ops/draft_feeder.py targets                        briefs in queue/ready + plans listed in drafts/targets.txt that have no draft yet
  py -3 tools/ops/draft_feeder.py draft <stem> [--model astra|glm|openrouterfree] [--dry]   write one draft (stem = brief or plan file stem)
  py -3 tools/ops/draft_feeder.py rebase [<stem>]                keep drafts on origin/main: rebase, push, or mark STALE on conflict
  py -3 tools/ops/draft_feeder.py once [--models astra,glm,openrouterfree] [--max N]        rebase everything, then draft what has no draft (model order)
  py -3 tools/ops/draft_feeder.py collect                        apply finished openRouterFree draft answers (a ```diff block) to their draft branches

A draft = branch `draft/<stem>` (one commit on origin/main, pushed to origin; never a PR, never main) written by a model in a per-draft
worktree under F:/mc2-tmp/drafts/<stem>. The brief header gets one line
    draft: draft/<stem>@<sha12> model=<m> at=<utc> base=<main12> [STALE]
and every draft is a row in <ops>/drafts/index.csv. Every model call is one row in <ops>/state/usage-calls.csv (same columns as ds_lane.sh).
Models, in order: astra (Codex gpt-6-astra, full-access sandbox (owner 12-16 12:30; workspace-write stalled every shell command; override ASTRA_SANDBOX), cwd = the draft worktree only), glm (z.ai coding plan via ds_lane.sh,
GLM_VARIANT=medium, only 08:00-18:00 America/Chicago), openrouterfree (formerly 'ember'; free OpenRouter pool: a queue job answered with a unified diff, collected the next pass).
Drafts are UNTRUSTED input: the lane reads every hunk, shows the RED test failing on base, builds and proves it.
"""
from __future__ import annotations

import argparse
import csv
import datetime
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
OPS = Path(os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops"))  # drive-path: ok
GIT_HOST = Path(os.environ.get("MC2_WD_MAIN", "A:/Games/mc2-maintools"))  # drive-path: ok  (git host for worktrees; detached origin/main)
WORK = Path(os.environ.get("MC2_DRAFT_WORK", "F:/mc2-tmp/drafts"))  # drive-path: ok
EMBER_Q = Path(os.environ.get("MC2_EMBER_QUEUE", "F:/mc2-tmp/ember/queue"))  # drive-path: ok
CODEX_COMPANION = "C:/Users/user/.claude/plugins/cache/openai-codex/codex/1.0.6/scripts/codex-companion.mjs"  # drive-path: ok
BASH = "C:/Program Files/Git/bin/bash.exe"  # drive-path: ok (never the WSL bash on PATH)
GLM_WINDOW = (8, 18)
MODELS = ("astra", "glm", "openrouterfree")
MODEL_ALIASES = {"ember": "openrouterfree"}   # owner 12-17 19:03 rename; old name still accepted
ASTRA_MODEL, ASTRA_EFFORT = "gpt-6-astra", "medium"
GLM_MODEL = "zai-coding-plan/glm-5.4"
TRAILER = "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
FIELDS = ["stem", "branch", "draft_sha", "base_sha", "model", "at", "status", "source"]
DRAFT_RE = re.compile(r"^draft:.*$", re.M)
STALE_DAYS = 3


def _cc_kw(redirected: bool = False) -> dict:
    try:
        for d in [HERE, *HERE.parents, GIT_HOST]:
            if (d / "scripts" / "console_child.py").is_file():
                sys.path.insert(0, str(d / "scripts"))
                break
        import console_child
        return console_child.child_kwargs(redirected=redirected)
    except Exception:
        return {"creationflags": 0x08000000} if os.name == "nt" else {}


def utc_now() -> datetime.datetime:
    return datetime.datetime.now(datetime.timezone.utc)


def stamp(t: datetime.datetime | None = None) -> str:
    return (t or utc_now()).strftime("%Y-%m-%dT%H:%M:%SZ")


def chicago_hour(t: datetime.datetime | None = None) -> int:
    t = t or utc_now()
    try:
        import zoneinfo
        return t.astimezone(zoneinfo.ZoneInfo("America/Chicago")).hour
    except Exception:
        return (t - datetime.timedelta(hours=6)).hour


def in_glm_window(t: datetime.datetime | None = None) -> bool:
    return GLM_WINDOW[0] <= chicago_hour(t) < GLM_WINDOW[1]


def git(args: list[str], cwd: Path, check: bool = True, timeout: int = 600) -> subprocess.CompletedProcess:
    r = subprocess.run(["git", *args], cwd=str(cwd), capture_output=True, text=True, encoding="utf-8", errors="replace",  # background-launch: allow windowless via _cc_kw (console_child.child_kwargs); git/node/bash tools, never the game
                       timeout=timeout, stdin=subprocess.DEVNULL, **_cc_kw(True))
    if check and r.returncode != 0:
        raise RuntimeError(f"git {' '.join(args)} (rc={r.returncode}) in {cwd}: {(r.stderr or r.stdout).strip()[:400]}")
    return r


# ---------------------------------------------------------------- index + brief header
def index_path(ops: Path) -> Path:
    return ops / "drafts" / "index.csv"


def read_index(ops: Path) -> dict[str, dict]:
    p = index_path(ops)
    if not p.exists():
        return {}
    with p.open(encoding="utf-8", newline="") as f:
        return {r["stem"]: r for r in csv.DictReader(f)}


def write_index(ops: Path, rows: dict[str, dict]) -> None:
    p = index_path(ops)
    p.parent.mkdir(parents=True, exist_ok=True)
    tmp = p.with_name(f"{p.name}.{os.getpid()}.tmp")
    with tmp.open("w", encoding="utf-8", newline="") as f:
        w = csv.DictWriter(f, FIELDS, extrasaction="ignore")
        w.writeheader()
        for k in sorted(rows):
            w.writerow(rows[k])
    tmp.replace(p)


class index_lock:
    """Exclusive lock file around index read-modify-write (several drafts finish in parallel). Stale after 120 s."""

    def __init__(self, ops: Path):
        self.p = index_path(ops).with_suffix(".lock")

    def __enter__(self):
        self.p.parent.mkdir(parents=True, exist_ok=True)
        for _ in range(600):
            try:
                os.close(os.open(str(self.p), os.O_CREAT | os.O_EXCL | os.O_WRONLY))
                return self
            except FileExistsError:
                try:
                    if time.time() - self.p.stat().st_mtime > 120:
                        self.p.unlink()
                except OSError:
                    pass
                time.sleep(0.2)
        raise RuntimeError(f"draft_feeder: index lock busy {self.p}")

    def __exit__(self, *a):
        try:
            self.p.unlink()
        except OSError:
            pass


def merge_index(ops: Path, before: dict[str, dict], after: dict[str, dict]) -> list[str]:
    """Write the rows a long pass changed (`after` vs its start snapshot `before`) into a freshly read index under index_lock, so a row
    another process added or rewrote meanwhile is never lost. A row that changed under the pass keeps the other writer's version.
    -> stems whose update was dropped for that reason."""
    conflicts = []
    with index_lock(ops):
        fresh = read_index(ops)
        for stem, row in after.items():
            if row == before.get(stem):
                continue
            if fresh.get(stem) != before.get(stem):
                conflicts.append(stem)
                continue
            fresh[stem] = row
        write_index(ops, fresh)
    for stem in conflicts:
        print(f"draft_feeder: {stem} changed while this pass ran; kept the other writer's row", file=sys.stderr)
    return conflicts


class stem_lock:
    """Per-stem execution lock: an OS byte lock on WORK/<stem>.lock (the OS drops it when the holder dies, so it is never stale).
    draft_one and collect hold it while the stem's checkout is in use; gc and rebase delete a checkout only while holding it.
    Never blocks: `with stem_lock(stem) as held:` gives False while another process holds it."""

    def __init__(self, stem: str):
        self.p = WORK / f"{stem}.lock"
        self.f = None

    def __enter__(self) -> bool:
        WORK.mkdir(parents=True, exist_ok=True)
        f = self.p.open("a+b", buffering=0)
        try:
            f.seek(0)
            if os.name == "nt":
                import msvcrt
                msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(f.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            f.close()
            return False
        self.f = f
        return True

    def __exit__(self, *a):
        if self.f is None:
            return
        try:
            self.f.seek(0)
            if os.name == "nt":
                import msvcrt
                msvcrt.locking(self.f.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                import fcntl
                fcntl.flock(self.f.fileno(), fcntl.LOCK_UN)
        finally:
            self.f.close()
            self.f = None


def log_usage(ops: Path, t0: str, t1: str, provider: str, model: str, variant: str, name: str, rc: int) -> None:
    """Same columns as ds_lane.sh / ember_runner: ts_start,ts_end,provider,model,variant,name,rc."""
    p = ops / "state" / "usage-calls.csv"
    p.parent.mkdir(parents=True, exist_ok=True)
    with p.open("a", encoding="utf-8") as f:
        f.write(f"{t0},{t1},{provider},{model},{variant},{name},{rc}\n")


def draft_line(row: dict) -> str:
    stale = " STALE" if row.get("status") == "STALE" else ""
    return (f"draft: {row['branch']}@{row['draft_sha'][:12]} model={row['model']} at={row['at']} "
            f"base={row['base_sha'][:12]}{stale}\n")


def set_brief_draft(brief: Path, row: dict) -> bool:
    """Insert or replace the single `draft:` line in the brief's header (the first key: value block). Idempotent."""
    if not brief.is_file():
        return False
    text = brief.read_text(encoding="utf-8", errors="replace")
    line = draft_line(row)
    head, sep, rest = text.partition("\n\n")
    if DRAFT_RE.search(head):
        head = DRAFT_RE.sub(lambda m: line.rstrip("\n"), head, count=1)
    else:
        head = head.rstrip("\n") + "\n" + line.rstrip("\n")
    new = head + (sep + rest if sep else "\n")
    if new != text:
        brief.write_text(new, encoding="utf-8")
    return True


# ---------------------------------------------------------------- targets
def has_draft(idx: dict[str, dict], stem: str) -> bool:
    return stem in idx and idx[stem].get("status") in ("OK", "STALE", "QUEUED", "PUSH-FAIL")


def target_files(ops: Path) -> list[tuple[str, Path, str]]:
    """(stem, source file, kind) for every READY brief, then plan files listed (one path per line, # comments) in drafts/targets.txt."""
    out: list[tuple[str, Path, str]] = []
    for p in sorted((ops / "queue" / "ready").glob("*.md")):
        out.append((p.stem, p, "brief"))
    tl = ops / "drafts" / "targets.txt"
    if tl.exists():
        for ln in tl.read_text(encoding="utf-8", errors="replace").splitlines():
            ln = ln.split("#", 1)[0].strip()
            if not ln:
                continue
            p = Path(ln) if Path(ln).is_absolute() else ops / "plans" / ln
            if p.is_file():
                out.append((p.stem, p, "plan"))
    return out


def pending_targets(ops: Path) -> list[tuple[str, Path, str]]:
    idx = read_index(ops)
    return [t for t in target_files(ops) if not has_draft(idx, t[0])]


# ---------------------------------------------------------------- prompt
def build_prompt(stem: str, src: Path, kind: str, wt: Path, branch: str) -> str:
    body = src.read_text(encoding="utf-8", errors="replace")
    plan = ""
    m = re.search(r"^Plan:\s*(\S+\.md)", body, re.M)
    if kind == "brief" and m and Path(m.group(1)).is_file():
        plan = "\n\n## Plan file (" + m.group(1) + ")\n" + Path(m.group(1)).read_text(encoding="utf-8", errors="replace")
    return f"""# DRAFT TASK {stem}: write the patch, nothing else

You are a DRAFTING model for the MC2 project (Vulkan remaster of MechCommander 2, C++20). A lane agent will later check out your branch,
build and prove it, and fix what is wrong. Your job is only to write the code the brief or plan below already describes, as ONE local commit.

Working directory (your only writable area): {wt}   Branch: {branch} (already checked out, created from origin/main).
Rules:
- Read the {kind} below in full, then re-verify its file:line anchors with `git show origin/main:<path>` / reading the files here; anchors drift.
- Implement exactly the described slice: the code AND its RED test (the test must fail against a naive pass-through/old behaviour, not just fail to compile).
- Do NOT build, run the game, deploy, touch the GPU or any file outside {wt}. No pushes, no git config changes. Static reading and small python/pytest checks are fine.
- Keep to the files the {kind} names. No debug code, no unrelated cleanup, no formatting churn. Determinism: no new unordered iteration into sim state.
- Commit with `git add <explicit paths>` then `git commit` (message: `draft({stem}): <one line>`; trailer: {TRAILER}).
- If the slice is already on origin/main or cannot be drafted (anchor missing, unverified cause), make NO commit and say why in your last line starting `NO-DRAFT:`.
- Last lines of your answer: `DRAFT-DONE files=<n> red_test=<test name or none> open_questions=<one line>`.

## The {kind} ({src})
{body}{plan}
"""


# ---------------------------------------------------------------- model runners (injectable)
def run_astra(wt: Path, prompt_file: Path, name: str, ops: Path, timeout: int = 3000) -> int:
    env = dict(os.environ, CODEX_HOME="C:/Users/user/.codex-cli", CLAUDE_PLUGIN_DATA="C:/Users/user/.claude/plugins/data/codex-openai-codex",
               CODEX_COMPANION_WRITE_SANDBOX=os.environ.get("ASTRA_SANDBOX", "danger-full-access"), TMP="F:/mc2-tmp", TEMP="F:/mc2-tmp")
    t0 = stamp()
    try:
        r = subprocess.run(["node", CODEX_COMPANION, "task", "--write", "--model", ASTRA_MODEL, "--effort", ASTRA_EFFORT, "--cwd", str(wt),  # background-launch: allow windowless via _cc_kw (console_child.child_kwargs); git/node/bash tools, never the game
                            "--prompt-file", str(prompt_file)], cwd=str(wt), capture_output=True, text=True, encoding="utf-8",
                           errors="replace", timeout=timeout, env=env, stdin=subprocess.DEVNULL, **_cc_kw(True))
        rc = r.returncode
        (WORK / f"{name}.astra.log").write_text((r.stdout or "") + "\n" + (r.stderr or ""), encoding="utf-8")
    except subprocess.TimeoutExpired:
        rc = 124
    log_usage(ops, t0, stamp(), "codex", ASTRA_MODEL, ASTRA_EFFORT, f"draft-{name}", rc)
    return rc


def run_glm(wt: Path, prompt_file: Path, name: str, ops: Path, timeout: int = 3000) -> int:
    """ds_lane.sh writes its own usage-calls row (provider zai, variant GLM_VARIANT)."""
    env = dict(os.environ, GLM_VARIANT=os.environ.get("GLM_VARIANT", "medium"))
    try:
        r = subprocess.run([BASH, str(ops / "ds_lane.sh"), str(wt), str(prompt_file), f"draft-{name}", GLM_MODEL], cwd=str(wt),  # background-launch: allow windowless via _cc_kw (console_child.child_kwargs); git/node/bash tools, never the game
                           capture_output=True, text=True, timeout=timeout, env=env, stdin=subprocess.DEVNULL, **_cc_kw(True))
        return r.returncode
    except subprocess.TimeoutExpired:
        return 124


def run_ember(wt: Path, prompt_file: Path, name: str, ops: Path, timeout: int = 0) -> int:
    """Free pool: queue a diff-answer job (the runner has no write access); `collect` applies the answer. Returns 0 when queued."""
    EMBER_Q.mkdir(parents=True, exist_ok=True)
    job = EMBER_Q / f"3-draft-{name}.md"
    ask = prompt_file.read_text(encoding="utf-8", errors="replace")
    ask = ask.replace("Commit with `git add", "(You cannot commit. Ignore the commit rule.) Do not commit; `git add").replace(
        "Last lines of your answer:", "Answer with ONE fenced ```diff block (unified diff, paths relative to the repo root, new files via /dev/null) and then:")
    job.write_text(f"<!--agent cwd={wt}-->\n" + ask, encoding="utf-8")
    log_usage(ops, stamp(), stamp(), "openrouterfree", "z-ai/glm-5.3:free", "-", f"draft-queue-{name}", 0)
    return 0


RUNNERS = {"astra": run_astra, "glm": run_glm, "openrouterfree": run_ember, "ember": run_ember}


# ---------------------------------------------------------------- draft / rebase
def fetch_main(host: Path) -> str:
    git(["fetch", "-q", "origin", "main"], host, timeout=300)
    return git(["rev-parse", "origin/main"], host).stdout.strip()


def ensure_worktree(host: Path, stem: str, base: str) -> Path:
    wt = WORK / stem
    if wt.exists():
        return wt
    WORK.mkdir(parents=True, exist_ok=True)
    git(["worktree", "add", "-q", "-B", f"draft/{stem}", str(wt), base], host)
    return wt


def drop_worktree(host: Path, stem: str) -> None:
    """Remove the draft's worktree (~0.8 GB checkout on F:); the branch stays in the host repo and on origin."""
    wt = WORK / stem
    if wt.exists():
        git(["worktree", "remove", "--force", str(wt)], host, check=False)
    if wt.exists():  # not a registered worktree (leftover dir): plain delete, then forget any dangling registration
        shutil.rmtree(wt, ignore_errors=True)
        git(["worktree", "prune"], host, check=False)


def gc_worktrees(ops: Path, host: Path = GIT_HOST, now: datetime.datetime | None = None) -> list[str]:
    """Drop draft worktrees nobody needs any more (12-17: 18 rebase checkouts = 13 GB on F:).
    Kept: QUEUED rows (ember agent cwd) and stems with no index row or a NO-DRAFT/FAIL row younger than 2 h
    (a concurrent feeder may be drafting them right now). OK/STALE stems are never redrafted, so they always go."""
    if not WORK.is_dir():
        return []
    rows = read_index(ops)
    gone = []
    for wt in sorted(p for p in WORK.iterdir() if p.is_dir()):
        row = rows.get(wt.name)
        if row is None or row.get("status") == "QUEUED":
            continue
        if row.get("status") not in ("OK", "STALE"):
            try:
                at = datetime.datetime.strptime(row.get("at", ""), "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=datetime.timezone.utc)
            except ValueError:
                at = None
            if at is not None and (now or utc_now()) - at < datetime.timedelta(hours=2):
                continue
        with stem_lock(wt.name) as held:
            if not held:   # a draft or collect is using this checkout right now (a retry keeps its old FAIL row until it ends)
                continue
            drop_worktree(host, wt.name)
        if not wt.exists():
            gone.append(wt.name)
    return gone


def finalize_commit(wt: Path, base: str, stem: str) -> str | None:
    """Make sure the model's work is exactly one commit on base; commit stray changes ourselves. None = no draft produced."""
    dirty = git(["status", "--porcelain"], wt).stdout.strip()
    if dirty:
        git(["add", "-A"], wt)
        git(["commit", "-q", "-m", f"draft({stem}): uncommitted model output\n\n{TRAILER}"], wt)
    n = git(["rev-list", "--count", f"{base}..HEAD"], wt).stdout.strip()
    if n in ("", "0"):
        return None
    if n != "1":
        git(["reset", "-q", "--soft", base], wt)
        git(["commit", "-q", "-m", f"draft({stem}): squashed model commits\n\n{TRAILER}"], wt)
    return git(["rev-parse", "HEAD"], wt).stdout.strip()


def push_branch(wt: Path, branch: str) -> bool:
    return git(["push", "-q", "--force-with-lease", "origin", f"{branch}:{branch}"], wt, check=False, timeout=300).returncode == 0


def draft_one(stem: str, ops: Path, model: str, host: Path = GIT_HOST, dry: bool = False, runners: dict | None = None,
              now: datetime.datetime | None = None, push: bool = True) -> dict:
    """Draft one target. Returns the index row (status OK | PUSH-FAIL | QUEUED | NO-DRAFT | FAIL | SKIP-WINDOW | DRY | BUSY).
    PUSH-FAIL = committed on the host branch but the push was rejected: no brief header; `rebase` retries the push."""
    src = next((t for t in target_files(ops) if t[0] == stem), None)
    if src is None:
        raise SystemExit(f"draft_feeder: no brief in queue/ready or plan in drafts/targets.txt with stem {stem}")
    _, path, kind = src
    row = {"stem": stem, "branch": f"draft/{stem}", "draft_sha": "", "base_sha": "", "model": model, "at": stamp(now), "status": "", "source": str(path)}
    if model == "glm" and not in_glm_window(now):
        row["status"] = "SKIP-WINDOW"
        return row
    with stem_lock(stem) as held:
        if not held:   # another feeder is drafting or collecting this stem right now
            row["status"] = "BUSY"
            return row
        return _draft_locked(row, path, kind, ops, model, host, dry, runners, push)


def _draft_locked(row: dict, path: Path, kind: str, ops: Path, model: str, host: Path, dry: bool, runners: dict | None,
                  push: bool) -> dict:
    stem = row["stem"]
    base = fetch_main(host)
    row["base_sha"] = base
    wt = ensure_worktree(host, stem, base)
    pf = WORK / f"{stem}.prompt.md"
    pf.write_text(build_prompt(stem, path, kind, wt, row["branch"]), encoding="utf-8")
    if dry:
        row["status"] = "DRY"
        return row
    rc = (runners or RUNNERS)[model](wt, pf, stem, ops)
    if model in ("ember", "openrouterfree"):
        row["status"] = "QUEUED" if rc == 0 else "FAIL"
    else:
        sha = finalize_commit(wt, base, stem)
        if sha is None:
            row["status"] = "NO-DRAFT" if rc == 0 else "FAIL"
        else:
            row["draft_sha"], row["status"] = sha, "OK"
            if push and not push_branch(wt, row["branch"]):
                row["status"] = "PUSH-FAIL"
        drop_worktree(host, stem)  # the commit lives on the branch; the checkout is 0.8 GB of F: per draft
    with index_lock(ops):
        rows = read_index(ops)
        rows[stem] = row
        write_index(ops, rows)
    if row["status"] == "OK" and kind == "brief":
        set_brief_draft(path, row)
    return row


def replay_commit(host: Path, draft: str, old_base: str, base: str) -> str | None:
    """Rebase a one-commit draft onto base WITHOUT a worktree (git merge-tree + commit-tree: no checkout, no F: writes).
    The draft's change is taken relative to old_base (its recorded base; draft^ when unknown or not an ancestor), so a
    multi-commit draft comes out squashed. None = conflict (or git error): the caller marks the row STALE."""
    mb = old_base
    if not mb or git(["merge-base", "--is-ancestor", mb, draft], host, check=False).returncode != 0:
        mb = f"{draft}^"
    r = git(["merge-tree", "--write-tree", f"--merge-base={mb}", base, draft], host, check=False)
    if r.returncode != 0:
        return None
    tree = r.stdout.splitlines()[0].strip()
    fmt = git(["log", "-1", "--format=%an%x00%ae%x00%aI%x00%B", draft], host).stdout
    an, ae, ad, msg = fmt.split("\x00", 3)
    env = dict(os.environ, GIT_AUTHOR_NAME=an, GIT_AUTHOR_EMAIL=ae, GIT_AUTHOR_DATE=ad)
    c = subprocess.run(["git", "commit-tree", tree, "-p", base, "-F", "-"], cwd=host, input=msg.rstrip("\n") + "\n",  # background-launch: allow git plumbing in the host repo, never the game
                       capture_output=True, text=True, encoding="utf-8", errors="replace", env=env, timeout=120, **_cc_kw(True))
    return c.stdout.strip() if c.returncode == 0 and c.stdout.strip() else None


def rebase_one(row: dict, ops: Path, host: Path = GIT_HOST, base: str | None = None, push: bool = True,
               now: datetime.datetime | None = None) -> dict:
    """Move an OK/STALE draft onto current origin/main; conflict => abort, STALE (never lose the draft).
    A PUSH-FAIL draft (never published) is pushed again, replayed first when main moved; it stays PUSH-FAIL until a push succeeds."""
    if row["status"] not in ("OK", "STALE", "PUSH-FAIL") or not row["draft_sha"]:
        return row
    base = base or fetch_main(host)
    if row["status"] == "OK" and row["base_sha"] == base:
        return row
    unpublished = row["status"] == "PUSH-FAIL"
    if unpublished and row["base_sha"] == base:
        new = row["draft_sha"]   # nothing to replay: the retry is the push alone
    else:
        new = replay_commit(host, row["draft_sha"], row.get("base_sha", ""), base)
    if new is None:
        if not unpublished:
            row["status"] = "STALE"
    else:
        with stem_lock(row["stem"]) as held:
            if held:   # never delete a checkout a draft is using
                drop_worktree(host, row["stem"])  # a leftover checkout would now be behind its branch
        git(["update-ref", f"refs/heads/{row['branch']}", new], host)
        row["draft_sha"] = new
        row["base_sha"], row["status"] = base, "OK"
        row["at"] = stamp(now)
        if push and not push_branch(host, row["branch"]):
            row["status"] = "PUSH-FAIL"
    if row["status"] != "PUSH-FAIL" and Path(row["source"]).suffix == ".md" and Path(row["source"]).parent.name == "ready":
        set_brief_draft(Path(row["source"]), row)
    return row


def rebase_all(ops: Path, host: Path = GIT_HOST, only: str | None = None, push: bool = True) -> list[dict]:
    rows = read_index(ops)
    before = {k: dict(v) for k, v in rows.items()}
    base = fetch_main(host)
    out = []
    for stem, row in rows.items():
        if only and stem != only:
            continue
        rows[stem] = rebase_one(row, ops, host, base, push)
        out.append(rows[stem])
    merge_index(ops, before, rows)
    return out


def stale_by_age(row: dict, now: datetime.datetime | None = None) -> bool:
    try:
        t = datetime.datetime.strptime(row["at"], "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=datetime.timezone.utc)
    except ValueError:
        return False
    return (now or utc_now()) - t > datetime.timedelta(days=STALE_DAYS)


# ---------------------------------------------------------------- ember collect
DIFF_RE = re.compile(r"```diff\n(.*?)\n```", re.S)


def collect(ops: Path, host: Path = GIT_HOST, push: bool = True) -> list[dict]:
    rows = read_index(ops)
    before = {k: dict(v) for k, v in rows.items()}
    done = []
    for stem, row in rows.items():
        if row["status"] != "QUEUED":
            continue
        ans = next((p for p in (ops / "reviews" / "ember").glob(f"*draft-{stem}*.md")), None)
        m = DIFF_RE.search(ans.read_text(encoding="utf-8", errors="replace")) if ans else None
        if not m:
            continue
        with stem_lock(stem) as held:
            if not held:   # another pass is using this stem's checkout: collect it next time
                continue
            wt = ensure_worktree(host, stem, row["base_sha"])
            pf = WORK / f"{stem}.ember.diff"
            pf.write_text(m.group(1) + "\n", encoding="utf-8")
            if git(["apply", "--index", "--3way", str(pf)], wt, check=False).returncode != 0:
                row["status"] = "FAIL"
            else:
                sha = finalize_commit(wt, row["base_sha"], stem)
                row["status"], row["draft_sha"], row["at"] = ("OK", sha, stamp()) if sha else ("NO-DRAFT", "", stamp())
                if sha and push and not push_branch(wt, row["branch"]):
                    row["status"] = "PUSH-FAIL"
                if row["status"] == "OK" and Path(row["source"]).parent.name == "ready":
                    set_brief_draft(Path(row["source"]), row)
            drop_worktree(host, stem)
        done.append(row)
    merge_index(ops, before, rows)
    return done


# ---------------------------------------------------------------- cli
def once(ops: Path, models: list[str], max_n: int, host: Path = GIT_HOST) -> list[dict]:
    gc_worktrees(ops, host)
    out = list(rebase_all(ops, host))
    for stem, _, _ in pending_targets(ops)[:max_n]:
        for m in models:
            if m == "glm" and not in_glm_window():
                continue
            row = draft_one(stem, ops, m, host)
            out.append(row)
            if row["status"] in ("OK", "QUEUED", "PUSH-FAIL", "BUSY"):
                break
    return out


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--ops", default=str(OPS))
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("status")
    sub.add_parser("targets")
    d = sub.add_parser("draft")
    d.add_argument("stem")
    d.add_argument("--model", default="astra", choices=MODELS + tuple(MODEL_ALIASES))
    d.add_argument("--dry", action="store_true")
    r = sub.add_parser("rebase")
    r.add_argument("stem", nargs="?")
    o = sub.add_parser("once")
    o.add_argument("--models", default="astra,glm,openrouterfree")
    o.add_argument("--max", type=int, default=3)
    sub.add_parser("collect")
    sub.add_parser("gc")
    a = ap.parse_args(argv)
    ops = Path(a.ops)
    if a.cmd == "status":
        for r_ in read_index(ops).values():
            print(f"{r_['stem']:48} {r_['status']:10} {r_['model']:6} {r_['draft_sha'][:10]} base={r_['base_sha'][:10]} {r_['at']}")
    elif a.cmd == "targets":
        for stem, p, k in pending_targets(ops):
            print(f"{stem}\t{k}\t{p}")
    elif a.cmd == "draft":
        print(draft_one(a.stem, ops, MODEL_ALIASES.get(a.model, a.model), dry=a.dry))
    elif a.cmd == "rebase":
        for r_ in rebase_all(ops, only=a.stem):
            print(r_["stem"], r_["status"], r_["draft_sha"][:10])
    elif a.cmd == "once":
        for r_ in once(ops, [MODEL_ALIASES.get(m, m) for m in a.models.split(",")], a.max):
            print(r_["stem"], r_["model"], r_["status"])
    elif a.cmd == "collect":
        for r_ in collect(ops):
            print(r_["stem"], r_["status"])
    elif a.cmd == "gc":
        for stem in gc_worktrees(ops):
            print("dropped", stem)
    return 0


if __name__ == "__main__":
    sys.exit(main())

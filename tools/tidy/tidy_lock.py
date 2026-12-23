"""Each tidy run works in its own git worktree, never in the person's tree; plus a lock file and a cooperative stop request per build tree.

WHAT: `OwnWorktree` makes a worktree of the asked commit on a new branch `tidy/<name>-<time>` in the scratch folder. The tool rewrites, builds, restores
and commits only there. The result is that branch (the tool prints how to take it over); the person's tree, index and existing branches are never
written. On exit the worktree is removed, unless it holds results that are not committed (it is kept and its path printed).

WHAT: `<tree>/.tidy.lock` holds the pid and creation time of the tool that is rewriting sources and building in that tree.
`<tree>/.tidy.stop` asks a looping tool to finish its current batch and exit.
WHY: two tidy runs over one tree edit the same headers and rebuild the same objects (the second run's baseline build died on the first
run's object files), and the only way out used to be killing compilers by image name, which also ends the other lane's builds. A refused
start and a stop request replace both.
"""
from __future__ import annotations

import json
import os
import sys
import subprocess
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from smoke_lib import child_registry  # noqa: E402  (pid liveness and creation time without os.kill)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import _git_util  # noqa: E402
import console_child  # noqa: E402

LOCK_NAME = ".tidy.lock"
STOP_NAME = ".tidy.stop"


class TidyBusy(RuntimeError):
    pass


def _read(path):
    try:
        with open(path, encoding="utf-8") as fh:
            return json.load(fh)
    except (OSError, ValueError):
        return None


def holder_alive(rec) -> bool:
    """True when the process that wrote `rec` is still the same live process (a reused pid is not the holder)."""
    if not rec:
        return False
    pid = int(rec.get("pid", 0))
    if not child_registry.pid_alive(pid):
        return False
    created, now = rec.get("created"), child_registry.process_create_time(pid)
    return created is None or now is None or int(created) == int(now)


class TidyLock:
    """Context manager: `with TidyLock(tree_abs): ...`. Raises TidyBusy when a live tool already holds the tree."""

    def __init__(self, tree_abs: str):
        self.path = os.path.join(tree_abs, LOCK_NAME)

    def __enter__(self):
        os.makedirs(os.path.dirname(self.path), exist_ok=True)
        for _ in range(3):
            try:
                fd = os.open(self.path, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
            except FileExistsError:
                rec = _read(self.path)
                if holder_alive(rec):
                    raise TidyBusy(f"{self.path} is held by pid {rec.get('pid')} ({' '.join(map(str, rec.get('argv', [])))}), "
                                   f"started {time.strftime('%H:%M:%S', time.localtime(rec.get('since', 0)))}; wait for it, or run "
                                   f"with --stop-after-batch to make a looping holder stop after its current batch")
                try:
                    os.unlink(self.path)         # the holder died without releasing
                except OSError:
                    pass
                continue
            with os.fdopen(fd, "w", encoding="utf-8") as fh:
                json.dump({"pid": os.getpid(), "created": child_registry.process_create_time(os.getpid()),
                           "argv": sys.argv[:4], "since": time.time()}, fh)
            return self
        raise TidyBusy(f"could not take {self.path}")

    def __exit__(self, *exc):
        rec = _read(self.path)
        if rec and int(rec.get("pid", 0)) == os.getpid():
            try:
                os.unlink(self.path)
            except OSError:
                pass
        return False


def request_stop(tree_abs: str) -> str:
    """Ask the tool holding `tree_abs` to stop after its current batch. -> a one-line report."""
    rec = _read(os.path.join(tree_abs, LOCK_NAME))
    if not holder_alive(rec):
        return "no tidy tool is running in this tree; nothing to stop"
    with open(os.path.join(tree_abs, STOP_NAME), "w", encoding="utf-8") as fh:
        fh.write(str(time.time()))
    return f"stop requested: pid {rec['pid']} will exit after its current batch"


def stop_requested(tree_abs: str) -> bool:
    return os.path.exists(os.path.join(tree_abs, STOP_NAME))


def clear_stop(tree_abs: str) -> None:
    try:
        os.unlink(os.path.join(tree_abs, STOP_NAME))
    except OSError:
        pass


def scratch_root() -> str:
    from smoke_lib.paths import SCRATCH_ROOT              # the one home of the scratch folder; never %TEMP% on C:
    return os.environ.get("MC2_TIDY_SCRATCH") or SCRATCH_ROOT + "/tidy-runs"


class OwnWorktree:
    """`with OwnWorktree(repo, "headers", commit) as wt:` -> wt.path (a worktree of `commit`), wt.branch (new, `tidy/<name>-<time>`).

    Only `git worktree add/remove` and `git branch` of the branch this run made touch the person's repository; nothing in its tree, its index or
    any branch that existed before. A crash may leave the folder lying; a later run never deletes it."""

    def __init__(self, repo: str, name: str, commit: str = "HEAD", scratch: str | None = None):
        self.repo, self.commit = repo, commit
        stamp = time.strftime("%m%d-%H%M%S")
        self.branch = f"tidy/{name}-{stamp}-{os.getpid()}"
        self.path = os.path.join(scratch or scratch_root(), f"tidy-{name}-{stamp}-{os.getpid()}")
        self.start = ""

    def __enter__(self):
        self.start = _git_util.git_out(self.repo, "rev-parse", "--verify", self.commit + "^{commit}")
        os.makedirs(os.path.dirname(self.path), exist_ok=True)
        # the checkout and every commit of this run are byte for byte, whatever core.autocrlf the person's git config says
        n = int(os.environ.get("GIT_CONFIG_COUNT") or 0)               # appended to any config the caller already passes this way
        # The worktree is outside the compile cache's fixed roots, so every build of this run (ours and the children's) is cold by design.
        extra = {"GIT_CONFIG_COUNT": str(n + 1), f"GIT_CONFIG_KEY_{n}": "core.autocrlf", f"GIT_CONFIG_VALUE_{n}": "false", "MC2_ALLOW_COLD": "1"}
        self.saved = {k: os.environ.get(k) for k in extra}
        os.environ.update(extra)
        try:
            _git_util.git_out(self.repo, "worktree", "add", "-q", "-b", self.branch, self.path, self.start)
        except BaseException:
            self._restore_env()
            raise
        print(f"tidy: working in {self.path} on new branch {self.branch} (from {self.start[:10]}); uncommitted work in {self.repo} "
              f"is not part of this run and is not touched", flush=True)
        return self

    def __exit__(self, *exc):
        try:
            n = int(_git_util.git_out(self.repo, "rev-list", "--count", f"{self.start}..{self.branch}"))
            dirty = []
            if os.path.isdir(self.path):
                dirty = [ln for ln in _git_util.git_out(self.path, "status", "--porcelain", "--untracked-files=no").splitlines() if ln]
        except _git_util.GitError as e:
            n, dirty = 1, [f"(git failed: {e})"]               # unknown: keep everything
        try:
            if dirty:
                print(f"tidy: {self.path} holds results that are not committed ({' '.join(dirty[:8])}); it is kept", flush=True)
            else:
                _git_util.git(self.repo, "worktree", "remove", "--force", self.path)    # this run's entry only; never `worktree prune`
                if os.path.isdir(self.path):
                    print(f"tidy: {self.path} could not be removed (a file is in use?); delete the folder yourself", flush=True)
            if n:
                print(f"tidy: result is branch {self.branch} ({n} commit(s) on {self.start[:10]}); take it over with "
                      f"`git merge --ff-only {self.branch}` or `git cherry-pick {self.start[:10]}..{self.branch}` in your tree when you choose", flush=True)
            elif not dirty:
                _git_util.git(self.repo, "branch", "-D", self.branch)          # ours, with nothing on it
                print("tidy: nothing to take over", flush=True)
        finally:
            self._restore_env()
        return False

    def _restore_env(self):
        for k, v in self.saved.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v


def prepare_tree(wt: str, tree: str, full: bool = True) -> None:
    """A fresh build tree inside the worktree, never the person's: `tree` is a plain folder name. `full` builds it whole (`ninja -t deps` needs
    the dependency log); the patch factory only needs it configured, it builds one object at a time."""
    if os.path.isabs(tree) or os.path.basename(tree) != tree:
        raise SystemExit(f"tidy: --tree {tree} must be a folder name; the run makes its own build tree in its worktree")
    if os.path.exists(os.path.join(wt, tree, "build.ninja")):
        return
    if full and tree != "build-alltargets":      # the dependency log must hold EVERY object (`all`), and only this tree is built whole
        raise SystemExit(f"tidy: --tree {tree}: a header proof needs every object built; use build-alltargets (the default)")
    if tree == "build-alltargets":
        cmd = [sys.executable, os.path.join(wt, "tools", "build_all_targets.py"), "--root-only", "--keep-going"]
    else:
        cmd = [sys.executable, os.path.join(wt, "scripts", "configure_ninja.py"), "--build-dir", tree]
    # The worktree is outside the compile cache's fixed roots, so this build is cold (a full rebuild): the cache's own override says so.
    print("tidy: preparing a build tree in the worktree (cold, no compile cache; this takes a full build): " + " ".join(cmd[1:]), flush=True)
    r = console_child.run_console(subprocess.run, cmd, cwd=wt, env=dict(os.environ, MC2_ALLOW_COLD="1"))    # background-launch: allow cmake/ninja build of the worktree's own tree, never the game
    if r.returncode or not os.path.exists(os.path.join(wt, tree, "build.ninja")):     # cmake writes build.ninja before the build: a failed build is no tree
        raise SystemExit(f"tidy: the build tree {tree} could not be made in {wt} (exit {r.returncode}); an object that did not build would leave its includers out of the proof")


def request_stop_all(tree: str, scratch: str | None = None) -> str:
    """--stop-after-batch: every live run of this scratch folder holds its own tree, so ask each of them."""
    base = scratch or scratch_root()
    reports = [request_stop(os.path.join(base, d, tree)) for d in sorted(os.listdir(base))] if os.path.isdir(base) else []
    live = [r for r in reports if r.startswith("stop requested")]
    return "; ".join(live) or "no tidy tool is running; nothing to stop"

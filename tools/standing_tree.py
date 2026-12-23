"""Standing checkouts for checks that need a whole clean tree at one commit (lint, base rot, precheck).

Measured 12-22: every `--lint` run wrote a clone of its own, 720 MB in 45,000 files plus as much again in file-table updates, and deleted it at
the end; a red row wrote a second one for the base. That was the largest writer on the scratch drive. A standing tree stays: the next check
switches it to its commit, so only the files that differ are written.

Each tree belongs to one process at a time (an OS byte lock on <tree>.lock, dropped by the OS when the holder dies), so checks that run at once never
share one. Before use the tree is brought back to what a fresh clone would be: its config, the caller's branches, tracked files as committed,
nothing else in it (ignored files too). What cannot be brought back is deleted and cloned again. No tree free: a temporary clone, as before.
"""
import contextlib
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
import _git_util  # noqa: E402
import console_child  # noqa: E402  (_git_util put scripts/ on the path)
from fs_links import is_link_or_junction  # noqa: E402
from lint_slots import LintSlots, rmtree_force, scratch_dir  # noqa: E402

# Keep local branch names as well as origin/*: board checks resolve their bases
# by name, including in a base-rot clone made from another scratch clone.
CLONE_ARGS = ("clone", "--quiet", "--shared", "--no-checkout", "--config",
              "remote.origin.fetch=+refs/heads/*:refs/heads/*")
TREES = 12            # lint slots (JOBS) + merge slots + a base tree for some of them; the lowest free one is taken, so few exist
IDLE_S = 3 * 86400    # a tree nobody used for this long is deleted
SMALL_INDEX = 1 << 20   # a repo whose index is smaller (test fixtures) is cheap to clone: it gets no standing tree


SOURCE = "mc2.standingsource"   # in the config of every tree made here: the repo it came from


class TreeError(RuntimeError):
    pass


def _git(root, *args):
    r = _git_util.git(root, *args)   # stderr stays apart: a warning is not a file name
    if r.returncode:
        raise TreeError(f"git {' '.join(args[:3])}: {(r.stderr or r.stdout or '').strip()[-400:]}")
    return r.stdout


def _others(tree):
    """Everything git does not track in `tree`: files, whole folders (empty ones too), links. Ignored files count."""
    return [p for p in _git(tree, "ls-files", "--others", "--directory", "-z").split("\0") if p]


def _remove(path):
    """Delete one untracked entry; a link goes, what it points at is never opened (shutil.rmtree does not enter junctions either)."""
    if is_link_or_junction(path):
        try:
            os.unlink(path)
        except OSError:
            os.rmdir(path)
    elif os.path.isdir(path):
        rmtree_force(path)
    else:
        os.chmod(path, 0o700)
        os.unlink(path)


def _source(root):
    """The repo to take trees from. A tree of ours stands for the repo it came from: base_rot is handed the lint tree as its root, and a pool of
    its own for each t<n> would be 720 MB more for every one, with its objects in a tree that may be deleted."""
    r = _git_util.git(root, "config", "--local", "--get", SOURCE)
    came_from = r.stdout.strip()
    return came_from if r.returncode == 0 and os.path.isdir(came_from) else root


def _refs(repo, *under):
    rows = _git(repo, "for-each-ref", "--format=%(refname) %(objectname) %(symref)", *under).splitlines()
    return {name: sha for name, sha, *sym in (r.split() for r in rows) if not sym}


def _update_refs(tree, lines):
    if lines:
        r = console_child.run_console(subprocess.run, ["git", "-C", tree, "update-ref", "--no-deref", "--stdin"], input=("\n".join(lines) + "\n").encode(),
                                      capture_output=True)   # bytes: text mode ends each line in CR LF here, and git takes no CR
        if r.returncode:
            raise TreeError(f"git update-ref: {r.stderr.decode(errors='replace').strip()[-400:]}")


def _same_refs(root, tree):
    """The tree's branches (as refs/heads and as origin/*) and tags become root's, as in a clone made now. Every object is reachable already (--shared),
    so nothing is fetched, and only names that moved are written."""
    want = {}
    for name, sha in _refs(root, "refs/heads", "refs/tags").items():
        want[name] = sha
        if name.startswith("refs/heads/"):
            want["refs/remotes/origin/" + name[len("refs/heads/"):]] = sha
    have = _refs(tree, "refs/heads", "refs/tags", "refs/remotes/origin")
    _update_refs(tree, [f"delete {name}" for name in have if name not in want])   # first: `a` must be gone before `a/b` can be
    _update_refs(tree, [f"update {name} {sha}" for name, sha in want.items() if have.get(name) != sha])


def _clone(root, tree):
    rmtree_force(tree)
    if os.path.lexists(tree):
        raise TreeError(f"{tree} cannot be removed")
    _git(root, *CLONE_ARGS, os.path.abspath(root), tree)
    for key in ("gc.auto=0", "maintenance.auto=false", f"{SOURCE}={os.path.abspath(root)}"):
        _git(tree, "config", *key.split("=", 1))
    shutil.copyfile(os.path.join(tree, ".git", "config"), tree + ".config")


def _switch(root, tree, sha):
    """An existing tree -> a clean one at sha with root's branches. Raises when the result is not exactly that."""
    if os.path.lexists(os.path.join(tree, ".git", "index.lock")):
        raise TreeError("a git run died in it")
    shutil.copyfile(tree + ".config", os.path.join(tree, ".git", "config"))
    for key in ("remote.origin.url", SOURCE):
        _git(tree, "config", key, os.path.abspath(root))
    _git(tree, "checkout", "--quiet", "--force", "--detach", sha)   # first: no branch may move under HEAD
    _same_refs(root, tree)
    for rel in _others(tree):
        _remove(os.path.join(tree, rel.rstrip("/")))
    left = _others(tree) or _git(tree, "status", "--porcelain", "--untracked-files=no").split("\n")[:3]
    if any(left):
        raise TreeError(f"not clean: {left[:3]}")
    if _git(tree, "rev-parse", "HEAD").strip() != sha:
        raise TreeError("HEAD is not the wanted commit")


def _pool(root, parent):
    """The folder of this repo's standing trees; None for a repo too small to need one."""
    try:
        index = os.path.join(root, _git(root, "rev-parse", "--git-path", "index").strip())
        if os.path.getsize(index) < SMALL_INDEX:
            return None
        common = os.path.realpath(os.path.join(root, _git(root, "rev-parse", "--git-common-dir").strip()))
    except (TreeError, OSError):
        return None
    key = hashlib.sha256(os.path.normcase(common).encode()).hexdigest()[:10]
    return os.path.join(parent or tempfile.gettempdir(), "standing-trees", key)


def _hold(path):
    """The open lock file (closing it frees the tree), or None when another process or thread has it."""
    fh = open(path, "a+")
    try:
        LintSlots._lock(fh)
        return fh
    except OSError:
        fh.close()
        return None


def _drop_idle(pool, now):
    for i in range(TREES):
        tree = os.path.join(pool, f"t{i}")
        with contextlib.suppress(OSError):
            if os.path.isdir(tree) and now - os.path.getmtime(tree + ".config") > IDLE_S:
                fh = _hold(tree + ".lock")
                if fh:
                    with fh:
                        rmtree_force(tree)


@contextlib.contextmanager
def checkout(root, sha, parent=None, prefix="lane-lint-"):
    """A whole clean checkout of the full commit id `sha` of `root`, for this caller alone until the block ends. Raises TreeError."""
    root = _source(root)
    pool, held, tree = _pool(root, parent), None, None
    if pool:
        os.makedirs(pool, exist_ok=True)
        for i in range(TREES):
            tree = os.path.join(pool, f"t{i}")
            held = _hold(tree + ".lock")
            if not held:
                continue
            try:
                try:
                    _switch(root, tree, sha)
                except (TreeError, OSError) as ex:
                    if os.path.isdir(tree):
                        print(f"standing tree {tree} is cloned again: {ex}", flush=True)
                    _clone(root, tree)
                    _switch(root, tree, sha)
                break
            except (TreeError, OSError) as ex:
                print(f"standing tree {tree} not usable: {ex}", flush=True)
                held.close()
                held = None
    if held:
        try:
            os.utime(tree + ".config")
            _drop_idle(pool, time.time())
            yield tree
        finally:
            held.close()
        return
    with scratch_dir(prefix, parent) as scratch:
        tree = os.path.join(scratch, "tree")
        _git(root, *CLONE_ARGS, os.path.abspath(root), tree)
        _git(tree, "config", SOURCE, os.path.abspath(root))
        _git(tree, "checkout", "--quiet", "--detach", sha)
        yield tree

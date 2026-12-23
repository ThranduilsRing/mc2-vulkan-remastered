#!/usr/bin/env python3
"""make_wt.py -- claim/release one of the cache-covered scratch worktrees <scratch root>/wt-pool-21..34.

WHY: a worktree outside configure_ninja.SCCACHE_FIXED_ROOTS compiles cold (a full rebuild, 10-20 h/week across lanes: findings item 3), and
the cache server cannot learn new roots while a lane builds. The pool is a fixed list of roots the server already covers, so any lane that
needs a worktree besides its slot (a study tree, a merge/baseline tree, a second branch) takes one of these instead of `git worktree add`
at a new path. Same claim model as tools/lane_slot.py: a fresh lane-registry claim marks the root busy; release drops it and keeps the warm
build tree for the next claimer. Builds in any other root are refused by configure_ninja unless MC2_ALLOW_COLD=1.

  py -3 tools/make_wt.py claim --name <lane> [--branch <b>] [--base <ref>] [--reset-branch]
        # prints the root. Without --branch the tree is detached at --base (default origin/main). An existing branch is checked out at its
        # own tip (never moved; same rules as lane_slot acquire). The same --name claims the same root again (idempotent re-entry: HEAD is
        # kept without --branch/--base; detached commits no ref holds are never switched away from without --reset-branch).
  py -3 tools/make_wt.py release <NN|path> [--discard]   # refuses a dirty tree (--discard archives the diff first); detaches at origin/main
  py -3 tools/make_wt.py status                              # each root: state, branch, claimer
  py -3 tools/make_wt.py retire-old [--apply]                # remove the old roots (01..08, 11..18) that are unclaimed, clean and unused

Scratch moved 12-21 and 12-22 (scripts/smoke_lib/paths.py). Old roots are never handed out again, but a lane that holds one keeps it: status,
release, re-entry under the same --name and a branch still checked out there keep working until it is released. One exception: a branch from before
the newest pool gets a root of the pool before (11..18), because its own configure_ninja.py refuses to build in the new ones.
"""
import argparse
import os
import re
import sys
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "scripts"))
sys.path.insert(0, os.path.join(HERE, "repo_intel"))
import configure_ninja  # noqa: E402
import install_gc  # noqa: E402
import lane_slot  # noqa: E402

POOL = configure_ninja.WT_POOL_ROOTS
OLD_POOL = getattr(configure_ninja, "WT_POOL_OLD_ROOTS", [])   # the orch bundle runs this file too, against whatever maintools has


def known():
    """Every pool root that can hold a tree: the live pool, then old roots still on disk."""
    return [*POOL, *(p for p in OLD_POOL if os.path.isdir(p))]


def pool_path(arg):
    """A pool number (23, wt-pool-23; 13 or 3 for an old root) or a pool path -> the pool root; anything else is returned normalised (and refused by
    callers)."""
    arg = arg.replace("\\", "/").rstrip("/")
    m = re.fullmatch(r"(?:wt-pool-)?0*(\d{1,2})", arg, re.I)
    name = f"wt-pool-{int(m.group(1)):02d}" if m else None
    return next((p for p in [*POOL, *OLD_POOL] if os.path.basename(p) == name), arg)


def _own_claim(name, held):
    """The pool root already claimed by lane `name`, if any."""
    for p in known():
        who = held.get(lane_slot.norm(p))
        if who and who[0] == name:
            return p
    return None


def _pick(infos, held, name, branch, before=()):
    """`before`: the roots to try first, for a branch from before the pool of today (_roots_of_an_older_base)."""
    own = _own_claim(name, held)
    if own:
        return own, False
    cont = lane_slot._continuation_slot(infos, branch) if branch else None
    if cont:
        return cont
    return lane_slot.pick_slot([i for i in infos if i["path"] in before]) or lane_slot.pick_slot([i for i in infos if i["path"] not in OLD_POOL])


def _roots_of_an_older_base(start):
    """The pool roots of the numbering before this one, when commit `start` is from before the pool of today: its own configure_ninja.py builds there,
    and refuses today's roots as "outside the cache-covered roots" (12-22: laptop and Mac branches that may not move to origin/main). From when this pool
    had fewer roots (12-23: 8 -> 14): those it knows. Else []."""
    first = getattr(configure_ninja, "WT_POOL_FIRST", None)
    rc, text, _ = lane_slot.git(lane_slot.MAIN_ROOT, "show", f"{start}:scripts/configure_ninja.py")
    if first is None or rc:
        return []
    if f"\nWT_POOL_FIRST = {first} " not in text:
        return list(OLD_POOL[:len(OLD_POOL) // 2])   # OLD_POOL is two numberings of one size, the newer one first
    knew = re.search(r"(?m)^WT_POOL_COUNT = (\d+)", text)
    return list(POOL[:int(knew[1])]) if knew and int(knew[1]) < len(POOL) else []


def wait_claim(name, base, seconds=600):
    """claim(), but a fully busy pool is waited out (bounded) instead of failing the caller: a busy pool is not a red tree."""
    import time
    end = time.monotonic() + seconds
    while True:
        try:
            return claim(name, base=base)
        except SystemExit as exc:
            left = end - time.monotonic()
            if left <= 0 or not re.match(r"claim: all [0-9]+ pool roots are busy\b", str(exc)):
                raise
            print(f"{name}: waiting for pool ({left:.0f}s left)", flush=True)
            time.sleep(min(10, left))


def _pool_lock(who):
    """The process lock claim() and release() share (pick/switch/registration vs state read/detach/claim drop)."""
    from build_tokens import _queue_lock
    rc, common, err = lane_slot.git(lane_slot.MAIN_ROOT, "rev-parse", "--git-common-dir")
    if rc:
        sys.exit(f"{who}: cannot locate the shared git directory: " + err)
    directory = (Path(lane_slot.MAIN_ROOT) / common).resolve() / "wt-pool-acquire"
    directory.mkdir(parents=True, exist_ok=True)
    return _queue_lock(directory)


def _check_room(path):
    """A new claim writes a checkout and builds: never on a drive under the owner's floor for every drive. Dispatch waits on this text (and gc runs),
    it is no refusal. lane_slot's 10 GB scratch floor is for slots and merges, which write no tree there."""
    try:
        free = lane_slot.shutil.disk_usage(os.path.dirname(path)).free / 2**30
    except OSError:
        return
    if free < lane_slot.GC_STANDING_FLOOR_GB:
        sys.exit(f"{lane_slot.DISK_FLOOR_PREFIX} {path[:2]} (pool worktrees) has {free:.0f} GiB free, under the {lane_slot.GC_STANDING_FLOOR_GB} GiB "
                 "floor for a new lane; free scratch first (`lane_slot.py gc`, `make_wt.py retire-old`)")


def _unreferenced_head(path):
    """True when HEAD is detached at a commit no ref holds (a study tree's own commits): switching away leaves them only in the reflog.
    A failed probe counts as unreferenced (fail closed)."""
    if lane_slot.git(path, "symbolic-ref", "-q", "HEAD")[0] == 0:
        return False
    rc, refs, _ = lane_slot.git(path, "for-each-ref", "--count=1", "--contains", "HEAD", "--format=%(refname)")
    return rc != 0 or not refs


def claim(name, branch=None, base=None, reset_branch=False):
    """-> the claimed root. Holds the same kind of process lock as lane_slot.acquire across pick, switch and registration.
    Re-entry (the root `name` already claims) keeps HEAD when no --branch/--base is given, and never switches away from commits no ref holds
    unless --reset-branch (Astra #112: a detached study commit was reset to origin/main)."""
    with _pool_lock("claim"):
        held = lane_slot.claims()
        if branch:
            switch_args, start = lane_slot.branch_plan(branch, base, reset_branch)
        else:
            start = base or lane_slot.integration()
            switch_args = ["switch", "--detach", start]
        before = _roots_of_an_older_base(start)
        roots = known()
        roots += [p for p in before if p not in roots]
        infos = [lane_slot.slot_info(p, set(held)) for p in roots]
        own = _own_claim(name, held)
        picked = _pick(infos, held, name, branch, before)
        if not picked:
            sys.exit(f"claim: all {len(POOL)} pool roots are busy (dirty, claimed or unmerged); run `make_wt.py status`")
        path, create = picked
        if path != own:
            _check_room(path)
        if before and path not in before and path != own:
            print(f"[make_wt] WARNING: {start} is from before {os.path.basename(path)} was a pool root: its own configure_ninja.py refuses a build there. "
                  "Rebase it on origin/main, or cherry-pick the commit that added WT_POOL_FIRST, before you build here", file=sys.stderr)
        reentry = path == own and not create and infos[roots.index(path)]["exists"]
        if reentry and not branch and not base:
            switch_args = None
        elif reentry and not reset_branch and _unreferenced_head(path):
            head = lane_slot.git(path, "rev-parse", "HEAD")[1]
            if lane_slot.git(path, "rev-parse", "--verify", "-q", f"{start}^{{commit}}")[1] != head or branch:
                sys.exit(f"claim: {name}'s root {path} is detached at {head[:9]}, which no ref holds; refusing to switch to {branch or start} "
                         "(commit it to a branch, or pass --reset-branch to leave it in the reflog)")
        if create or not os.path.isdir(path) or not infos[roots.index(path)]["exists"]:
            rc, _, err = lane_slot.git(lane_slot.MAIN_ROOT, "worktree", "add", "--detach", path, start)
            if rc:
                sys.exit("claim: worktree add failed: " + err)
        rc, _, err = lane_slot.git(path, *switch_args) if switch_args else (0, "", "")
        if rc:
            sys.exit(f"claim: git {' '.join(switch_args)} failed: " + err)
        import lane_registry  # noqa: PLC0415
        try:
            lane_registry.hand_out(Path(lane_slot.MAIN_ROOT), name, path)
            lane_registry.register_lane(Path(lane_slot.MAIN_ROOT), name, worktree=path, note="make_wt pool root")
        except Exception as e:  # noqa: BLE001
            sys.exit(f"claim: lane registration failed: {e}; the root is unclaimed, so another claim could take it")
    print(f"[make_wt] {name} -> {path} at {lane_slot.git(path, 'rev-parse', '--short', 'HEAD')[1]}")
    print(path)
    return path


def release(arg, discard=False):
    path = pool_path(arg)
    if lane_slot.norm(path) not in {lane_slot.norm(p) for p in known()}:
        sys.exit(f"release: {arg} is not a pool root ({', '.join(os.path.basename(p) for p in known())})")
    with _pool_lock("release"):   # Astra #111: a claim between the state read and the detach was detached and its claim dropped
        info = lane_slot.slot_info(path, set())
        if not info["exists"]:
            sys.exit(f"release: {path} does not exist")
        if not info["clean"]:
            if not discard:
                sys.exit(f"release: {path} has uncommitted changes; commit them, or pass --discard to archive the diff under {lane_slot.STRAY_DIR}")
            print(f"[make_wt] discarded uncommitted changes, diff saved to {lane_slot.discard_dirty(path)}")
        rc, _, err = lane_slot.git(path, "switch", "--detach", lane_slot.integration(path))
        if rc:
            sys.exit("release: detach failed: " + err)
        dropped = lane_slot.drop_claims(path)
    print(f"released {path} (was {info['branch']}); registry claims dropped: {dropped or 'none'}; build tree kept warm")
    try:
        if os.environ.get("MC2_LANE_END_REAP", "1") != "0":   # test conftests set 0
            lane_slot.reap_branch_installs(info["branch"])   # lane end: the branch-named install goes; the pool's own install stays (reused)
    except Exception as e:  # noqa: BLE001 -- a failed install reap never blocks a release; gc retries by TTL
        print(f"[make_wt] WARNING: lane-end install reap failed: {e}", file=sys.stderr)


def status():
    held = lane_slot.claims()
    print(f"integration ref: {lane_slot.integration()}")
    print(f"{'root':<10}{'branch':<44}{'clean':<7}{'merged':<8}{'free':<6}claim")
    for p in known():
        try:
            i = lane_slot.slot_info(p, set(held))
        except lane_slot.BrokenSlot as error:
            print(f"BROKEN  {error}")
            continue
        if not i["exists"]:
            print(f"{os.path.basename(p)[-2:]:<10}(not created)")
            continue
        who = held.get(lane_slot.norm(p))
        print(f"{os.path.basename(p)[-2:]:<10}{i['branch'] or '(detached)':<44}{str(i['clean']):<7}{str(i['merged']):<8}"
              f"{'yes' if p not in OLD_POOL and lane_slot.is_free(i) else 'no':<6}" + (f"{who[0]} ({lane_slot.fmt_age(who[1])})" if who else ""))


def retire_old(apply=False):
    """Remove the pool trees of an old numbering once nobody needs them: unclaimed, clean (untracked files count), HEAD held by a ref (a
    branch or origin/main keeps every commit), no live process in them, and no junction or symlink anywhere (`git worktree remove --force`
    follows a junction and empties the folder it points to; proven 12-22). Anything else is printed and kept. -> removed roots."""
    gone = []
    for p in OLD_POOL:
        if not os.path.isdir(p):
            continue
        with _pool_lock("retire-old"):
            info = lane_slot.slot_info(p, set(lane_slot.claims()))
            rc, dirty, _ = lane_slot.git(p, "status", "--porcelain", "--untracked-files=all")
            why = ("claimed" if info["claimed"] else "not a worktree" if not info["exists"] else "uncommitted or untracked files" if rc or dirty else
                   "commits no ref holds" if _unreferenced_head(p) else "a process uses it" if _in_use(p) else
                   "holds a junction or symlink" if install_gc.tree_stats(p)[2] else "")
            if why:
                print(f"[make_wt] keep {p}: {why}")
                continue
            if apply:
                rc, _, err = lane_slot.git(lane_slot.MAIN_ROOT, "worktree", "remove", "--force", p)
                if rc:
                    print(f"[make_wt] keep {p}: worktree remove failed: {err}")
                    continue
            gone.append(p)
            print(f"[make_wt] {'removed' if apply else 'would remove'} {p} (was {info['branch'] or 'detached'})")
    return gone


def _in_use(path):
    """True when a live process has its cwd or a command-line path in `path`; an unreadable process list counts as in use."""
    try:
        import psutil  # noqa: PLC0415
        want = lane_slot.norm(path)
        for p in psutil.process_iter(["pid", "cmdline"]):
            text = " ".join(p.info.get("cmdline") or [])
            try:
                text += " " + p.cwd()
            except (psutil.Error, OSError):
                pass
            if want in lane_slot.norm(text) and p.info["pid"] != os.getpid():
                return True
        return False
    except Exception:  # noqa: BLE001
        return True


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("claim")
    c.add_argument("--name", required=True, help="the claimer (lane name); the same name gets the same root back")
    c.add_argument("--branch", default=None, help="check out / create this branch; omit for a detached tree")
    c.add_argument("--base", default=None, help="start ref (default origin/main); for an existing --branch it must equal its tip")
    c.add_argument("--reset-branch", action="store_true")
    r = sub.add_parser("release")
    r.add_argument("root")
    r.add_argument("--discard", action="store_true")
    sub.add_parser("status")
    sub.add_parser("retire-old").add_argument("--apply", action="store_true")
    a = ap.parse_args(argv)
    lane_slot.refresh_integration()   # CLI only: ancestry checks must see what was just pushed to origin/main
    if a.cmd == "claim":
        claim(a.name, a.branch, a.base, a.reset_branch)
    elif a.cmd == "release":
        release(a.root, a.discard)
    elif a.cmd == "retire-old":
        retire_old(a.apply)
    else:
        status()
    return 0


if __name__ == "__main__":
    sys.exit(main())

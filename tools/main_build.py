#!/usr/bin/env python3
"""main_build.py -- the builds of the last mains, kept by the merges, so that nobody builds main again to compare with it.

WHY (12-23): in one day lanes and ab rows built a commit of main 19 times, 107 min of compiling, that a merge window had built and tested before.

A lane, from its worktree, for a "before" install of main (the exe of that commit with its own shaders and data):
  py -3 A:/Games/mc2-maintools/tools/main_build.py install [<sha>]     # default: where this branch left main; prints the install
  py -3 A:/Games/mc2-maintools/tools/main_build.py remove              # when the pictures are taken
In a slot or a pool tree that is the second standing install of its place (pc-lane-NN-b, wt-pool-NN-b), brought back to the seed and then deployed; it stays.
Until 12-23 a new folder was made for it, which make-isolated-deploy refuses there (1094 had no main side for its proof).
`install` builds only when no kept build fits. `pc_run.py -- ab:<sha>=<marks>` uses the kept builds by itself.

  main_build.py keep --tree <gated tree>   (post_push.py, after a merge) keeps that tree's build and removes the oldest beyond KEEP or MAX_BYTES
  main_build.py list

A kept build is <store>/<sha>/build64-ninja with the files of a build folder that scripts/deploy_payload.py reads (exe, stripped pdb, DLLs, SPIR-V,
asset viewer); a file that is equal in the build kept before is a hard link to it. It fits a commit when exe_fingerprint.build_current says so: the
same commit, or a later one that changed no build input. The files are read-only and are never edited in place.
"""
from __future__ import annotations

import argparse
import contextlib
import os
import re
import shutil
import stat
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "tools")]
import console_child  # noqa: E402
from smoke_lib import host_os  # noqa: E402
from smoke_lib.paths import LANE_SEED_ROOT  # noqa: E402

KEEP = 10
MAX_BYTES = 5 * 10**9
NOT_SHIPPED = re.compile(r"(?:scripts/tests|tests|roadmap|tools/ops)/")   # no deploy reads these
BUILD = "build64-ninja"      # deploy_payload finds the root of a build by this name
SUFFIX = "-main-before"      # tools/install_gc.py removes *-before installs after 2 h


def store() -> Path:
    return Path(os.environ.get("MC2_MAIN_BUILDS") or Path(LANE_SEED_ROOT).parent / "_main-builds")


@contextlib.contextmanager
def _lock(name: str, wait_s: float):
    store().mkdir(parents=True, exist_ok=True)
    with open(store() / name, "ab+") as fh, host_os.file_lock(fh, f"kept main builds: {name}", wait_s):
        yield


def _git(repo, *args) -> str:
    return console_child.run_console(subprocess.run, ["git", "-C", str(repo), *args], capture_output=True, text=True, check=True, timeout=120,
                                     stdin=subprocess.DEVNULL).stdout.strip()


def kept() -> list[Path]:
    """The kept builds, newest first."""
    if not store().is_dir():
        return []
    return sorted((p for p in store().iterdir() if len(p.name) == 40 and (p / BUILD / "mc2.exe").is_file()), key=lambda p: p.stat().st_mtime, reverse=True)


def size(folders) -> int:
    """Bytes on the disk: a file with several names counts once."""
    seen = {}
    for folder in folders:
        for p in folder.rglob("*"):
            if p.is_file():
                st = p.stat()
                seen[st.st_ino] = st.st_size
    return sum(seen.values())


def _delete(folder: Path) -> None:
    """The names of a read-only file go one by one; what other kept builds share stays readable there."""
    def writable(func, path, _exc):
        os.chmod(path, stat.S_IWRITE)
        func(path)
    shutil.rmtree(folder, onexc=writable)


def prune() -> list[str]:
    """Remove the oldest builds beyond KEEP or MAX_BYTES, and what a killed `keep` left. One that a deploy reads now waits for the next merge."""
    gone = []
    for p in store().glob("*.partial"):
        _delete(p)
    have = kept()
    while len(have) > 1 and (len(have) > KEEP or size(have) > MAX_BYTES):
        old = have.pop()
        try:
            with _lock(old.name + ".use", 0):
                _delete(old)
        except TimeoutError:
            continue
        (store() / (old.name + ".use")).unlink(missing_ok=True)
        gone.append(old.name)
    return gone


def payload(tree: Path) -> list[Path]:
    """The files of the tree's build folder that a deploy ships, as paths relative to it."""
    import deploy_payload
    build = tree / BUILD
    items = deploy_payload.enumerate_payload(str(tree), str(build), "mc2.exe", "mc2.pdb", build64_root=str(build), code_only=True)
    items += deploy_payload.viewer_payload(str(build), str(build), _git(tree, "rev-parse", "HEAD"), str(tree))
    out = set()
    for src, _, _ in items:
        with contextlib.suppress(ValueError):   # of the checkout or of Windows: the deploy finds it there again
            out.add(Path(src).resolve().relative_to(build.resolve()))
    return sorted(out)


def keep(tree: Path) -> str:
    """Keep the build of `tree`, which must be the clean build of its HEAD. -> what was done."""
    import deploy_payload
    import exe_fingerprint
    tree = Path(tree)
    head, build = _git(tree, "rev-parse", "HEAD"), tree / BUILD
    fp = exe_fingerprint.extract(build / "mc2.exe")
    if fp.get("dirty") or not fp.get("present") or not exe_fingerprint.build_current(fp.get("sha"), head, tree):
        return f"not kept: {build / 'mc2.exe'} is not the clean build of {head[:12]} (built from {fp.get('sha')})"
    with _lock("store.lock", 120):
        if (store() / head / BUILD / "mc2.exe").is_file():
            return f"{head[:12]} is kept already"
        prune()
        part, last = store() / f"{head}.partial", next(iter(kept()), None)
        new = 0
        for rel in payload(tree):
            src, dst, same = build / rel, part / BUILD / rel, last and last / BUILD / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            if same and same.is_file() and same.stat().st_size == src.stat().st_size and deploy_payload.sha256_file(str(same)) == deploy_payload.sha256_file(str(src)):
                os.link(same, dst)
                continue
            shutil.copy2(src, dst)
            os.chmod(dst, stat.S_IREAD)
            new += dst.stat().st_size
        (part / BUILD / "build.ninja").write_text("# a kept build (tools/main_build.py): nothing here can be built\n", encoding="utf-8")
        os.utime(part)
        part.rename(store() / head)
        gone = prune()
    return f"kept {head[:12]}: {new / 1e6:.0f} MB new, {len(kept())} builds, {size(kept()) / 1e9:.2f} GB" + (f", removed {', '.join(g[:12] for g in gone)}" if gone else "")


@contextlib.contextmanager
def build_for(sha: str, repo):
    """The kept build folder that fits commit `sha` of `repo`, safe from `prune` while the block runs, or None."""
    import exe_fingerprint
    for folder in kept():
        if not exe_fingerprint.build_current(folder.name, sha, repo):
            continue
        with contextlib.ExitStack() as held:
            try:
                held.enter_context(_lock(folder.name + ".use", 600))   # two lanes that ask for the same main: one deploy after the other
            except TimeoutError:
                break
            if (folder / BUILD / "mc2.exe").is_file():
                yield folder / BUILD
                return
    yield None


def _lane(repo: Path) -> Path:
    """Where this tree's before install goes: the `-b` of its place, in a tree that is no lane place a folder named after the branch."""
    import pc_run
    if place := pc_run.place_in_use(repo):
        return pc_run.lane_install_root() / f"{place}-b"
    leaf = _git(repo, "rev-parse", "--abbrev-ref", "HEAD").rsplit("/", 1)[-1]
    return pc_run.lane_install_root() / f"{repo.name if leaf == 'HEAD' else leaf}{SUFFIX}"


def in_use(target: Path) -> str:
    """Who uses the install now, '' = nobody. The caller holds its turn already."""
    import standing_install
    from smoke_lib import deploy_lease
    try:
        deploy_lease.wait_free(str(target), 0)
        standing_install.refuse_if_running(target)
    except (deploy_lease.LeaseError, standing_install.Busy) as ex:
        return " ".join(str(ex).split())
    return ""


def same_build(sha: str, repo: Path) -> str:
    """The commit to deploy for `sha`: that of the kept build that fits it when only files that no deploy reads changed between them, so that the exe and the
    manifest name one commit (visual_verify/ab.py refuses an install where they differ), else `sha`."""
    with build_for(sha, repo) as folder:
        have = folder.parent.name if folder else sha
    return have if all(NOT_SHIPPED.match(f) for f in _git(repo, "diff", "--name-only", "--no-renames", have, sha).splitlines()) else sha


def install(repo: Path, ref: str | None) -> int:
    """Fill the before install. One that somebody uses is refused at once, in one line."""
    import pc_run
    target = _lane(repo)
    with contextlib.ExitStack() as turn:
        try:
            turn.enter_context(pc_run.ab_turn(target, 0))
        except TimeoutError:
            with open(f"{target}.ab-lock", "rb") as fh:
                fh.seek(1)   # byte 0 is the lock
                return _refused(target, fh.read(300).decode("utf-8", "replace") or "another ab row or main_build of this lane")
        who = in_use(target)
        return _refused(target, who) if who else _install(repo, ref, target)


def _refused(target: Path, who: str) -> int:
    print(f"main_build: REFUSED, {target.as_posix()} is in use: {who}")
    return 75


def _install(repo: Path, ref: str | None, target: Path) -> int:
    import pc_run
    sha = _git(repo, "rev-parse", "--verify", f"{ref}^{{commit}}") if ref else _git(repo, "merge-base", "HEAD", "origin/main")
    wanted, sha, began = sha, same_build(sha, repo), time.monotonic()
    out = Path(console_child.scratch_env()["TEMP"]) / f"{target.name}.log"
    ctx = pc_run.Ctx(repo, target, out.parent, pc_run.pc_profile.jobs())
    with open(out, "wb") as log, pc_run.ab_turn(pc_run.AB_TREE, 3600):
        rc = pc_run._ab_before(ctx, log, Path(pc_run.AB_TREE), target, sha)
    text = out.read_text(encoding="utf-8", errors="replace")
    if rc:
        print("\n".join(text.splitlines()[-25:]) + f"\nmain_build: FAILED rc={rc}, log {out}")
        return rc
    how = "with the kept build, nothing compiled" if pc_run.KEPT_BUILD in text else "no kept build fits: built"
    print(f"main_build: {target.as_posix()} holds {sha[:12]}{'' if sha == wanted else f', the same build and data as {wanted[:12]}'} ({how}, "
          f"{time.monotonic() - began:.0f} s). " + ("It stays; use it with --install" if not target.name.endswith(SUFFIX) else "Remove it when you are done: main_build.py remove"))
    return 0


def remove(repo: Path) -> int:
    target = _lane(repo)
    if target.is_dir() and target.name.endswith(SUFFIX):
        import pc_run
        with pc_run.ab_turn(target, 600):
            shutil.rmtree(target)
        print(f"main_build: removed {target}")
    elif not target.name.endswith(SUFFIX):
        print(f"main_build: {target.as_posix()} is the second standing install of this place, it stays")
    return 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("install", help="put a commit of main into this lane's before install")
    p.add_argument("sha", nargs="?")
    sub.add_parser("remove", help="remove this lane's before install")
    sub.add_parser("list")
    p = sub.add_parser("keep")
    p.add_argument("--tree", required=True)
    a = ap.parse_args(argv)
    if a.cmd == "keep":
        print("main_build:", keep(Path(a.tree)))
        return 0
    if a.cmd == "list":
        for f in kept():
            print(f.name, time.strftime("%m-%d %H:%M", time.localtime(f.stat().st_mtime)))
        print(f"{len(kept())} builds, {size(kept()) / 1e9:.2f} GB in {store()}")
        return 0
    repo = Path(_git(Path.cwd(), "rev-parse", "--show-toplevel"))
    return install(repo, a.sha) if a.cmd == "install" else remove(repo)


if __name__ == "__main__":
    sys.exit(main())

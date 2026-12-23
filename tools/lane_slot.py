#!/usr/bin/env python3
"""lane_slot.py -- fixed pool of lane worktrees (count from configure_ninja.SLOT_COUNT) so the sccache base-dir list stays fixed and
each slot keeps its warm Ninja tree between lanes.

  py -3 tools/lane_slot.py acquire --branch <name> [--base <ref>] [--reset-branch] [--no-warm]
        # pick/create a free slot; new branch = created at --base (default origin/main); EXISTING branch = checked out at its own tip,
        # never moved (a differing --base is refused unless --reset-branch); when it is already checked out in a clean, unclaimed pool slot
        # that slot is reused (continuing a lane keeps its warm tree); prints HEAD, starts the warm build (pid in <tree>/warm.pid)
  py -3 tools/lane_slot.py release <slot|slot03|path> [--discard]   # refuses a dirty slot (--discard archives the diff to
        # E:/mc2-live/proofs/stray-diffs first); drops the claim and detaches; retains install/scratch
  py -3 tools/lane_slot.py gc [--hours 6] [--dry-run]              # unclaimed merged/aged installs and slot scratch (transient installs 2 h, never protected/in-use); archives crashes first
  py -3 tools/lane_slot.py refresh-free [--limit 3]                 # after a main push: detach free slots at origin/main, warm their ninja + unit trees
  py -3 tools/lane_slot.py status                                   # shows each claiming lane and its age
  py -3 tools/lane_slot.py doctor                                   # reports slots with invalid HEAD and their last reflog entry
  py -3 tools/lane_slot.py retire <slot>                            # remove a free, detached, play-merged retiring slot

A slot is free when it exists, is git-clean, is not claimed in the lane registry, and its branch is an ancestor of the integration ref
(origin/main, scripts/integration_ref.py; or has a refs/archive/<branch> ref) or it is detached. Slots 1..SLOT_COUNT are the pool;
RETIRING_SLOTS (slot11) are listed as RETIRING, never handed out, and only `retire` removes them.
Never touches owner-test-*, v0.4c, mods or drive I:.
"""
import argparse
import datetime
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path
import tarfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "scripts"))
sys.path.insert(0, os.path.join(HERE, "repo_intel"))
import configure_ninja  # noqa: E402
import console_child  # noqa: E402  (BELOW_NORMAL + CREATE_NO_WINDOW for every child)
import integration_ref  # noqa: E402
import install_gc  # noqa: E402  (TTL policy, live-process check, sizes)
import seed_restamp  # noqa: E402  (re-stamp the lean seed receipts after install deletes)
import slot_lock  # noqa: E402  (12-17 hard lock: no acquire/release/reset of a slot a live lane owns; merges only in merge slots)

NIFTY = "claude/nifty-mendeleev"   # legacy: only the fallback for a repo whose integration ref does not resolve (fixtures)
PLAY = "claude/play-1113"          # legacy: dead pin (12eec0e49), fallback only
MAX_SLOTS = configure_ninja.SLOT_COUNT
SLOT_PATHS = [f"A:/Games/mc2-slot{n:02d}" for n in range(1, MAX_SLOTS + 1)]
RETIRING_SLOTS = [f"A:/Games/mc2-slot{n:02d}" for n in configure_ninja.RETIRING_SLOT_NUMBERS]
assert not set(SLOT_PATHS) & set(RETIRING_SLOTS), "a slot cannot be both pooled and retiring"
MAIN_ROOT = "A:/Games/mc2-main"
from smoke_lib.paths import (CRASH_ROOT, INSTALL_ROOT, LANE_INSTALL_ROOT, LANE_INSTALL_ROOTS, PROTECTED_PREFIXES, SCRATCH_ROOT, STRAY_ROOT,  # noqa: E402
                             is_protected_install, place_of_tree, scratch_roots)

INSTALLS = INSTALL_ROOT
LANE_INSTALLS = LANE_INSTALL_ROOT   # new lane installs live next to a lean seed (D:/mc2-seed since 12-22); INSTALLS keeps merge + legacy installs


def install_roots():
    """Every install root gc and ownership scan: D:/mc2-installs, the root of new lane installs and, unless a caller (a test) points LANE_INSTALLS
    elsewhere, the other roots that hold some."""
    return tuple(dict.fromkeys((INSTALLS, LANE_INSTALLS, *(LANE_INSTALL_ROOTS if LANE_INSTALLS == LANE_INSTALL_ROOT else ()))))


SCRATCH_FLOOR_GB = 10   # F: scratch/merge installs: a lane or merge slot writes no new install there, so only a hard floor
SCRATCH = SCRATCH_ROOT



def scratches():
    """Every scratch root gc covers: the live one and, while they exist, the old ones. A caller that points SCRATCH elsewhere (tests) gets only that."""
    return tuple(dict.fromkeys((SCRATCH, *scratch_roots()))) if SCRATCH == SCRATCH_ROOT else (SCRATCH,)


STRAY_DIR = STRAY_ROOT
PROTECTED = PROTECTED_PREFIXES   # ONE shared list (scripts/smoke_lib/paths.py); also used by cleanup_lane_install.py and tools/install_gc.py
CRASH_ARCHIVE = CRASH_ROOT
# Disk budget (owner 12-09 "shrink our lane sizes"): acquire refuses a new slot when the installs drive (F:) or the worktree drive (A:) is
# under these GiB free (env MC2_MIN_FREE_GB="G,A" overrides); the standing floor for every drive is 30 GB.
MIN_FREE_GB = (30, 40, 10)   # F: installs (12-16; F: has ~56 GB, owner floor 30), A: worktrees, C: system (ordered G,A,C). C at 10: lanes write nothing to C: (scratch_env), and C: free swings with pagefile.sys under build load (owner 12-10: C: free space is not a launch blocker)
STALE_SECS = 3600            # status marks a busy slot STALE when nothing in it moved for this long and no warm build runs (report only: nothing is freed)
RECENT_SECS = 600            # release leaves a scratch folder alone when any file in it changed this recently (an agent may still run)
# Slot-local, git-ignored scratch and build trees that are NOT the warm pool (build64-ninja, build-cc-tests, build-cc-tgdump stay):
# release deletes them, so a released slot costs its warm trees only (measured 12-09: scratch 52 GB + these trees 20 GB over 8 slots).
RELEASE_PRUNE = ("scratch", "build-finish-base", "build-clang-rel", "build64-tests", "build-alltargets")


GIT_CREATIONFLAGS = 0   # status sets NORMAL_PRIORITY_CLASS (0x20): at BELOW_NORMAL a git call starves for >6 s on a 100%-CPU host
GIT_TIMEOUT = 120      # seconds a single git call may take; a hung call must not hang the tool (status was seen >120 s)
STATUS_GIT_TIMEOUT = 6  # `status` budget per git call: it answers in under ~10 s even when a slot's git is wedged
TIMED_OUT = 124


def git(root, *args, timeout=None):
    """-> (rc, stdout, stderr). A call over its timeout is killed and returns rc TIMED_OUT (never "clean", never "free")."""
    limit = timeout or GIT_TIMEOUT
    slot_lock.refuse_live_from_test(root, args, "lane_slot git")   # a test never moves a live slot (12-17 slot03 x4)
    try:
        r = console_child.run_console(subprocess.run, ["git", "-C", root, *args], capture_output=True, text=True,
                                      stdin=subprocess.DEVNULL, timeout=limit, **({"creationflags": GIT_CREATIONFLAGS} if GIT_CREATIONFLAGS else {}))
    except subprocess.TimeoutExpired:
        return TIMED_OUT, "", f"git {' '.join(args[:2])} timed out after {limit}s"
    return r.returncode, r.stdout.strip(), r.stderr.strip()


_INTEGRATION_CACHE = []   # `status` resolves the ref once for all slots instead of once per slot


def integration(root=None):
    """The ref a lane merges into and a released slot detaches at: origin/main (scripts/integration_ref.py). A repo where it does not
    resolve (a fixture) falls back to the legacy play, then nifty branch."""
    root = root or MAIN_ROOT
    if _INTEGRATION_CACHE:
        return _INTEGRATION_CACHE[0]
    ref = integration_ref.resolve(root, timeout=GIT_TIMEOUT, creationflags=GIT_CREATIONFLAGS)
    if ref:
        return ref
    for legacy in (PLAY, NIFTY):
        if git(root, "rev-parse", "--verify", "-q", legacy + "^{commit}")[0] == 0:
            return legacy
    return integration_ref.name()


def refresh_integration(root=None):
    """Best-effort `git fetch origin main` so ancestry checks see what the orchestrator just pushed; a failure changes nothing."""
    git(root or MAIN_ROOT, "fetch", "--quiet", "origin", "main", timeout=300)


def host_busy():
    """True while a ninja/cl/link process runs on this host: a warm build started now would only queue behind (or starve) a lane's build."""
    if os.name != "nt":
        return False
    try:
        import proc  # noqa: PLC0415
        busy = proc.image_running("ninja.exe", "cl.exe", "link.exe", timeout=5)
        return True if busy is None else busy   # None = UNKNOWN (hung/failed snapshot): assume busy
    except Exception:  # noqa: BLE001 -- unknown inventory: assume busy, never start the warm build
        return True


STALE_EXCLUDES = (".claude/agents/mc2-lane.md", "notes/")   # hid notes-only worktrees (clean/free) and notes from untracked.tar


def strip_stale_excludes(root=None):
    """Remove STALE_EXCLUDES from the shared .git/info/exclude (idempotent). -> True when the file changed."""
    rc, common, _ = git(root or MAIN_ROOT, "rev-parse", "--git-common-dir")
    if rc:
        return False
    p = os.path.join(root or MAIN_ROOT, common, "info", "exclude")
    try:
        with open(p, newline="") as f:
            lines = f.read().splitlines(keepends=True)
    except OSError:
        return False
    keep = [ln for ln in lines if ln.strip() not in STALE_EXCLUDES]
    if len(keep) == len(lines):
        return False
    with open(p, "w", newline="") as f:
        f.writelines(keep)
    return True


def norm(p):
    return p.replace("\\", "/").rstrip("/").lower()


def registry_lanes():
    """All lane registry entries (stale ones included, flagged); [] with a warning when the registry is unreadable."""
    try:
        import lane_registry  # noqa: PLC0415
        from pathlib import Path  # noqa: PLC0415
        return lane_registry.list_lanes(Path(MAIN_ROOT))["lanes"]
    except Exception:  # noqa: BLE001 -- registry unreadable: treat nothing as claimed but say so
        print("[lane_slot] WARNING: lane registry unreadable; claims not checked", file=sys.stderr)
        return []


def claims():
    """{normalised worktree: (lane name, age_secs)} for fresh (non-stale) registry lanes."""
    return {norm(e.get("worktree", "")): (e.get("name") or e.get("lane") or "?", e.get("age_secs"))
            for e in registry_lanes() if not e.get("stale")}


def claimed_worktrees():
    """Normalised worktree paths of fresh (non-stale) lanes in the lane registry."""
    return set(claims())


def fmt_age(secs):
    if secs is None:
        return "?"
    return f"{secs // 3600}h{secs % 3600 // 60:02d}m" if secs >= 3600 else f"{secs // 60}m"


def drop_claims(path):
    """Release only claims belonging to this slot, in one locked registry operation."""
    try:
        import lane_registry  # noqa: PLC0415
        from pathlib import Path  # noqa: PLC0415
        return lane_registry.release_worktree(Path(MAIN_ROOT), path)["released"]
    except Exception as e:  # noqa: BLE001
        sys.exit(f"release: lane registry release failed: {e}")


def discard_dirty(path):
    """Archive index, worktree and untracked bytes separately before reset/clean."""
    os.makedirs(STRAY_DIR, exist_ok=True)
    stem = f"{STRAY_DIR}/{os.path.basename(path)}-{datetime.date.today().isoformat()}"
    archive, n = stem, 1
    while True:
        try:
            os.mkdir(archive)
            break
        except FileExistsError:
            n += 1
            archive = f"{stem}-{n}"
    try:
        for name, args in (("index.patch", ("--cached",)), ("worktree.patch", ())):
            rc, _, err = git(path, "diff", *args, "--binary", f"--output={archive}/{name}")
            if rc:
                raise OSError(f"{name}: {err}")
        files = console_child.run_console(subprocess.run, ["git", "-C", path, "ls-files", "--others", "--exclude-standard", "-z"],
                               check=True, capture_output=True, stdin=subprocess.DEVNULL).stdout
        with tarfile.open(f"{archive}/untracked.tar", "w") as tar:
            for raw in files.split(b"\0"):
                if raw:
                    name = os.fsdecode(raw)
                    tar.add(os.path.join(path, name), arcname=name, recursive=False)
    except (OSError, subprocess.CalledProcessError, tarfile.TarError) as e:
        sys.exit(f"release: archive failed, nothing discarded: {e}")
    for args in (("reset", "--hard", "-q"), ("clean", "-fdq")):  # no -x: ignored build trees stay
        rc, _, err = git(path, *args)
        if rc:
            sys.exit(f"release: {args[0]} failed; archive kept at {archive}: {err}")
    return archive


class BrokenSlot(RuntimeError):
    pass


def slot_info(path, claimed):
    info = {"path": path, "exists": os.path.isdir(path), "clean": False, "branch": None, "claimed": norm(path) in claimed, "merged": False}
    if not info["exists"]:
        return info
    rc, status, err = git(path, "status", "--porcelain", "--", ".", f":(exclude){HOOK_SEEDED_FILE}")
    if rc and not os.path.exists(os.path.join(path, ".git")):
        info["exists"] = False   # a directory that is not a worktree (an empty remnant of a retired slot) is not a slot
        return info
    if rc:
        raise BrokenSlot(f"{path}: {err}")
    # Only the hook-seeded agent file is ignored. The lane's notes/ count as work: a worktree holding just its state note is
    # a live lane, not a free slot (an exclude in the shared .git/info/exclude hid them in every worktree).
    info["clean"] = status == ""
    rc, branch, _ = git(path, "symbolic-ref", "--short", "-q", "HEAD")
    info["branch"] = branch if rc == 0 and branch else None
    b = info["branch"]
    info["merged"] = (b is None or git(path, "merge-base", "--is-ancestor", b, integration(path))[0] == 0
                      or git(path, "rev-parse", "--verify", "-q", f"refs/archive/{b}")[0] == 0)
    return info


def _gitdir(path):
    g = Path(path) / ".git"
    if g.is_file():
        try:
            line = g.read_text(encoding="utf-8").strip()
        except OSError:
            return None
        return Path(line[8:]) if line.startswith("gitdir: ") else None
    return g if g.is_dir() else None


def slot_idle_secs(path, now=None):
    """Seconds since anything a live lane touches in this slot last changed: its HEAD reflog (commit, checkout, rebase, reset), lane notes,
    and the build trees' ninja/warm logs. None when none of those exist. File mtimes only (git index is excluded: `status` itself refreshes it)."""
    now = time.time() if now is None else now
    cands = []
    gd = _gitdir(path)
    if gd:
        cands.append(gd / "logs" / "HEAD")
    notes = Path(path) / "notes"
    if notes.is_dir():
        cands.append(notes)
        cands += [f for f in notes.iterdir() if f.is_file()]
    for tree in Path(path).glob("build*"):
        cands += [tree / ".ninja_log", tree / "warm.log"]
    ages = []
    for c in cands:
        try:
            ages.append(now - c.stat().st_mtime)
        except OSError:
            pass
    return max(0.0, min(ages)) if ages else None


def warm_build_live(path):
    from proc import pid_alive  # noqa: PLC0415
    for tree in Path(path).glob("build*"):
        pid = tree / "warm.pid"
        try:
            if pid.is_file() and pid_alive(int(pid.read_text().strip())):
                return True
        except (OSError, ValueError):
            continue
    return False


def slot_stale(info, claim_age_s=None, idle_secs=None, warm_live=False, stale_secs=None):
    """(stale, text): a BUSY slot whose lane shows no life: no live warm build, a registry claim/registration older than the window (or none),
    and no file activity inside the window. Free slots are never stale. Pure: the caller supplies the readings."""
    limit = STALE_SECS if stale_secs is None else stale_secs
    if not info.get("exists") or is_free(info) or warm_live:
        return False, ""
    if claim_age_s is not None and claim_age_s < limit:
        return False, ""
    if idle_secs is not None and idle_secs < limit:
        return False, ""
    return True, "STALE: no activity for " + (fmt_age(int(idle_secs)) if idle_secs is not None else fmt_age(int(claim_age_s)) if claim_age_s is not None else "?+")


def is_free(info):
    return info["exists"] and info["clean"] and not info["claimed"] and info["merged"]


def pick_slot(infos):
    """Return (path, create) for the first free slot; create=True when a new slot worktree must be made; None when full."""
    for i in infos:
        if is_free(i):
            return i["path"], False
    for i in infos:
        if not i["exists"]:
            return i["path"], True
    return None


def branch_plan(branch, base, reset_branch, root=None):
    """-> (switch args, start ref). An existing branch is NEVER moved: it is checked out at its own tip; a --base that
    differs from that tip is refused unless --reset-branch (2026-11-07: `switch -C` wiped rt-scene-1). A new branch is created at base (default origin/main)."""
    root = root or MAIN_ROOT
    rc, tip, _ = git(root, "rev-parse", "--verify", "-q", f"refs/heads/{branch}")
    if rc:
        return ["switch", "-c", branch, base or integration(root)], base or integration(root)
    if base:
        rc, want, err = git(root, "rev-parse", "--verify", "-q", f"{base}^{{commit}}")
        if rc:
            sys.exit(f"acquire: --base {base} does not resolve: {err}")
        if want != tip:
            if not reset_branch:
                sys.exit(f"acquire: branch {branch} exists at {tip[:9]} but --base {base} is {want[:9]}; refusing to move it "
                         "(drop --base to check it out at its own tip, or pass --reset-branch to discard its commits from the branch name)")
            return ["switch", "-C", branch, base], base
    return ["switch", branch], branch


def base_warning(base, root=None):
    """A warning line when --base is not the integration ref's current tip (a lane cut from a stale base inherits reds and merges badly;
    retrospective-week L12/L30), else None. Warn-only: a deliberate base (a continuation, a fix under test) stays allowed."""
    root = root or MAIN_ROOT
    if not base:
        return None
    tip_rc, tip, _ = git(root, "rev-parse", "--verify", "-q", integration(root) + "^{commit}")
    base_rc, want, _ = git(root, "rev-parse", "--verify", "-q", base + "^{commit}")
    if tip_rc or base_rc or tip == want:
        return None
    return f"WARNING: --base {base} ({want[:9]}) is not {integration(root)}'s current tip ({tip[:9]}); the lane will start on a stale base"


HOOK_SEEDED_FILE = ".claude/agents/mc2-lane.md"   # seeded into every worktree by a hook: not the lane's work, never "dirty"


DISK_FLOOR_PREFIX = "acquire: DISK-FLOOR"   # machine-readable start of a floor refusal: dispatch skips (no DISPATCH-REFUSED) on it
GC_STANDING_FLOOR_GB = 30   # gc treats every install root as low-disk under this too (owner standing floor for every drive)


def acquire_floors(verbose=False):
    """(installs, worktrees, system) GiB floors: MIN_FREE_GB or the MC2_MIN_FREE_GB override. ValueError on a malformed override."""
    env = os.environ.get("MC2_MIN_FREE_GB", "")
    if not env:
        return MIN_FREE_GB
    parts = [float(x) for x in env.split(",")]
    if len(parts) not in (2, 3):
        raise ValueError(env)
    floors = tuple(parts) + tuple(MIN_FREE_GB[len(parts):])
    if verbose:
        print(f"[lane_slot] MC2_MIN_FREE_GB override in effect: floors G,A,C = {floors} GiB (default {MIN_FREE_GB})")
    return floors


def acquire_checks(floors=None):
    """(label, path, floor) for every drive acquire checks."""
    floors = acquire_floors() if floors is None else floors
    return (("installs", LANE_INSTALLS, floors[0]), ("worktrees", MAIN_ROOT, floors[1]), ("scratch", SCRATCH, SCRATCH_FLOOR_GB),
            ("system", "C:/", floors[2]))


def _drive(path):
    return os.path.splitdrive(os.path.abspath(str(path)))[0].upper()


def acquire_floor(root, floors=None):
    """GiB free under which `acquire` refuses because of the drive holding `root` (the max of every acquire check on that drive; 0 = none).
    Brief 190: A: (lane installs + worktrees) = max(installs, worktrees) = 40; F: (scratch, merge installs) = SCRATCH_FLOOR_GB."""
    try:
        floors = acquire_floors() if floors is None else floors
    except ValueError:
        floors = MIN_FREE_GB
    d = _drive(root)
    return max([fl for _l, p, fl in acquire_checks(floors) if _drive(p) == d] or [0])


def gc_floor(root, floors=None):
    """gc's low-disk threshold for an install root: never below the acquire floor (so gc frees space before acquire refuses), and never
    below the owner's 30 GB standing floor (F: behaviour unchanged)."""
    return max(acquire_floor(root, floors), GC_STANDING_FLOOR_GB)


def check_disk_budget():
    """Exit when the installs drive or the worktree drive is under its free-space floor (see MIN_FREE_GB); unreadable drives pass.
    The message starts with DISK_FLOOR_PREFIX so dispatch can tell a disk floor (wait + gc) from a real claim failure."""
    try:
        floors = acquire_floors(verbose=True)
    except ValueError:
        sys.exit(f"acquire: MC2_MIN_FREE_GB must be 'G_GB,A_GB[,C_GB]', got {os.environ.get('MC2_MIN_FREE_GB', '')!r}")
    for label, path, floor in acquire_checks(floors):
        try:
            free = shutil.disk_usage(path).free / 2**30
        except OSError:
            continue
        if free < floor:
            sys.exit(f"{DISK_FLOOR_PREFIX} {path[:2]} ({label}) has {free:.0f} GiB free, under the {floor:.0f} GiB floor for a new lane; "
                     "free scratch first (`lane_slot.py gc`, release finished slots) or set MC2_MIN_FREE_GB=G,A[,C]")


def prune_slot_tree(path):
    """Delete the slot's git-ignored scratch and non-warm build trees (RELEASE_PRUNE); never a tree holding tracked files. Returns names removed."""
    removed = []
    for name in RELEASE_PRUNE:
        d = os.path.join(path, name)
        if not os.path.isdir(d):
            continue
        if _is_link(d):
            print(f"[lane_slot] prune kept {d}: link or junction")
            continue
        rc, out, err = git(path, "ls-files", "--", name)
        if rc != 0:   # fail closed: a timeout or index.lock must never read as "nothing tracked"
            print(f"[lane_slot] prune kept {d}: git ls-files failed rc={rc} {err.strip()[:120]}")
            continue
        if out.strip():
            print(f"[lane_slot] prune kept {d}: holds tracked files")
            continue
        # scratch is per-folder (a lane may still be working in one); a build tree goes whole.
        targets = [e.path for e in os.scandir(d)] if name == "scratch" else [d]
        for t in targets:
            _prune_one(t, d, path)
        if name == "scratch" and not os.listdir(d):
            os.rmdir(d)
        if not os.path.exists(d):
            removed.append(name)
    return removed


def _is_link(p):
    return os.path.islink(p) or getattr(os.path, "isjunction", lambda _: False)(p)


def _newest_mtime(p):
    newest = 0.0
    for parent, dirs, files in os.walk(p, followlinks=False):
        for n in files + dirs:
            try:
                newest = max(newest, os.lstat(os.path.join(parent, n)).st_mtime)
            except OSError:
                pass
    try:
        return max(newest, os.lstat(p).st_mtime)
    except OSError:
        return newest


def _pdbs_only_with_dump(files):
    """Crash evidence: a pdb is archived only when a dump is in the same set (dumps are 0.15 GB of 52.8 GB in E:/mc2-live/crashes; DISK-G-RCA-1211)."""
    if any(str(f).lower().endswith((".dmp", ".mdmp")) for f in files):
        return list(files)
    return [f for f in files if not str(f).lower().endswith(".pdb")]


def _archive_evidence(target, root, path):
    """Move *.dmp/*.pdb below `target` to E:/mc2-live/crashes/<slot>-scratch-<date>/ before it is deleted; False when a move failed (keep the folder)."""
    stamp = datetime.date.today().isoformat()
    base = Path(CRASH_ARCHIVE) / f"{os.path.basename(norm(path))}-scratch-{stamp}"
    files = [os.path.join(p, n) for p, _, fs in os.walk(target, followlinks=False) for n in fs if n.lower().endswith((".dmp", ".mdmp", ".pdb"))]
    if os.path.isfile(target) and target.lower().endswith((".dmp", ".mdmp", ".pdb")):
        files = [target]
    files = _pdbs_only_with_dump(files)
    for f in files:
        dst = base / os.path.relpath(f, root)
        try:
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.move(f, str(dst))
        except OSError as e:
            print(f"[lane_slot] prune kept {target}: crash file {f} not archived: {e}")
            return False
    return True


def _prune_one(target, root, path):
    """Delete one scratch folder/file or build tree; skips links/junctions and anything recently written, continues on any error."""
    if _is_link(target):
        print(f"[lane_slot] prune kept {target}: link or junction")
        return False
    if root != target and time.time() - _newest_mtime(target) < RECENT_SECS:
        print(f"[lane_slot] prune kept {target}: written in the last {RECENT_SECS // 60} min")
        return False
    if root != target and not _archive_evidence(target, root, path):
        return False
    errors = []

    def onexc(func, p, exc):
        try:
            os.chmod(p, 0o700)
            func(p)
        except OSError as e:
            errors.append(f"{p}: {e}")
    try:
        if os.path.isdir(target):
            shutil.rmtree(target, onexc=onexc)
        else:
            os.remove(target)
    except OSError as e:
        errors.append(f"{target}: {e}")
    if errors:
        print(f"[lane_slot] prune kept part of {target}: {len(errors)} error(s), first: {errors[0]}")
        return False
    return True


def _slot_lock(who):
    """The lock acquire() and release() share (looked up at call time). No timeout, so never call it while already holding it."""
    import build_tokens  # noqa: PLC0415
    rc, common, err = git(MAIN_ROOT, "rev-parse", "--git-common-dir")
    if rc:
        sys.exit(f"{who}: cannot locate the shared git directory: " + err)
    directory = (Path(MAIN_ROOT) / common).resolve() / "slot-acquire"
    directory.mkdir(parents=True, exist_ok=True)
    return build_tokens._queue_lock(directory)


def acquire(branch, base=None, reset_branch=False, no_warm=False):
    from smoke_lib import drive_guard   # owner 12-16: G: died; refuse before claiming rather than fail inside the lane
    try:
        drive_guard.check(SCRATCH, drive_guard.FAST)
        drive_guard.check(INSTALL_ROOT, drive_guard.FAST)
        drive_guard.check(CRASH_ROOT, drive_guard.BULK)
    except drive_guard.DriveRefused as ex:
        sys.exit(f"acquire: {ex}")
    check_disk_budget()
    # A separate process-owned lock avoids nesting register_lane's store lock.
    # Keep selection, branch switch and registration in one critical section.
    with _slot_lock("acquire"):
        path = _claim_slot(branch, base, reset_branch)
    return _warm_slot(path, no_warm)


def _continuation_slot(infos, branch):
    """(path, create) when `branch` is already checked out in a pool slot: that slot is reused when clean and unclaimed (its warm tree
    is this lane's); a claimed or dirty one is refused by name. git cannot check one branch out in two worktrees, so picking another
    slot used to fail with 'already checked out'. None when no slot holds the branch."""
    for i in infos:
        if i["exists"] and i.get("branch") == branch:
            if i["claimed"]:
                sys.exit(f"acquire: {branch} is checked out in {i['path']}, which another lane claims (`lane_slot.py status`)")
            if not i["clean"]:
                sys.exit(f"acquire: {branch} is checked out in {i['path']} with uncommitted changes; commit, or `release {i['path']} --discard`")
            return i["path"], False
    return None


def _pid_alive(pid):
    return slot_lock.pid_alive(int(pid))   # one liveness probe (OpenProcess + exit code on Windows) for every slot guard


def running_lane_slots(running_dir=None, alive=_pid_alive):
    """{slot dir name (lower case): branch} named by a queue/running brief whose lane is live (its `pid:` alive, or no pid recorded).
    12-17 11:36: lane 202 was dispatched into mc2-slot03 at 11:33, the slot read unclaimed 3 min later, and merge-1217-113612 took it:
    its build waited 12 min on the lane's tree lock (ninja 905 s), contracts timed out, and the merge reset the live lane's worktree."""
    d = Path(running_dir or RUNNING_BRIEFS)
    out = {}
    try:
        files = list(d.glob("*.md")) if d.is_dir() else []
    except OSError:
        return out
    for f in files:
        try:
            text = f.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        slot = re.search(r"^slot:[ \t]*(\S+)", text, re.M)
        if not slot:
            continue
        pid = re.search(r"^pid:[ \t]*(\d+)", text, re.M)
        if pid and not alive(int(pid.group(1))):
            continue
        branch = re.search(r"^branch:[ \t]*(\S+)", text, re.M)
        out[Path(slot.group(1)).name.lower()] = branch.group(1) if branch else ""
    return out


def live_lane_map(paths=None):
    """{slot dir name (lower case): owner branch} for every slot a live lane owns (scripts/slot_lock.py: lock record or queue/running brief)."""
    out = {}
    for p in paths or SLOT_PATHS:
        owner = slot_lock.lane_owner(p)
        if owner:
            out[Path(p).name.lower()] = owner["branch"]
    return out


def guard_running(infos, branch, running=None):
    """infos with every slot a live running lane names marked claimed, unless it is `branch`'s own lane (a re-acquire of its slot).
    branch None (status/refresh): every lane-owned slot is claimed."""
    running = live_lane_map([i["path"] for i in infos]) if running is None else running
    return [dict(i, claimed=True) if running.get(Path(i["path"]).name.lower(), branch) != branch else i for i in infos]


def guard_designation(infos, branch):
    """infos with every slot `branch` may not use marked claimed: a merge window only in slot_lock.MERGE_SLOTS, a lane never there."""
    return [i if slot_lock.slot_allowed(i["path"], branch) else dict(i, claimed=True) for i in infos]


def _vacate_merge_slot(infos, branch):
    """A lane branch left checked out in a free merge slot (merges used to borrow lane slots and vice versa): detach it there so the lane gets
    a lane slot (git cannot check one branch out in two worktrees). A claimed, dirty or lane-owned merge slot is left alone."""
    if slot_lock.is_merge_branch(branch):
        return
    for i in infos:
        if i["exists"] and i.get("branch") == branch and slot_lock.is_merge_slot(i["path"]) and i["clean"] and not i["claimed"] \
                and slot_lock.lane_owner(i["path"]) is None:
            rc, _, err = git(i["path"], "switch", "--detach", integration(i["path"]))
            if rc:
                sys.exit(f"acquire: {branch} sits in merge slot {i['path']} and detaching it failed: {err}")
            print(f"[lane_slot] {branch} was checked out in merge slot {i['path']}: detached there; the lane gets a lane slot")
            i["branch"] = ""


def _claim_slot(branch, base, reset_branch):
    strip_stale_excludes()
    claimed = claimed_worktrees()
    infos = [slot_info(p, claimed) for p in SLOT_PATHS]
    _vacate_merge_slot(infos, branch)
    infos = guard_designation(guard_running(infos, branch), branch)
    picked = _continuation_slot(infos, branch) or pick_slot(infos)
    if not picked:
        kind = ("merge slots " + ",".join(slot_lock.MERGE_SLOTS)) if slot_lock.is_merge_branch(branch) else "lane slots"
        sys.exit(f"acquire: all {kind} are busy (dirty, claimed, unmerged or lane-owned); a merge never borrows a lane slot; run `lane_slot.py status`")
    path, create = picked
    slot_lock.designation_check(path, branch, "acquire")   # hard refusals (alarm slot_override_refused) before any git call touches the tree
    slot_lock.check(path, branch, "acquire")
    switch_args, start = branch_plan(branch, base, reset_branch)
    warning = base_warning(base)
    if warning:
        print("[lane_slot] " + warning, file=sys.stderr)
    if create:
        rc, _, err = git(MAIN_ROOT, "worktree", "add", "--detach", path, start)
        if rc:
            sys.exit("acquire: worktree add failed: " + err)
    rc, _, err = git(path, *switch_args)
    if rc:
        sys.exit(f"acquire: git {' '.join(switch_args)} failed: " + err)
    print(f"[lane_slot] {branch} HEAD {git(path, 'rev-parse', 'HEAD')[1]}")
    slot_lock.write(path, "merge" if slot_lock.is_merge_branch(branch) else "lane", branch, pid="starting")   # dispatch adds brief + pid
    try:
        from pathlib import Path  # noqa: PLC0415
        import lane_registry  # noqa: PLC0415
        lane_registry.register_lane(Path(MAIN_ROOT), branch, worktree=path, deploy_lane=slot_install(path))
    except Exception as e:  # noqa: BLE001
        sys.exit(f"acquire: lane registration failed: {e}; the slot is unclaimed, so another acquire could take it. "
                 f"Fix the registry and re-run `acquire --branch {branch}`")
    return path


def _warm_slot(path, no_warm):
    print(f"[lane_slot] install {slot_install(path)} (deploy with --allow-new-target)")
    if re.fullmatch(r"mc2-slot\d\d", os.path.basename(norm(path))):
        import scratch_reap  # noqa: PLC0415
        # Only the G: root is printed: lanes never write to E: (the legacy E: root is reaped, never handed out).
        scratch = scratch_reap.ensure_slot_scratch(os.path.basename(norm(path)))[0]
        os.environ["MC2_LANE_SCRATCH"] = scratch
        print(f"[lane_slot] scratch (ALL lane scratch goes here; no new top-level scratch dirs on any drive; never E:): {scratch}")
        print(f"export MC2_LANE_SCRATCH={scratch}")
    # Warm the slot's own tree at the branch tip (no --base: that would detach the branch we just created). The warm build holds
    # the tree's build lock (scripts/ninja_build.py), so the lane's own build waits for it; its PID is recorded in <tree>/warm.pid.
    if no_warm:
        print("[lane_slot] --no-warm: no background build started")
    else:
        _start_warm(path)
    print(path)
    return path


UNIT_TREE = "build-cc-tests"   # the doctest tree `pc_run unit` / build_contract_harnesses --compile-cache builds (never pruned; cold it costs ~25 min)


def unit_warm_argv(path, jobs=None):
    """argv of the build-only unit-tree warm (no --run: it builds mc2_tests and stops)."""
    import pc_profile  # noqa: PLC0415
    return [sys.executable, f"{path}/tools/build_contract_harnesses.py", "--unit", "--unit-only", "--compile-cache", f"-j{jobs or pc_profile.jobs()}"]


def _start_unit_warm(path, popen=subprocess.Popen):
    """Detached, below-normal incremental build of the slot's unit tree at its HEAD, so a lane's first `unit` row does not compile mc2_tests
    cold (lowest pool class via _MC2_WARM_BUILD). Log: <path>/build-cc-tests/warm-unit.log. Skipped when the tree does not exist yet: a
    never-built tree is one lane's own first build, not a refresh. Returns the pid or None."""
    tree = Path(path, UNIT_TREE)
    if not (tree / "CMakeCache.txt").is_file():
        return None
    flags = 0x00000008 | 0x00000200 | 0x00004000   # DETACHED_PROCESS | NEW_PROCESS_GROUP | BELOW_NORMAL_PRIORITY_CLASS
    with open(tree / "warm-unit.log", "w") as out:
        # background-launch: allow detached console build (ninja), not the game; DETACHED_PROCESS is in `flags`
        child = popen(unit_warm_argv(path), cwd=path, env=dict(os.environ, _MC2_WARM_BUILD="1"), stdin=subprocess.DEVNULL, stdout=out,
                      stderr=subprocess.STDOUT, creationflags=flags if os.name == "nt" else 0)
    print(f"[lane_slot] unit-tree warm: pid {child.pid}; log {tree / 'warm-unit.log'}")
    return child.pid


def _start_warm(path, base=None, unit=True):
    """Start the background incremental build of the slot's tree at its current HEAD (pid in <tree>/warm.pid), or at `base` (ninja_build takes the
    tree lock, then detaches the clean slot there), then the unit tree's. A failed unit warm never blocks acquire/release."""
    try:
        _start_warm_ninja(path, base)
    finally:
        if unit and not base:
            try:
                _start_unit_warm(path)
            except Exception as e:  # noqa: BLE001
                print(f"[lane_slot] WARNING: unit-tree warm not started: {e}", file=sys.stderr)


def _start_warm_ninja(path, base=None):
    r = subprocess.run([sys.executable, f"{path}/scripts/ninja_build.py", "--warm", *(["--base", base] if base else [])], cwd=path,
                       stdin=subprocess.DEVNULL, capture_output=True, text=True, **console_child.child_kwargs(redirected=True))
    sys.stdout.write(r.stdout)
    m = re.search(r"warm: pid (\d+) building (\S+)", r.stdout)
    if m:
        with open(f"{path}/{m.group(2)}/warm.pid", "w") as f:
            f.write(m.group(1) + "\n")
    else:
        print("[lane_slot] WARNING: warm build did not report a pid: " + (r.stderr.strip() or r.stdout.strip()), file=sys.stderr)


def slot_install(path):
    """The PC install belongs to the fixed slot, across branch changes."""
    number = next((n for n, p in enumerate(SLOT_PATHS, 1) if norm(p) == norm(path)), None)
    if number is None:
        number = int(os.path.basename(norm(path)).removeprefix("mc2-slot"))
    return f"{LANE_INSTALLS}/pc-lane-{number:02d}"


def install_dirs(branch):
    """Lane installs owned by this branch: <root>/<branch> and <root>/<last component> under each install root (A: lane, F: legacy)."""
    out = []
    for name in dict.fromkeys([branch, branch.rsplit("/", 1)[-1], branch.replace("/", "-")]):   # claude-<x>: flattened install names (12-17)
        if name and not name.startswith(PROTECTED) and ".." not in name:
            out.extend(f"{root}/{name}" for root in install_roots())
    return out


def slot_path(arg):
    """A slot short name (slot03, mc2-slot03, 3) or a path -> the full slot path; anything else is returned normalised."""
    arg = arg.replace("\\", "/").rstrip("/")
    m = re.fullmatch(r"(?:mc2-)?(?:slot)?0*(\d{1,2})", arg, re.I)
    if m and int(m.group(1)) >= 1:
        return f"A:/Games/mc2-slot{int(m.group(1)):02d}"
    return arg


def registered_worktrees():
    rc, listing, err = git(MAIN_ROOT, "worktree", "list", "--porcelain")
    if rc == TIMED_OUT:
        print(f"[lane_slot] WARNING: {err}; using the slot directories on disk", file=sys.stderr)
        return glob.glob("A:/Games/mc2-slot[0-9][0-9]")
    if rc:
        sys.exit("lane_slot: cannot list worktrees: " + err)
    return [line[9:] for line in listing.splitlines() if line.startswith("worktree ")]


def known_slots():
    """Active pool plus surviving/registered retiring worktrees; never used for allocation."""
    candidates = glob.glob("A:/Games/mc2-slot[0-9][0-9]")
    candidates += registered_worktrees()
    return sorted(set(SLOT_PATHS) | set(RETIRING_SLOTS) | {slot_path(os.path.basename(norm(p))) for p in candidates
                                   if re.fullmatch(r"a:/games/mc2-slot\d{2}", norm(p))})


def retire(path):
    path = slot_path(path)
    if norm(path) in {norm(p) for p in SLOT_PATHS} or path not in known_slots():
        sys.exit(f"retire: {path} is not a retiring slot")
    # Unlike status/acquire, destructive retirement must fail closed on registry errors or stale claims.
    import lane_registry
    try:
        lanes = lane_registry.list_lanes(Path(MAIN_ROOT))["lanes"]
    except Exception as e:
        sys.exit(f"retire: cannot check claims: {e}")
    if any(norm(e.get("worktree") or "") == norm(path) for e in lanes):
        sys.exit(f"retire: {path} is claimed")
    slot_lock.check(path, None, "retire")
    from build_tokens import _lock_file
    from proc import pid_alive
    for tree in Path(path).glob("build*"):
        pid = tree / "warm.pid"
        if pid.is_file() and pid_alive(int(pid.read_text().strip())):
            sys.exit(f"retire: {tree} warm build is live")
        log = tree / "warm.log"
        if os.name == "nt" and log.is_file():
            import ctypes
            kernel = ctypes.WinDLL("kernel32", use_last_error=True)
            kernel.CreateFileW.restype = ctypes.c_void_p
            handle = kernel.CreateFileW(str(log), 0x80000000, 0, None, 3, 0, None)
            if handle == ctypes.c_void_p(-1).value:
                sys.exit(f"retire: {log} is live or unreadable")
            kernel.CloseHandle.argtypes = [ctypes.c_void_p]
            kernel.CloseHandle(handle)
        lock = tree / ".build.lock"
        if lock.is_file():
            probe = _lock_file(lock)
            if probe is None:
                sys.exit(f"retire: {tree} ninja lock is live")
            probe.close()
    rc, dirty, err = git(path, "status", "--porcelain", "--untracked-files=all")
    if rc or dirty:
        sys.exit(f"retire: {path} is dirty or unreadable: {err}")
    rc, _, _ = git(path, "symbolic-ref", "--quiet", "HEAD")
    if rc != 1:
        sys.exit(f"retire: {path} must be detached")
    if git(path, "merge-base", "--is-ancestor", "HEAD", integration(path))[0]:
        sys.exit(f"retire: {path} HEAD is not contained in {integration(path)}")
    rc, _, err = git(MAIN_ROOT, "worktree", "remove", "--force", path)
    if rc:
        sys.exit("retire: worktree remove failed: " + err)
    rc, _, err = git(MAIN_ROOT, "worktree", "prune")
    if rc:
        sys.exit("retire: worktree prune failed: " + err)
    print(f"retired {path}")


def _only_own_mods(path):
    """True when an install's only protected-named child is its own mods/ folder and no install (mc2.exe) hides below it."""
    path = Path(path)
    if not (path / "data").is_dir():
        return False
    for c in path.iterdir():
        if c.is_dir() and is_protected_install(c.name) and c.name.lower() != "mods":
            return False
    return not any((g / "mc2.exe").exists() for g in (path / "mods").glob("*") if g.is_dir())


def reap_branch_installs(branch, inventory=None):
    """Lane end (12-17, owner F:/A: floor): delete the branch-named installs pc_run/deploy made for this lane (install_dirs(branch) on both
    roots; ~12-20 GB each). Kept, with the reason printed: protected names, slot/pool installs (reused across lanes, SSD-wear rule), a tree
    holding junctions/symlinks, crash evidence (left for gc, which archives it), or one a live process uses. -> list of deleted paths."""
    deleted = []
    if not branch or branch == NIFTY:
        return deleted
    for d in install_dirs(branch):
        path = Path(d)
        if not path.is_dir():
            continue
        root = next(r for r in install_roots() if d.startswith(r + "/"))
        why = ("protected name" if is_protected_install(path.name) else gc_target_unsafe(d, root))
        if why == "contains a protected-named directory" and _only_own_mods(path):
            why = ""   # every deployed install has its own mods/ folder; that is not a protected install inside it
        if not why:
            _newest, _private, linked = install_gc.tree_stats(path)
            if linked:
                why = "holds a junction or symlink"
        if not why and any(p.suffix.lower() in (".dmp", ".mdmp") or p.name.lower() == "crashes" for p in path.rglob("*")):
            why = "crash evidence (lane_slot gc archives it)"
        if not why:
            try:
                inv = install_gc.process_inventory() if inventory is None else inventory
                live = install_gc.holders(path, inv)
                why = f"in use by pid {','.join(map(str, live[:5]))}" if live else ""
            except install_gc.InventoryUnavailable as exc:
                why = f"process list unavailable ({exc})"
        if why:
            print(f"[lane_slot] lane-end install kept {d}: {why}")
            continue
        shutil.rmtree(path, ignore_errors=True)
        if path.exists():
            print(f"[lane_slot] lane-end install {d} only partly deleted; gc finishes it")
            continue
        deleted.append(d)
        print(f"[lane_slot] lane-end install deleted {d}")
    if deleted:
        seed_restamp.restamp()   # as in gc: without it the next lane read the whole seed again (its files lost a link, so their ChangeTime moved)
    return deleted


def release(path, discard=False, warm=False):
    path = slot_path(path)
    if norm(path) not in {norm(p) for p in known_slots()}:
        sys.exit(f"release: {path} is not a slot")
    # State read, ownership check, discard, detach, claim drop, reap and prune are one critical section with acquire() (Astra #104: an acquire
    # between a check made outside the lock and the detach lost its claim); the warm build is outside it. The first check refuses a known
    # owner before any git call; the one inside the lock is the authoritative one.
    slot_lock.check(path, None, "release" + (" --discard" if discard else ""))
    with _slot_lock("release"):
        info = slot_info(path, set())
        if not info["exists"]:
            sys.exit(f"release: {path} does not exist")
        slot_lock.check(path, None, "release" + (" --discard" if discard else ""))   # 12-17 11:56: a live lane's slot was released under it
        if not info["clean"]:
            if not discard:
                sys.exit(f"release: {path} has uncommitted changes; commit them, or pass --discard to archive the diff under {STRAY_DIR} and drop them")
            print(f"[lane_slot] discarded uncommitted changes, diff saved to {discard_dirty(path)}")
        target = integration(path)
        rc, _, err = git(path, "switch", "--detach", target)
        if rc:
            sys.exit(f"release: detach at {target} failed: " + err)
        dropped = drop_claims(path)
        slot_lock.clear(path)
        print(f"released {path} (was {info['branch']}); registry claims dropped: {dropped or 'none'}; slot install and build tree kept")
        try:
            if os.environ.get("MC2_LANE_END_REAP", "1") != "0":   # test conftests set 0: a fixture release never reaches a real install
                reap_branch_installs(info["branch"])
        except Exception as e:  # noqa: BLE001 -- a failed install reap never blocks a release; gc retries by TTL
            print(f"[lane_slot] WARNING: lane-end install reap failed: {e}", file=sys.stderr)
        if re.fullmatch(r"mc2-slot\d\d", os.path.basename(norm(path))):  # the lane's own recorded wait/poll helpers end before its scratch goes
            try:
                import lane_bg  # noqa: PLC0415
                for pid, label, verdict in lane_bg.reap(os.path.basename(norm(path))):
                    print(f"[lane_slot] background helper pid {pid} {label}: {verdict}")
            except Exception as e:  # noqa: BLE001 -- a failed helper reap never blocks a release
                print(f"[lane_slot] WARNING: background helper reap failed: {e}", file=sys.stderr)
        if re.fullmatch(r"mc2-slot\d\d", os.path.basename(norm(path))):  # the slot's own scratch roots go with the release
            try:
                import scratch_reap  # noqa: PLC0415
                scratch_reap.reap_slot(os.path.basename(norm(path)), apply=True, released=True, size=False)
            except Exception as e:  # noqa: BLE001 -- a failed reap never blocks a release
                print(f"[lane_slot] WARNING: scratch reap failed: {e}", file=sys.stderr)
            try:
                pruned = prune_slot_tree(path)
                print(f"[lane_slot] pruned from the slot tree: {', '.join(pruned) or 'nothing'}")
            except Exception as e:  # noqa: BLE001 -- a failed prune never blocks a release
                print(f"[lane_slot] WARNING: slot tree prune failed: {e}", file=sys.stderr)
    if warm and norm(path) in {norm(p) for p in SLOT_PATHS} and host_busy():
        print("[lane_slot] host is building (ninja/cl/link running): no warm build started; the next acquire or build warms this tree")
    elif warm and norm(path) in {norm(p) for p in SLOT_PATHS}:
        try:
            _start_warm(path)
        except Exception as e:  # noqa: BLE001 -- a failed warm never blocks a release
            print(f"[lane_slot] WARNING: warm build not started: {e}", file=sys.stderr)
    return []


def refresh_free(target=None, limit=3, root=None):
    """Keep idle slots warm AT origin/main (review merge-and-lane-speed-1216 S9/S11): after a main push every free (clean, unclaimed, merged)
    pool slot is detached at the new tip and its build64-ninja and unit trees are warmed (lowest pool class, behind every lane build), so the
    next lane's first build is incremental from main, not from whatever the previous lane left. No per-slot copies (SSD-wear rule): each warm
    is the slot's OWN tree plus the shared sccache. Never touches a claimed or dirty slot. Returns the slot paths refreshed (at most `limit`)."""
    root = root or MAIN_ROOT
    tip = target or integration(root)
    rc, sha, _ = git(root, "rev-parse", "--verify", "-q", tip + "^{commit}")
    if rc:
        print(f"[lane_slot] refresh-free: {tip} does not resolve; nothing refreshed")
        return []
    claimed = claimed_worktrees()
    done = []
    for path in SLOT_PATHS:
        if len(done) >= limit:
            break
        try:
            info = slot_info(path, claimed)
        except BrokenSlot:
            continue
        if not is_free(info) or slot_lock.lane_owner(path) is not None:
            continue
        with _slot_lock("refresh"):   # acquire() takes the same lock: a slot handed to a lane meanwhile is not switched
            if not is_free(slot_info(path, claimed_worktrees())) or slot_lock.lane_owner(path) is not None:
                continue
            rc, head, _ = git(path, "rev-parse", "HEAD")
            if rc == 0 and head == sha:
                _start_warm(path)    # already at the tip: only top up the trees (an up-to-date tree is a few-second no-op); not counted against `limit`
                continue
            try:
                _start_warm(path, base=sha)
            except SystemExit as e:   # ninja_build.py refused (host busy / tree locked): leave the slot as it is
                print(f"[lane_slot] refresh-free: {path} left at {head[:10]}: {e}", file=sys.stderr)
                continue
        _start_unit_warm(path)
        done.append(path)
    print(f"[lane_slot] refresh-free: {len(done)} free slot(s) at {sha[:10]}: {', '.join(os.path.basename(norm(p)) for p in done) or 'none'}")
    return done


def gc(hours=install_gc.LANE_TTL_H, dry_run=False):
    """Collect only unclaimed branch installs / slot scratch; registry failures abort before deletion.
    TTL: transient installs (detached-*, merge-*, *-abbefore, A/B arms, *.partial-*) 2 h, other released lane installs `hours` (6 h);
    never a protected install, a claimed slot's install or an install a live process uses. dry_run prints what would go and GB, deletes nothing."""
    if hours < 0:
        sys.exit("gc: --hours must be non-negative")
    import lane_registry  # noqa: PLC0415
    store = lane_registry.store_path(Path(MAIN_ROOT))

    def read_entries():
        # list_lanes treats unreadable/corrupt data as empty, which is unsafe for GC.
        try:
            data = json.loads(store.read_text(encoding="utf-8"))
        except (OSError, ValueError) as e:
            sys.exit(f"gc: registry unreadable or corrupt ({e}); nothing deleted")
        if not isinstance(data, dict) or not isinstance(data.get("lanes"), dict):
            sys.exit("gc: invalid registry; nothing deleted")
        return list(data["lanes"].values())

    def reserve(d, branch, root):
        """Short critical section per victim: re-read the registry, re-check the claim, and atomically rename the tree to <name>.gc-deleting-<ns>.
        Returns the renamed path (the caller deletes it OUTSIDE the lock) or None to keep it. A claim made after the plan phase wins."""
        with lane_registry._lock(store):
            held2, names2, protected2 = _protection(read_entries())
            base = os.path.basename(d)
            nd = norm(d)   # Astra #105: a protected path nested under the victim (a deploy registered after planning) keeps it too
            if any(p == nd or p.startswith(nd + "/") or nd.startswith(p + "/") for p in protected2) or (root in install_roots() and branch in names2):
                return None
            if root in scratches() and any(base.startswith(os.path.basename(h) + "-") for h in held2):
                return None
            target = f"{d}.gc-deleting-{time.time_ns()}"
            try:
                os.rename(d, target)
            except OSError as exc:   # open handle / race: keep it, a later gc retries
                print(f"[lane_slot] gc keep {d} (cannot reserve: {exc})")
                return None
            return Path(target)

    # The registry lock is held only to snapshot the claims (and, per victim, to reserve it): a long directory delete never blocks status/release/acquire.
    with lane_registry._lock(store):
        entries = read_entries()
    return _gc(entries, hours, dry_run, reserve=reserve)


RUNNING_BRIEFS = os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops") + "/queue/running"   # drive-path: ok


def running_lane_branches(running_dir=None):
    """Branches of every brief in queue/running (a live lane, even one on a pool worktree with no registry claim; 12-17 lane 182's install was a
    gc victim). An unreadable brief protects nothing extra, but a running dir that exists and cannot be listed aborts gc (fail closed)."""
    d = Path(running_dir or RUNNING_BRIEFS)
    if not d.is_dir():
        return set()
    try:
        files = list(d.glob("*.md"))
    except OSError as e:
        sys.exit(f"gc: cannot list {d} ({e}); nothing deleted")
    out = set()
    for f in files:
        try:
            m = re.search(r"^branch:\s*(\S+)", f.read_text(encoding="utf-8", errors="replace"), re.M)
        except OSError:
            continue
        if m:
            out.add(m.group(1))
    return out


def _protection(entries):
    """(held worktrees, protected lane/branch names, protected install paths) for a registry snapshot."""
    held = {norm(e.get("worktree", "")) for e in entries}
    names = {NIFTY} | {e.get("name", "") for e in entries} | {e.get("deploy_lane") or "" for e in entries} | running_lane_branches()
    for p in held:
        slot = re.fullmatch(r"mc2-slot(\d+)", os.path.basename(p))
        if slot:
            number = int(slot.group(1))
            names.update((f"slot{number:02d}", f"mc2-slot{number:02d}", f"lane{number}", f"lane{number:02d}"))
        if os.path.isdir(p):
            names.add(git(p, "symbolic-ref", "--short", "-q", "HEAD")[1])
    protected_paths = {norm(d) for name in names for d in install_dirs(name)}
    protected_paths.update(norm(f"{root}/{os.path.basename(slot_install(p))}") for p in SLOT_PATHS if norm(p) in held for root in install_roots())
    protected_paths.update(norm(f"{root}/{place}{second}") for place in map(place_of_tree, held) if place for root in install_roots() for second in ("", "-b"))
    # A registered absolute deploy path (possibly nested, e.g. <installs>/cx/live) is protected as written; gc_target_unsafe then keeps its parents.
    protected_paths.update(norm(e["deploy_lane"]) for e in entries if os.path.isabs(e.get("deploy_lane") or ""))
    return held, names, protected_paths


OWNER_PROTECTED_ROOTS = ("A:/Games/mc2-opengl", "A:/Games/test", "A:/backups", "A:/llm")   # never an ancestor-or-equal of a gc victim


def gc_target_unsafe(d, root, protected_paths=()):
    """Hard guard (hunt 090-01): a gc victim must be a STRICT descendant of its gc root and must never be a parent of
    (or contain) a protected install, an owner path or any protected-named directory. Returns a reason string or ''."""
    nd, nroot = norm(os.path.abspath(d)), norm(os.path.abspath(root))
    if nd == nroot or not nd.startswith(nroot + "/"):
        return "not strictly under gc root"
    if ".." in Path(d).parts:
        return "path traversal"
    for prot in list(protected_paths) + list(OWNER_PROTECTED_ROOTS):
        np_ = norm(os.path.abspath(prot))
        if np_ == nd or np_.startswith(nd + "/") or nd.startswith(np_ + "/"):
            return f"is or contains protected path {prot}"
    try:
        for parent, dirs, _ in os.walk(d, followlinks=False):
            if len(Path(parent).relative_to(d).parts) >= 2:
                dirs[:] = []
                continue
            if any(is_protected_install(n) for n in dirs):
                return "contains a protected-named directory"
    except OSError as exc:
        return f"cannot scan: {exc}"
    return ""


def _gc(entries, hours, dry_run=False, inventory=None, reserve=None):
    """reserve(d, branch, root) -> renamed Path | None: when given, each victim is claimed (renamed) under a short lock and deleted outside it."""
    held, names, protected_paths = _protection(entries)
    rc, refs, err = git(MAIN_ROOT, "for-each-ref", "--format=%(refname:short)", "refs/heads/claude/")
    if rc:
        sys.exit("gc: cannot enumerate branches: " + err)
    candidates = {}
    # One call answers "merged?" for all of them. One merge-base per branch was 1839 process starts and 88 s per pass (12-22, same 414 branches);
    # ClaudeWatch's service runs this copy and starts no sweep and no dispatcher pass meanwhile.
    done = set(git(MAIN_ROOT, "for-each-ref", "--merged", integration(), "--format=%(refname:short)", "refs/heads/claude/")[1].splitlines())
    for branch in refs.splitlines():
        if branch == NIFTY or branch in names:
            continue
        for d in install_dirs(branch):
            candidates[d] = (branch, branch in done, next(r for r in install_roots() if d.startswith(r + "/")))
    # Orphaned branch installs still age out after the branch ref has been removed.
    for iroot in install_roots():
        if not os.path.isdir(iroot):
            continue
        for path in Path(iroot).iterdir():
            paths = path.iterdir() if path.name == "claude" and path.is_dir() else [path]
            for install in paths:
                branch = install.relative_to(iroot).as_posix()
                candidates.setdefault(str(install), (branch, False, iroot))
    for slot in SLOT_PATHS:
        if norm(slot) in held:
            continue
        info = slot_info(slot, held)
        branch = info["branch"] or os.path.basename(slot)
        if branch in names:
            continue
        for scratch in scratches():
            for d in glob.glob(f"{scratch}/{os.path.basename(slot)}-*"):
                # A detached slot no longer identifies the scratch's branch: age/disk policy only.
                candidates[d] = (branch, bool(info["branch"]) and info["merged"], scratch)
    deleted = []
    freed = 0
    inv = inventory   # process list, read once per run; unreadable = every install counts as in use (fail closed)
    for d, (branch, merged, root) in candidates.items():
        path = Path(d)
        if not path.is_dir() or norm(d) in protected_paths:
            continue
        if root in install_roots() and is_protected_install(path.name):
            continue
        why = gc_target_unsafe(d, root, protected_paths)
        if why == "contains a protected-named directory" and root in install_roots() and _only_own_mods(path):
            why = ""   # 12-17: an install's own mods/ folder kept every deployed lane install alive forever (A: and F: filled)
        if why:
            print(f"[lane_slot] gc keep {d} (hard guard: {why})")
            continue
        relative = path.relative_to(Path(root))
        resolved_relative = path.resolve().relative_to(Path(root).resolve())
        if any(part.lower().startswith(PROTECTED) for part in relative.parts + resolved_relative.parts):
            continue
        # Validate the absolute target and all descendants before moving/deleting anything (one scandir pass: fast on a 40k-file install).
        newest, private, linked = install_gc.tree_stats(path)
        if linked:
            print(f"[lane_slot] gc skipped linked tree: {path}")
            continue
        free_gb = shutil.disk_usage(root).free / 2**30
        low_disk = free_gb < gc_floor(root)   # brief 190: A: at its 40 GiB acquire floor is low-disk too (was a flat 30 everywhere)
        ttl = install_gc.ttl_hours(path.name, hours) if root in install_roots() else hours
        aged = time.time() - newest >= ttl * 3600
        if re.fullmatch(r"pc-lane-\d{2}", path.name) and norm(root) == norm(LANE_INSTALLS):   # on an old root nobody reuses it: it ages out like any other
            # retained slot installs: under hard pressure (<30 GB) as before; also when G: < 80 GB and idle for the lane TTL
            if not (low_disk or (free_gb < install_gc.PRESSURE_FREE_GB and aged)):
                continue
        elif ".gc-deleting-" in path.name:
            pass   # reserved by an earlier gc run that was interrupted mid-delete: finish it
        elif not (merged or aged or low_disk):
            continue
        if root in install_roots():
            if inv is None:
                try:
                    inv = install_gc.process_inventory()
                except install_gc.InventoryUnavailable as exc:
                    print(f"[lane_slot] gc: process list unavailable ({exc}); no install deleted", file=sys.stderr)
                    inv = False
            live = [] if inv is False else install_gc.holders(path, inv)
            if inv is False or live:
                print(f"[lane_slot] gc keep {d} ({'process list unavailable' if inv is False else 'in use by pid ' + ','.join(map(str, live[:5]))})")
                continue
        if dry_run:
            freed += private
            deleted.append(d)
            print(f"[lane_slot] gc WOULD delete {d}  {install_gc.gb(private)}  idle {(time.time() - newest) / 3600:.1f} h  ttl {ttl:g} h")
            continue
        orig = None
        if reserve is not None and ".gc-deleting-" not in path.name:
            orig = path
            path = reserve(d, branch, root)
            if path is None:
                continue
        try:
            tree = [path]
            for parent, dirs, files in os.walk(path, followlinks=False):
                tree.extend(Path(parent) / n for n in dirs + files)
            evidence = [p for p in tree if p.is_file() and
                        (any("crash" in part.lower() for part in p.relative_to(path).parts)
                         or p.suffix.lower() in (".dmp", ".mdmp", ".wer", ".pdb"))]
            keep_ev = set(map(str, _pdbs_only_with_dump(evidence)))
            evidence = [p for p in evidence if str(p) in keep_ev]
            if evidence:
                archive = Path(CRASH_ARCHIVE) / branch / "crashes" / (path.name + "-" + str(time.time_ns()))
                for p in evidence:
                    dst = archive / p.relative_to(path)
                    dst.parent.mkdir(parents=True, exist_ok=True)
                    try:
                        shutil.move(str(p), str(dst))
                    except FileNotFoundError:
                        if p.exists():
                            raise  # destination failure: preserve the install and its evidence
                        print(f"[lane_slot] gc evidence disappeared: {p}")
        except BaseException:
            if orig is not None and not orig.exists():
                try:
                    os.rename(path, orig)   # archive failed: hand the install back under its own name
                except OSError:
                    pass
            raise
        shutil.rmtree(path)
        freed += private
        deleted.append(d)
        print(f"[lane_slot] gc deleted {d} ({install_gc.gb(private)}); crash evidence archived first")
    print(f"[lane_slot] gc {'would free' if dry_run else 'freed'} {freed / 2**30:.2f} GB in {len(deleted)} dirs")
    if deleted and not dry_run:
        seed_restamp.restamp()  # deleted installs were hardlinked to the lean seed: re-stamp its receipts, never re-hash 18 GB
    return deleted


def _registry_claims_bounded(seconds):
    """claims() with a time budget: the registry read once took 7 s; on overrun nothing is treated as claimed (said on stderr)."""
    from concurrent.futures import ThreadPoolExecutor, TimeoutError as FutureTimeout  # noqa: PLC0415
    ex = ThreadPoolExecutor(max_workers=1)
    try:
        return ex.submit(claims).result(timeout=seconds)
    except FutureTimeout:
        print(f"[lane_slot] WARNING: lane registry read exceeded {seconds}s; claims not shown", file=sys.stderr)
        return {}
    finally:
        ex.shutdown(wait=False, cancel_futures=True)


def _status_info(path, held):
    try:
        return slot_info(path, set(held))
    except BrokenSlot as error:
        return error


def status():
    global GIT_TIMEOUT, GIT_CREATIONFLAGS
    saved = GIT_TIMEOUT, GIT_CREATIONFLAGS
    try:
        _status()
    finally:
        GIT_TIMEOUT, GIT_CREATIONFLAGS = saved
        _INTEGRATION_CACHE.clear()


def _status():
    global GIT_TIMEOUT, GIT_CREATIONFLAGS
    GIT_CREATIONFLAGS = 0x20 if os.name == "nt" else 0
    GIT_TIMEOUT = STATUS_GIT_TIMEOUT   # every git call below is bounded; a wedged slot shows as BROKEN/not-free, never hangs the tool
    from concurrent.futures import ThreadPoolExecutor  # noqa: PLC0415
    strip_stale_excludes()
    held = _registry_claims_bounded(8)
    _INTEGRATION_CACHE[:] = [integration(MAIN_ROOT)]
    print(f"integration ref: {integration()} (merged = ancestor of it)")
    print(f"{'slot':<8}{'branch':<44}{'clean':<7}{'claimed':<9}{'merged':<7}{'free':<6}claim")
    slots = known_slots()
    with ThreadPoolExecutor(max_workers=8) as ex:
        infos = list(ex.map(lambda p: _status_info(p, held), slots))
    try:   # a slot a live lane owns never reads free (12-17: slot03 read free 3 min after lane 202 was dispatched there)
        owned = live_lane_map(slots)
        infos = [i if isinstance(i, BrokenSlot) or Path(p).name.lower() not in owned else dict(i, claimed=True) for p, i in zip(slots, infos)]
    except Exception as e:  # noqa: BLE001 -- status is read-only; acquire/release still refuse on the lock
        print(f"[lane_slot] WARNING: slot lock read failed: {e}", file=sys.stderr)
    for p, i in zip(slots, infos):
        if isinstance(i, BrokenSlot):
            print(f"BROKEN  {i}")
            continue
        retiring = p not in SLOT_PATHS
        if not i["exists"]:
            print(f"{os.path.basename(p)[-6:]:<8}" + ("gone" if retiring else "(not created)"))
            continue
        who = held.get(norm(p))
        claim = f"{who[0]} ({fmt_age(who[1])})" if who else ""
        if not retiring:
            stale, why = slot_stale(i, who[1] if who else None, slot_idle_secs(p), warm_build_live(p))
            if stale:
                claim = (claim + " " if claim else "") + why   # a suffix: the fixed columns (free = ln[75:81]) that watchdog.collect_slots parses do not move
        label = 'RETIRING ' + (i['branch'] or '(detached)') if retiring else (i['branch'] or '(detached)')
        print(f"{os.path.basename(p)[-6:]:<8}{label:<44}{str(i['clean']):<7}{str(i['claimed']):<9}"
              f"{str(i['merged']):<7}{'yes' if not retiring and is_free(i) else 'no':<6}{claim}")


def doctor():
    for path in registered_worktrees():
        git_dir = Path(path) / ".git"
        if not git_dir.exists():
            continue
        rc, _, error = git(path, "rev-parse", "--verify", "HEAD^{commit}")
        if not rc:
            continue
        try:
            if git_dir.is_file():
                pointer = git_dir.read_text(encoding="utf-8").strip()
                if not pointer.startswith("gitdir: "):
                    raise ValueError("invalid gitdir pointer")
                git_dir = Path(path) / pointer.removeprefix("gitdir: ")
            entries = (git_dir / "logs" / "HEAD").read_bytes().splitlines()
            last = entries[-1].decode("utf-8", errors="replace") if entries else "(empty)"
        except (OSError, ValueError):
            last = "(unavailable)"
        print(f"BROKEN  {path}: {error}")
        print(f"        Last HEAD reflog entry: {last}")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("acquire")
    a.add_argument("--branch", required=True)
    a.add_argument("--base", default=None, help="start ref for a NEW branch (default nifty); for an existing branch it must equal its tip")
    a.add_argument("--reset-branch", action="store_true", help="allow --base to move an existing branch (discards its commits from the name)")
    a.add_argument("--no-warm", action="store_true", help="do not start the background warm build")
    r = sub.add_parser("release")
    r.add_argument("slot")
    r.add_argument("--discard", action="store_true", help="drop uncommitted changes after saving their diff to " + STRAY_DIR)
    r.add_argument("--no-warm", action="store_true", help="do not start the background warm build at the detached tip")
    f = sub.add_parser("refresh-free", help="detach every free pool slot at origin/main and warm its trees (run after each main push)")
    f.add_argument("--limit", type=int, default=3, help="refresh at most this many free slots per call")
    sub.add_parser("status")
    sub.add_parser("doctor", help="inspect broken slot refs and show the last HEAD reflog entry")
    t = sub.add_parser("retire", help="remove a free, detached retiring slot whose HEAD is contained in play")
    t.add_argument("slot")
    g = sub.add_parser("gc", help="delete unclaimed merged/aged installs and slot scratch, or reclaim below 30 GiB free")
    g.add_argument("--hours", type=float, default=install_gc.LANE_TTL_H, help="TTL for released lane installs (transient ones use min(2, hours))")
    g.add_argument("--dry-run", action="store_true", help="print what would be deleted and the GB; delete nothing")
    args = ap.parse_args(argv)
    if args.cmd in ("acquire", "release", "status", "retire", "gc", "refresh-free"):
        refresh_integration()   # CLI only: ancestry checks must see what was just pushed to origin/main
    if args.cmd == "acquire":
        acquire(args.branch, args.base, args.reset_branch, args.no_warm)
    elif args.cmd == "release":
        release(args.slot, args.discard, warm=not args.no_warm)
    elif args.cmd == "refresh-free":
        refresh_free(limit=args.limit)
    elif args.cmd == "gc":
        gc(args.hours, args.dry_run)
    elif args.cmd == "retire":
        retire(args.slot)
    elif args.cmd == "doctor":
        doctor()
    else:
        status()
    return 0


if __name__ == "__main__":
    sys.exit(main())

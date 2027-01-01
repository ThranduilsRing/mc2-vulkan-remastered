"""Shared PC write destinations (12-16 layout: the G: scratch SSD died).

FAST installs, scratch and the worktree pool on D: (870 EVO SSD); build-side caches on A: (SSD, next to the slot worktrees); BULK
(proofs, crash dumps) on the archive HDD under E:/mc2-live only. scripts/smoke_lib/drive_guard.py refuses G: without its SSD marker, E: for
FAST roots and network/huge drives for FAST roots. Env: MC2_WRITE_DRIVE moves the installs, MC2_SCRATCH_ROOT the scratch, MC2_BULK_ROOT the
BULK roots.

SCRATCH: this file is the ONE place that spells the scratch folder. Everything else (scripts/paths.py TMP, the TEMP lanes get from
console_child.scratch_env, the worktree pool, job files, dispatch logs, the orch bundle) reads it here; `tools/new_drive_paths.py --check`
refuses a hand-written one. 12-21: it moved to A:/mc2-tmp because Windows Defender excludes that folder by its real path. 12-22: back to
D:/mc2-tmp (owner 13:21 "Just move the folders"): drive A: was 98 % busy at the median (every slot, build and game), D: 0.1 %."""
import os
import re
import sys
from pathlib import Path

WRITE_DRIVE = (os.environ.get("MC2_WRITE_DRIVE") or "D:").rstrip("/\\")  # drive-path: ok PC FAST root (12-21: the F: SSD's volume came back as D:)
BULK_ROOT = (os.environ.get("MC2_BULK_ROOT") or "E:/mc2-live").rstrip("/\\")  # drive-path: ok PC BULK root on the archive HDD (12-16 layout)
BUILD_DRIVE = "A:"  # drive-path: ok PC build-side caches next to the slot worktrees (12-16 layout)
INSTALL_ROOT = WRITE_DRIVE + "/mc2-installs"
PROOF_ROOT = BULK_ROOT + "/proofs"
CRASH_ROOT = BULK_ROOT + "/crashes"
SCRATCH_ROOT = (os.environ.get("MC2_SCRATCH_ROOT") or "D:/mc2-tmp").replace("\\", "/").rstrip("/")  # drive-path: ok the one home of the scratch folder
# Where scratch was before, newest first. Lanes that started there finish there: readers look in every root (find_scratch), clean-up covers every
# root (scratch_roots). Old is not unused: running lanes, Codex and the dispatch task still write to A:/mc2-tmp.
OLD_SCRATCH_ROOTS = ("A:/mc2-tmp", "D:/mc2-tmp")  # drive-path: ok where scratch was from 12-21 to 12-22, and before that
DEAD_SCRATCH_ROOT = "E:/mc2-tmp"  # drive-path: ok before that; only cleaned up (tools/scratch_reap.py), never read or written
STRAY_ROOT = PROOF_ROOT + "/stray-diffs"
ASSET_STORE_ROOT = BUILD_DRIVE + "/mc2-asset-store"
COOK_CACHE_ROOT = BUILD_DRIVE + "/mc2-cook-cache"
# 12-17: the 26 GB read-only seed lives on A: (F: is mostly the owner's data and ran under its 30 GB floor). D:/mc2-installs/_lean-seed is a
# junction to it so tools that still spell the old path (merge_gate CANDIDATE_SEED) keep working. MC2_LEAN_SEED overrides.
LEAN_SEED_ROOT = (os.environ.get("MC2_LEAN_SEED") or BUILD_DRIVE + "/mc2-seed/_lean-seed").replace("\\", "/").rstrip("/")
# 12-22 (owner 09:21 "you can split across A D and even E (slow HDD)"): NEW lane installs live on D:, which stood idle while every game, build and hash
# used A:. An install is mostly hardlinks to a seed on its own drive, so D: has a second seed; each deploy into v0.4 refreshes both (seed_parity.py). The
# merge's installs, LEAN_SEED_ROOT, v0.4 and the slots stay on A:. No game runs from E:.
LANE_SEED_ROOT = (os.environ.get("MC2_LANE_SEED") or WRITE_DRIVE + "/mc2-seed/_lean-seed").replace("\\", "/").rstrip("/")
LANE_HOME_FREE_GB = 45   # room for a few new installs (up to 4 GB of private files each) above the 30 GB floor


def seed_complete(seed) -> bool:
    return os.path.isfile(f"{seed}/.deployed_manifest.csv") and os.path.isfile(f"{seed}/.parity-snapshot.json")


def lane_home(free_bytes=None) -> str:
    """The root of new lane installs: beside the lane seed while that seed is complete and its drive has room, else beside the merge's seed (as
    before 12-22). To send every new install back to A:, rename the lane seed."""
    if os.environ.get("MC2_LEAN_SEED") or not seed_complete(LANE_SEED_ROOT):
        return os.path.dirname(LEAN_SEED_ROOT)
    if free_bytes is None:
        import shutil  # noqa: PLC0415
        try:
            free_bytes = shutil.disk_usage(LANE_SEED_ROOT).free
        except OSError:
            return os.path.dirname(LEAN_SEED_ROOT)
    return os.path.dirname(LANE_SEED_ROOT if free_bytes >= LANE_HOME_FREE_GB * 2**30 else LEAN_SEED_ROOT)


def seed_near(install) -> str:
    """The lean seed that an install at `install` links from: the lanes' for exactly the folder it lies in (D:/mc2-seed), the merge's for every other
    place. Links do not cross drives, so make-isolated-deploy goes on refusing any other folder on D:."""
    home, place = (os.path.normcase(os.path.realpath(p)) + os.sep for p in (os.path.dirname(LANE_SEED_ROOT), str(install)))
    if not os.environ.get("MC2_LEAN_SEED") and place.startswith(home) and place != home and seed_complete(LANE_SEED_ROOT):
        return LANE_SEED_ROOT
    return LEAN_SEED_ROOT


# 12-17: NEW lane installs live next to a seed (make-isolated-deploy hardlinks from it and refuses a cross-volume projection; tools/pc_run.py
# lane_install_root()). D:/mc2-installs keeps only the merge installs (merge-gate*) and legacy lane installs. MC2_LANE_INSTALL_ROOT overrides.
LANE_INSTALL_ROOT = (os.environ.get("MC2_LANE_INSTALL_ROOT") or lane_home()).replace("\\", "/").rstrip("/")
# Every folder that holds lane installs, old ones too: clean-up, ownership and the deploy's checks look at all of them.
LANE_INSTALL_ROOTS = ((LANE_INSTALL_ROOT,) if os.environ.get("MC2_LANE_INSTALL_ROOT") or os.environ.get("MC2_LEAN_SEED") else
                      tuple(dict.fromkeys((LANE_INSTALL_ROOT, os.path.dirname(LANE_SEED_ROOT), os.path.dirname(LEAN_SEED_ROOT)))))
# The openRouterFree runner (mc2-ops/openrouterfree_runner.py, its own default) owns this folder: queue, done, daily stop. It moves only together with
# that service, never with SCRATCH_ROOT, or queued jobs would land where nobody reads.
EMBER_ROOT = (os.environ.get("MC2_EMBER_ROOT") or "D:/mc2-tmp/ember").replace("\\", "/").rstrip("/")  # drive-path: ok that service's folder


def scratch_roots() -> tuple:
    """The scratch root, then every old one still on disk."""
    return (SCRATCH_ROOT, *(r for r in OLD_SCRATCH_ROOTS if r.lower() != SCRATCH_ROOT.lower() and os.path.isdir(r)))


def find_scratch(rel: str) -> str:
    """Where scratch file `rel` is: the newest copy over scratch_roots(), else its path under SCRATCH_ROOT (where it is written)."""
    found = []
    for root in scratch_roots():
        try:
            found.append((os.stat(f"{root}/{rel}").st_mtime, f"{root}/{rel}"))
        except OSError:
            pass
    return max(found)[1] if found else f"{SCRATCH_ROOT}/{rel}"


def onscreen_lock() -> str:
    """The one-on-screen-run-at-a-time lock. It must be ONE file for every lane, so it is in the OLDEST root on disk, wherever scratch is now: the
    lanes on every older base look there too."""
    return f"{next((r for r in reversed(OLD_SCRATCH_ROOTS) if os.path.isdir(r)), SCRATCH_ROOT)}/onscreen.lock"


INSTALL_FLOOR_GB = 30   # a new install never takes its drive under this (owner floor; F: and A: both)
MERGE_GATE_INSTALL = INSTALL_ROOT + "/merge-gate"


# ONE protected-install list for every install GC / cleanup tool (tools/lane_slot.py gc, tools/install_gc.py, A:/Games/mc2-ops/cleanup_lane_install.py).
# Never deleted by any automatic cleanup: owner installs, golden builds, the persistent gate/smoke installs, seeds, mod installs.
PROTECTED_PREFIXES = ("owner-test-", "v0.4", "_", "merge-acceptance", "merge-standing", "mc2-win64-v0.4", "mods", "merge-gate", "mod_smoke", "mod-install")
PROTECTED_SUBSTRINGS = ("v0.4", "owner-test", "_lean-seed", "mc2x", "exodus", "magicexpansion", "mechcommanderomnitech", "mco-carver", "mod-install",
                        "merge-gate", "mod_smoke")


def install_budget_refusal(path, need_bytes: int, floor_gb: float = INSTALL_FLOOR_GB, free_bytes=None):
    """Why writing `need_bytes` of new install under `path` would take its drive under `floor_gb` GiB, else None. Unreadable drives pass."""
    import shutil  # noqa: PLC0415
    if free_bytes is None and os.environ.get("PYTEST_CURRENT_TEST") and not os.environ.get("MC2_INSTALL_BUDGET_LIVE"):
        return None   # unit tests of the wired tools never depend on the live drive's free space (tests inject free_bytes)
    if free_bytes is None:
        probe = os.path.abspath(path)
        while not os.path.exists(probe) and os.path.dirname(probe) != probe:
            probe = os.path.dirname(probe)
        try:
            free_bytes = shutil.disk_usage(probe).free
        except OSError:
            return None
    after = (free_bytes - need_bytes) / 2**30
    if after < floor_gb:
        return (f"SKIP: a new install of {need_bytes / 2**30:.1f} GiB at {path} would leave {after:.1f} GiB free, under the {floor_gb:g} GiB floor; "
                f"free space first (`lane_slot.py gc`) or reuse an existing install")
    return None


# The standing installs (owner 12-23 08:43: a lane deploys the exe into the folder of its place, it makes no install): pc-lane-NN belongs to
# A:/Games/mc2-slotNN, wt-pool-NN to that pool tree, and `<place>-b` is the place's one second install. scripts/standing_install.py refreshes them.
_PLACE = re.compile(r"((?:pc-lane|wt-pool)-\d{2})(-b)?", re.I)


def is_place_install(name) -> bool:
    return _PLACE.fullmatch(str(name).replace("\\", "/").rstrip("/").rsplit("/", 1)[-1]) is not None


def place_of_tree(tree) -> str:
    """The name of the standing install of a lane's work tree, or '' for a tree that is no lane place (maintools, a merge tree, a clone)."""
    leaf = str(tree).replace("\\", "/").rstrip("/").rsplit("/", 1)[-1].lower()
    if m := re.fullmatch(r"mc2-slot(\d{2})", leaf):
        return f"pc-lane-{m[1]}"
    return leaf if re.fullmatch(r"wt-pool-\d{2}", leaf) else ""


def place_in_use(tree) -> str:
    """place_of_tree(), but only when the tree was handed out with a number (tools/repo_intel/lane_registry.py hand_out): the number says when the
    install is another lane's. A tree without one, from before 12-23, works as before: with an install named after its branch. Raises when the
    registry cannot be read."""
    if not place_of_tree(tree):
        return ""
    repo = Path(__file__).resolve().parents[2]
    if (folder := str(repo / "tools/repo_intel")) not in sys.path:
        sys.path.insert(0, folder)
    import lane_registry  # noqa: PLC0415
    return place_of_tree(tree) if lane_registry.hand_out_of(repo, str(tree)) else ""


def tree_of_place(install) -> str:
    """The work tree that a standing install belongs to, or ''. The folder name is right; the drive is today's, and a pool tree from before a move is elsewhere."""
    m = _PLACE.fullmatch(str(install).replace("\\", "/").rstrip("/").rsplit("/", 1)[-1])
    place = m[1].lower() if m else ""
    return f"{BUILD_DRIVE}/Games/mc2-slot{place[-2:]}" if place.startswith("pc-lane") else f"{SCRATCH_ROOT}/{place}" if place else ""


def standing_root(name, roots=None) -> str:
    """The folder that holds the lane install `name` now (of two, the one deployed to last), else the one for new installs. 12-31: D: fell under
    LANE_HOME_FREE_GB while lanes ran: the deploy made a second install on A:, and the rows, started when D: had room again, checked the old exe there."""
    def deployed(root):
        try:
            return os.path.getmtime(f"{root}/{name}/.deployed_manifest.csv")
        except OSError:
            return 0.0
    return max(LANE_INSTALL_ROOTS if roots is None else roots, key=deployed)   # of equals the first: LANE_INSTALL_ROOT


def place_install(tree, second: bool = False) -> str:
    """Full path of that install (`second`: its `-b`), or ''."""
    place = place_of_tree(tree)
    name = f"{place}{'-b' if second else ''}"
    return f"{standing_root(name)}/{name}" if place else ""


def tree_install_names(tree) -> set:
    """The install names (pc_run) of a work tree that is no lane place: its folder's when it is detached, and its branch's."""
    head = Path(tree) / ".git"
    try:
        if head.is_file():
            head = Path(tree) / head.read_text(encoding="utf-8").removeprefix("gitdir:").strip()
        branch = (head / "HEAD").read_text(encoding="utf-8").strip()
    except OSError:
        branch = ""
    folder = re.sub(r"[^A-Za-z0-9._-]", "_", str(tree).replace("\\", "/").rstrip("/").rsplit("/", 1)[-1]).strip("._")
    return {n.lower() for n in (folder, branch.rsplit("/", 1)[-1] if branch.startswith("ref: refs/heads/") else "") if n}


NO_NUMBER = ("{tree} was handed out before the standing installs had numbers, so nobody can say whose files stand there. Use an install named {names}, "
             "as pc_run does by itself, until the tree is handed out again")


def new_install_refusal(install, trees=(), roots=None):
    """Why no NEW install may be made at `install`, else None. Only folders of lane installs are judged, and there only two names per place are lane
    installs. `trees`: the work trees the caller stands in; one that is a lane place may use its own two names only, any other (maintools, a clone) the
    names of the places, its own folder's name and its branch's. Protected names (seeds, the merge's installs, mod_smoke) pass, so does pc_run's `-abbefore` (deleted
    at the end of its row), and so does every folder elsewhere: the owner's, a release check's, one that a person names."""
    path = os.path.abspath(str(install)).replace("\\", "/").rstrip("/")
    parent, name = path.rsplit("/", 1)
    here = {os.path.normcase(os.path.abspath(r)) for r in (LANE_INSTALL_ROOTS if roots is None else roots)}
    if os.path.normcase(parent) not in here or is_protected_install(name) or name.lower().endswith("-abbefore"):
        return None
    own = next((p for p in map(place_in_use, trees) if p), "")
    if not own and is_place_install(name) and (t := next((t for t in trees if place_of_tree(t)), None)) is not None:
        names = tree_install_names(t)
        if names != {name.lower()}:   # detached: its folder's name, as before 12-23
            return f"no new install {name}: {NO_NUMBER.format(tree=t, names=' or '.join(sorted(n for n in names if not is_place_install(n))) or 'the name of your branch')}"
    if is_place_install(name) and (not own or name.lower() in (own, own + "-b")):
        return None
    if not own and any(name.lower() in tree_install_names(t) for t in trees):
        return None
    use = f"{parent}/{own}" if own else f"{parent}/<place> (pc-lane-NN for slot NN, wt-pool-NN for a pool tree)"
    return (f"no new install {name}: a lane has the standing install of its place, {use}, and one second one, the same name with -b (a baseline with other "
            f"shaders or data, a second player). For another build only the exe changes: deploy it there; for a before and after with the same shaders "
            f"`py -3 scripts/standing_install.py keep-exe <install> <name>` keeps both exes")


def is_protected_install(name: str) -> bool:
    """True when an install directory name (last path component) is on the shared protected list."""
    n = str(name).replace("\\", "/").rstrip("/").rsplit("/", 1)[-1].lower()
    return n.startswith(PROTECTED_PREFIXES) or any(w in n for w in PROTECTED_SUBSTRINGS)

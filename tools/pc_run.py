#!/usr/bin/env python3
"""pc_run.py -- the box_run row vocabulary, run on THIS PC (no box needed).

    py -3 tools/pc_run.py -- smoke-lite unit lint
    py -3 tools/box_run.py --local -- smoke-lite            # same thing: box_run hands the rows to this runner
    py -3 tools/pc_run.py --dry-run -- determinism:mc2_10   # print the commands, run nothing
    py -3 tools/pc_run.py --job s05-games -- smoke-lite capture:mc2_01:<bookmark> capture:mc2_01:<bookmark>:MC2_X=0 determinism:mc2_10 perf:battle-day
                                                            # ALL game runs of a lane in one list; as a Bash call with run_in_background it wakes the lane

One list of game runs (12-22): rows nobody can run, missing bookmark files and settings no code reads end it before the build; run_smoke's install
checks run once, before the card is asked for; games that follow each other take the card once (class CardGroup). Put the short games next to each
other, determinism (no card) and perf (a lease of its own on a quiet PC) at the end. A row that is already green on the same game, install and
settings is reused and names its log; a timing never is.

Why: the vast.ai box is being retired. Every row a lane or gate asked of the box has a Windows equivalent already in the repo (run_smoke,
run_visual_capture, sim_determinism, ...); this module is the table that maps `row -> command` so lanes keep one vocabulary.

Rules it enforces (lane-rules 6 and the owner's GPU discipline):
  * Game rows run on the PC's ONE GPU, the RX 7900 XTX (12-16: the RTX 2070 is gone; MC2_VK_DEVICE=AMD, run_smoke --gpu xtx), background
    and off-screen through the harness. Before EVERY game row the owner's game is looked for (`whose_mc2.py` rc 3, or the host lease's own
    scan): the row waits for it to end, --lock-wait seconds at most for the whole run, then ends as LOCK_TIMEOUT (the owner's card is never shared).
  * ONE game at a time on the XTX across every lane, through the ONE host lease (scripts/smoke_lib/host_lease.py, the XTX's slot): the
    harnesses (run_smoke, run_visual_capture, capture.py) take it themselves; the toy-scene exe is launched here, so pc_run takes the same
    slot around it. A wait over --lock-wait seconds (default: a merge 600, a lane 5400) ends the row as LOCK_TIMEOUT 76.
    Builds, unit, lint, pytest and analysis hold nothing.
  * Build width = scripts/pc_profile.py (4 jobs at 8 cores, 14 at 16); override with -j / MC2_BUILD_JOBS.
  * The lane install is D:/mc2-installs/<branch leaf> made by scripts/deploy_payload.py (never hand-copied into).

Rows (same grammar as tools/box_run.py):
  build | lint | contracts | pytest[:args] | unit[:<only>] | unit-san | cpu:<cmd> | sh:<cmd> | gpu:<cmd> | bm:...
  smoke-lite | smoke-tier1 | syncval[:aa_off|aa_fxaa|aa_cmaa|cold_bake|nowater|gpuav|imgui|resize|canary] | valsum
  capture:<mission>:<bookmark-stem-or-FILE>[:K=V+K=V][@WxH] | seq:<mission>:<bookmark>[:frames[:drot[,dx,dy]]][@WxH]
  screen:<id> | determinism:<mission>[:audit] | saveload[:<mission>] | mission-load:<m1,m2,..> | scripted-moves | gpu-passes
  toy:<preset>[:<camera>] | scene:<scene>[:<camera>[:<preset>[:<args, + for spaces>]]] | toyfx:<fx|all>[:<presets>[:<WxH,..>[:<strip>]]]
  perf:<scene,scene>[+<label>:<K=V,..>+<label>:<K=V,..>]   (timing with scripts/profile_4k.py, arms as its --arm; never reused)
  toybeam:<fx|all>[:<presets>[:<WxH,..>[:<cameras ;-separated>]]]   (fire / no-fire toy pairs + tools/toy_scene/beam_readability.py table)
  ab:<before-ref>[=<bookmark1>,<bookmark2>][@WxH]   (builds the before ref in AB_TREE, one row at a time, captures both, compares)
Not available off the box (rc 2, says why): nvprof:* (Nsight Systems on Linux). unit-san[:asan-ubsan|:tsan] runs in WSL (tools/unit_san.py); syncval:imgui|resize|canary
run through tools/local_syncval.py / tools/local_canary.py (docs/box-exit.md).
  tools/box_run.py routes to this runner whenever the box is retired, so these are the only rows that still end in a non-zero exit.

Output: E:/mc2-live/proofs/pc-run/<worktree>/<sha8>/<nonce>/ (MC2_PC_RUN_PROOFS overrides) with rows.tsv, one <row>.log per row, run.log.
Reuse (default): a PASS writes a receipt under <proofs>/_receipts/<worktree>/ keyed by the tested tree (HEAD tree + a hash of any uncommitted diff),
the exe sha (rows that need the build), the row string, its commands + env and its declared inputs. A rerun of the SAME tree runs only rows with no
matching PASS receipt and logs `reused ... saved=Ns` per reused row. A changed tree or exe changes every key (all rows rerun). A FAIL, LOCK_TIMEOUT or
infra rc is never written, so it is never reused. `--fresh` ignores receipts and reruns every row.
Exit: 0 all rows PASS, 1 a row FAILed or the compile failed (a red tree), 2 usage / unsupported row, 3 infra (the deploy failed: not a verdict about the tree), 4 NO_BASELINE, 76 LOCK_TIMEOUT.
"""
from __future__ import annotations

import argparse
import contextlib
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
import uuid
from dataclasses import dataclass, field, replace
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import console_child  # noqa: E402
import row_watchdog  # noqa: E402  (a silent, idle row dies as HANG; owner 12-17 12:18)
import seed_restamp  # noqa: E402
import deploy_coherence_gate  # noqa: E402
import pc_profile  # noqa: E402
from smoke_lib import bounded_wait, host_lease, install_seal  # noqa: E402
from smoke_lib.paths import LANE_INSTALL_ROOT, LANE_INSTALL_ROOTS, SCRATCH_ROOT, is_place_install, is_protected_install, place_in_use, place_of_tree  # noqa: E402

OPS = Path(os.environ.get("MC2_OPS_DIR") or "A:/Games/mc2-ops")  # drive-path: ok PC-only runner; MC2_OPS_DIR overrides
INSTALL_ROOT = Path(os.environ.get("MC2_INSTALL_ROOT") or "D:/mc2-installs")  # drive-path: ok PC-only runner; MC2_INSTALL_ROOT overrides
DEFAULT_INSTALL_ROOT = INSTALL_ROOT
SEED = INSTALL_ROOT / "_lean-seed"   # for an install on another drive make-isolated-deploy takes the seed that is there


def lane_install(leaf: str, tree=None) -> Path:
    """The install of a lane: the standing one of its place (`tree`: a slot or a pool tree), but where a branch's own install from before 12-23 stands
    it keeps that one. In any other tree a folder named after the branch under lane_install_root()."""
    place = place_in_use(tree) if tree else ""   # a tree without a hand-out number: as before 12-23, the branch's install
    new = lane_install_root() / leaf
    if place:
        standing = lane_install_root() / place
        return next((p for p in (new, *(Path(r) / leaf for r in LANE_INSTALL_ROOTS)) if leaf != place and (p / ".deployed_manifest.csv").is_file()), standing)
    old = [] if leaf.startswith("wt-pool-") or new.exists() else [Path(r) / leaf for r in LANE_INSTALL_ROOTS]
    return next((p for p in old if (p / ".deployed_manifest.csv").is_file()), new)


def lane_install_root(root: Path = None, real_seed: Path = None) -> Path:
    """Where new per-root installs go: next to the lean seed's REAL location. make-isolated-deploy hardlinks from the seed and refuses a
    cross-volume projection, so a seed moved to another volume behind a link (12-17: A:/mc2-seed, F: under its floor) takes the installs with it.
    12-22: with no argument it is smoke_lib.paths LANE_INSTALL_ROOT (D:/mc2-seed while its own seed is complete)."""
    if root is None and real_seed is None and INSTALL_ROOT == DEFAULT_INSTALL_ROOT and not os.environ.get("MC2_INSTALL_ROOT"):
        return Path(LANE_INSTALL_ROOT)
    root = INSTALL_ROOT if root is None else root
    if real_seed is None:
        try:
            real_seed = (root / "_lean-seed").resolve()
        except OSError:
            return root
    return real_seed.parent if real_seed.drive.upper() != Path(root).drive.upper() else root


PROOFS = Path(os.environ.get("MC2_PC_RUN_PROOFS") or "E:/mc2-live/proofs/pc-run")  # drive-path: ok PC-only runner; MC2_PC_RUN_PROOFS overrides
LANE_GPU = "xtx"   # run_smoke --gpu / MC2_HARNESS_GPU value for lane game rows (12-16: the XTX is the only GPU)
GPU_ENV = {"MC2_VK_DEVICE": "AMD", "MC2_HARNESS_GPU": LANE_GPU}
RC_NO_BASELINE, RC_LOCK_TIMEOUT, RC_UNSUPPORTED, RC_INFRA = 4, 76, 2, 3
PY = sys.executable
AB_MARKS = "mc2_01_saved_205644,mc2_10_saved_204523,mc2_01_ab_lowoblique,mc2_10_ab_night_lowoblique"
SYNCVAL_ARMS = ("tier1", "aa_off", "aa_fxaa", "aa_cmaa", "cold_bake", "nowater", "gpuav", "imgui", "resize", "canary")


@dataclass
class Ctx:
    repo: Path
    install: Path
    out: Path
    jobs: int
    sha: str = ""
    nonce: str = ""
    lock_wait: int | None = None   # a lane's game row: how long each of its commands waits for the card; child_env hands it on

    @property
    def exe(self) -> str:
        return str(self.install / "mc2.exe")

    @property
    def toy_exe(self) -> str:
        return str(self.repo / "build64-ninja" / "tools" / "toy_scene" / "mc2_toy_scene.exe")


@dataclass
class Step:
    """One row's work. cmds run in order and stop at the first non-zero rc; kind says what it needs."""
    row: str
    name: str
    kind: str = "cpu"                    # cpu: holds nothing | game: an XTX game (a self-leasing harness, or the toy exe under the host lease slot) | unsupported
    cmds: list = field(default_factory=list)   # each: argv list, or {"argv": [...], "env": {...}, "cwd": path, "shell": "bash cmd"}
    timeout: int = 1800
    needs_build: bool = True             # the lane install must hold HEAD's exe first
    needs_toy: bool = False              # mc2_toy_scene must be built
    note: str = ""
    prep: str = ""                       # python hook name run before cmds (scratch worktree for ab:)
    key_cmds: list | None = None         # cmds as planned on the source install: the receipt key never sees a clone path (SSD-WEAR-1215)


def _sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


UNTRACKED_BIG = 8 << 20   # an untracked file over this is keyed by size + mtime_ns, not content


def untracked_key(repo: Path) -> bytes:
    """Paths + content of untracked, non-ignored files (b'' when none): a new or edited test file is an input a receipt must not outlive."""
    out = console_child.run_console(subprocess.run, ["git", "-C", str(repo), "ls-files", "-o", "--exclude-standard", "-z"], capture_output=True, check=True).stdout
    h = hashlib.sha256()
    n = 0
    for rel in sorted(x for x in out.split(b"\0") if x):
        p = repo / rel.decode("utf-8", "surrogateescape")
        try:
            st = p.stat()
            body = f"{st.st_size}:{st.st_mtime_ns}".encode() if st.st_size > UNTRACKED_BIG else p.read_bytes()
        except OSError:
            body = b"unreadable"
        h.update(rel + b"\0" + _sha(body).encode() + b"\0")
        n += 1
    return h.digest() if n else b""


def tree_key(repo: Path) -> str:
    """Identity of the tested tree: HEAD's tree object plus a hash of the uncommitted tracked diff and the untracked (non-ignored) files (empty when clean)."""
    tree = git(repo, "rev-parse", "HEAD^{tree}")
    diff = console_child.run_console(subprocess.run, ["git", "-C", str(repo), "diff", "HEAD", "--binary"], capture_output=True, check=True).stdout
    extra = untracked_key(repo)
    return tree + ("-dirty" + _sha(diff + extra)[:16] if diff or extra else "")


def runtime_tree_key(repo: Path) -> str:
    """Identity of the tree's GAME inputs: HEAD's runtime-input entries (merge_gate.change_domains engine/shaders/art: unclassified paths
    count as engine) plus tree_key's dirty suffix. A row that runs the built game is keyed on this and the exe sha, so a base that moved
    only by tooling/docs commits (tools/ops, scripts/tests, docs) keeps its PASS receipts (owner 12-17 14:38: "it should only have to redo
    the one check"; merge-1217-143145 reran build+sim+unit+gate after main moved by two tooling pushes). Unreadable -> the full tree key."""
    full = tree_key(repo)
    try:
        import merge_gate  # noqa: PLC0415  (scripts/: the one runtime-domain classifier, also behind merge_gate's own stage reuse)
        entries = [e for e in git(repo, "ls-tree", "-rz", "HEAD").split("\0") if "\t" in e]
        engine = [e for e in entries if merge_gate.change_domains([e.split("\t", 1)[1]]) & {"engine", "shaders", "art"}]
    except Exception:   # noqa: BLE001 - never a wrong reuse: fall back to the whole tree
        return full
    dirty = full.partition("-dirty")[2]
    return "rt-" + _sha("\0".join(engine).encode())[:40] + ("-dirty" + dirty if dirty else "")


def exe_sha(path: str) -> str:
    p = Path(path)
    return _sha(p.read_bytes()) if p.is_file() else "no-exe"


def exe_at_head(exe: str, head: str) -> bool:
    """The install's game exe carries HEAD's build fingerprint (a -dirty build of HEAD counts: the dirty suffix is in the receipt key).
    merge_gate's preflight and run_smoke's DEPLOY_FINGERPRINT both refuse an exe stamped with another commit, so a row on the built game
    (the build row included) is never reused over one: merge-1217-153443 reused 4c7597cb's build + game receipts after the tooling-only
    base move b8eea133a7 (same runtime_tree_key, same exe), skipped the relink, and its gate failed preflight (mc2.exe embedded
    4c7597cbe59c vs HEAD c7eda5ba83) while every determinism/saveload row HARD FAILed DEPLOY_FINGERPRINT."""
    try:
        from exe_fingerprint import extract, sha_agrees  # noqa: PLC0415  (scripts/: the same reader merge_gate.stale_exe uses)
    except ImportError:
        return False
    fp = extract(exe)
    return bool(fp.get("present")) and bool(sha_agrees(fp.get("sha"), head))


def row_inputs(row: str, repo: Path) -> str:
    """Declared inputs beyond the tree: the repo-tracked baselines/bookmarks a row reads are inside the tree key; what is left is files outside it
    (a bookmark given as a G:/... path) which are hashed by content."""
    h = hashlib.sha256()
    for m in re.findall(r"[A-Za-z]:[/\\][^:@+\s]+", row):
        p = Path(m)
        if p.is_file():
            h.update(p.read_bytes())
    return h.hexdigest()[:16]


def step_key(s: "Step", ctx: Ctx, tree: str, exe: str) -> str:
    cmds = json.dumps(s.key_cmds if s.key_cmds is not None else s.cmds, sort_keys=True, default=str).replace(str(ctx.out), "<out>").replace(ctx.nonce, "<nonce>")
    return _sha("|".join([tree, exe if s.needs_build else "", s.row, s.kind, s.prep, cmds, row_inputs(s.row, ctx.repo)]).encode())


def receipt_path(ctx: Ctx, key: str) -> Path:
    return PROOFS / "_receipts" / re.sub(r"[^A-Za-z0-9._-]", "_", ctx.repo.name) / f"{key}.json"


def row_name(row: str) -> str:
    """The row's log and folder. A long one ends with a hash of the whole row: until 12-22 it was cut at 80 characters, and four captures of one A/B
    (mc2-slot04 a97bcfa4, a bookmark file by its full path) wrote one folder and one log, each over the last, all four with rc 0."""
    name = re.sub(r"[^A-Za-z0-9._-]", "_", row)
    return name if len(name) <= 80 else f"{name[:71]}-{hashlib.sha256(row.encode('utf-8')).hexdigest()[:8]}"


def bookmark_path(repo: Path, tok: str) -> str:
    """A bookmark FILE on this PC is used in place; a stem names tests/visual/bookmarks/<stem>.json."""
    if tok.lower().endswith(".json") or "/" in tok or "\\" in tok:
        return str(Path(tok))
    return str(repo / "tests" / "visual" / "bookmarks" / f"{tok}.json")


def split_capture(row: str):
    """capture:<mission>:<bookmark>[:cev][@WxH] -> (mission, bookmark, cev, WxH); a bookmark may start with a drive letter (G:/...)."""
    body = row.split(":", 1)[1]
    res = ""
    m = re.search(r"@(\d+x\d+)$", body)
    if m:
        res, body = m.group(1), body[:m.start()]
    mission, _, rest = body.partition(":")
    drive = re.match(r"^[A-Za-z]:[\\/]", rest)
    if drive:
        head, sep, cev = rest[2:].partition(":")
        return mission, rest[:2] + head, cev, res
    bm, _, cev = rest.partition(":")
    return mission, bm, cev, res


def env_declares(res: str, cev: str) -> list:
    args = []
    if res:
        w, h = res.split("x")
        args += ["--env-declare", f"MC2_WIDTH={w}", "--env-declare", f"MC2_HEIGHT={h}"]
    for kv in filter(None, cev.replace("+", " ").split()):
        args += ["--env-declare", kv]
    return args


def smoke_cmd(ctx: Ctx, *extra: str) -> list:
    return [PY, "scripts/run_smoke.py", *extra, "--keep-logs", "--exe", ctx.exe, "--gpu", LANE_GPU]


# Touched-area selection for the lane `contracts` row (review merge-and-lane-speed-1216 S11). check-contracts.sh already runs only the rows whose declared
# inputs (scripts/contracts-cache-inputs.txt) the diff touches, but its default base is the ancient claude/nifty-mendeleev, so every lane diffed 77+ commits
# of other people's work and ran ~58 rows (wall 2209 s at jobs=4 on 99b3a2a6, 1220 s median). Scoping the base to the lane's own merge-base with origin/main
# runs only the rows the lane touches. SAFETY FLOOR: unknown mapping, the board's own machinery, build files or a SHARED header => the full default board.
# Gate/merge/deploy tooling (merge_gate, deploy_payload, lane_*, tools/ops/, pc_run, ...) is NOT on the floor since 12-17: a row whose own command imports
# it runs by contracts_cache.code_triggers, the pytest rows pick its importers (run_tools_tests.select_tests), and the nightly runs everything. On the floor
# it sent every tooling change to the whole board against claude/nifty-mendeleev (wt-193 tools/lane_slot.py: 913 s; slot06 merge_gate.py: 2083 s).
FULL_BOARD_PATHS = ("scripts/check-contracts.sh", "scripts/contracts_cache.py", "scripts/contracts-cache-inputs.txt", "scripts/test_ownership.json",
                    "scripts/run_scripts_tests.py", "scripts/run_tools_tests.py", "scripts/module_test_cache.py",
                    "CMakeLists.txt", "cmake/", "CMakePresets.json", "conftest.py", "pytest.ini", ".claude/agents/", "tests/unit/CMakeLists.txt")
HEADER_EXT = (".h", ".hpp", ".hh", ".inl", ".inc")
SHARED_HEADER_REFS = 6     # a header named by this many other files is shared: its change can break rows far from its own directory
MAX_SCOPED_FILES = 300     # a diff this wide is a refactor: run the whole board


def main_run_proof(run_dir, sha: str, ref_sha: str | None = None) -> tuple:
    """-> (ok, why). May this pc_run result be cited as "red/green AT MAIN <sha>"? Only when the run's own provenance (run.json, written by pc_run) says the
    repo was a CLEAN, DETACHED checkout (no lane branch) of exactly that sha. A lane slot run (branch checked out, unmerged code) or a run with no
    provenance proves nothing about main: re-run the row on a detached checkout of main instead (12-16: a merge parked a green stack 50 min on a
    skin-rig lane's red cited as base-red at adc65b30)."""
    try:
        meta = json.loads((Path(run_dir) / "run.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return False, "no run.json provenance: not proof about main"
    full = (ref_sha or sha)
    if meta.get("branch") not in ("HEAD", ""):
        return False, f"run was on branch {meta.get('branch')} (a lane tree), not a detached main checkout"
    if meta.get("dirty"):
        return False, "run tree had uncommitted changes"
    if not str(meta.get("sha", "")).startswith(sha) and not full.startswith(str(meta.get("sha", "x"))):
        return False, f"run sha {str(meta.get('sha'))[:12]} is not {sha[:12]}"
    return True, "clean detached checkout of that sha"


def main_run_proof_main(argv=None) -> int:
    a = argv if argv is not None else sys.argv[1:]
    ok, why = main_run_proof(a[0], a[1])
    print(("OK: " if ok else "NOT PROOF: ") + why)
    return 0 if ok else 1


def shared_header(repo: Path, rel: str, grep=None) -> bool:
    """True when `rel` (a header) is included/mentioned by SHARED_HEADER_REFS or more other tracked files."""
    name = rel.rsplit("/", 1)[-1]
    try:
        out = (grep or (lambda *a: git(repo, "grep", "-l", "-F", "-e", f'"{name}"', "-e", f"/{name}\"", "-e", f"<{name}>", "--",
                                                    "*.cpp", "*.cc", "*.h", "*.hpp", "*.inl", "*.inc")))(rel)   # C++ includers only: baselines/docs naming it are not includes
    except subprocess.CalledProcessError:   # git grep exits 1 with no hits
        return False
    return len([x for x in out.splitlines() if x and x != rel]) >= SHARED_HEADER_REFS


def contracts_scope(repo: Path, ref: str = "origin/main", gitf=None, shared=None) -> tuple:
    """-> (base sha | None, why). None = run the full default board (no MC2_GATE_BASE); a sha = scope the board to files changed since it."""
    gitf = gitf or (lambda *a: git(repo, *a))
    shared = shared or (lambda rel: shared_header(repo, rel))
    try:
        base = gitf("merge-base", ref, "HEAD")
        paths = [p for p in (gitf("diff", "--name-only", "-z", base).split("\0") + gitf("ls-files", "--others", "--exclude-standard", "-z").split("\0")) if p]
    except (subprocess.CalledProcessError, OSError):
        return None, f"no {ref} merge-base: full board"
    if len(paths) > MAX_SCOPED_FILES:
        return None, f"{len(paths)} files changed (> {MAX_SCOPED_FILES}): full board"
    for p in paths:
        if p.startswith(FULL_BOARD_PATHS):
            return None, f"{p} is board/tooling/build: full board"
    for p in paths:
        if p.endswith(HEADER_EXT) and shared(p):
            return None, f"{p} is a shared header: full board"
    return base, f"{len(paths)} file(s) since {base[:10]}: rows mapped by contracts-cache-inputs.txt"


def perf_parts(body: str) -> list:
    """`<scenes>+<label>:<K=V>+...` -> [scenes, arm, arm]. A scene name may hold a plus itself (mc2_22@p12+night); an arm is a label and a colon."""
    return re.split(r"\+(?=[A-Za-z0-9_-]+:)", body)


def plan(row: str, ctx: Ctx) -> Step:
    """Pure: the Step for one row (no process is started here)."""
    r = row.strip()
    name = row_name(r)
    j = f"-j{ctx.jobs}"
    exe, inst, out = ctx.exe, str(ctx.install), ctx.out
    env_smoke = {"MC2_SMOKE_ARTIFACT_ROOT": str(out / "smokes" / name)}
    if r == "build":
        return Step(r, name, "cpu", [], needs_build=True)
    if r == "lint":
        return Step(r, name, "cpu", [[PY, "tools/lane_merge.py", "--lint", "HEAD", "--base", "origin/main"]], 3600, needs_build=False)
    if r == "contracts":
        base, why = contracts_scope(ctx.repo) if os.environ.get("MC2_CONTRACTS_FULL") != "1" else (None, "MC2_CONTRACTS_FULL=1: full board")
        # The tests of the retired box refuse to start in a checkout more than 20 commits behind main: 4 red lane rows in one night (THROUGHPUT-1222),
        # one more at 11:20. A lane's age is no fault of its commit; the tests of that refusal itself remove the variable first.
        spec = {"shell": "bash scripts/check-contracts.sh --quiet", "env": {"MC2_BOX_ALLOW_STALE": "1"}}
        if base:
            spec["env"]["MC2_GATE_BASE"] = base
        return Step(r, name, "cpu", [spec], 3600, needs_build=False, note=f"contracts scope: {why}")
    if r == "pytest" or r.startswith("pytest:"):
        args = r.partition(":")[2].split() or ["scripts/tests/"]
        return Step(r, name, "cpu", [[PY, "-B", "-m", "pytest", *args, "-q", "-p", "no:cacheprovider", "-n", str(pc_profile.pytest_workers())]], 3600, needs_build=False)
    if r == "unit" or r.startswith("unit:"):
        only = r.partition(":")[2]
        cmd = [PY, "tools/build_contract_harnesses.py", "--run", "--unit", "--unit-only", "--compile-cache", j]
        if only:
            cmd += ["--only", only]
        return Step(r, name, "cpu", [cmd], 3600, needs_build=False)
    if r == "unit-san" or r.startswith("unit-san:"):
        # clang ASan+UBSan (box row) and TSan on the doctest tier, in the local WSL Ubuntu (tools/unit_san.py); no game, no GPU
        mode = r.partition(":")[2]
        return Step(r, name, "cpu", [[PY, "tools/unit_san.py", *([mode] if mode else []), "--jobs", str(ctx.jobs)]], 7200, needs_build=False,
                    note="WSL Ubuntu clang-20; doctest tier only (not a whole-game TSan run)")
    if r.startswith(("cpu:", "sh:")):
        return Step(r, f"row-{abs(hash(r)) % 10**8}", "cpu", [{"shell": r.partition(":")[2]}], 1800, needs_build=False)
    if r.startswith("gpu:"):
        return Step(r, f"row-{abs(hash(r)) % 10**8}", "game", [{"shell": r[4:], "env": {**GPU_ENV, **env_smoke}}], 1800)
    if r.startswith("bm:"):
        return Step(r, name, "cpu", [], needs_build=False, note="bookmark rows are not needed locally: capture/seq/ab read the file in place")
    if r == "smoke-lite":
        return Step(r, name, "game", [{"argv": smoke_cmd(ctx, "--lite"), "env": env_smoke}], 900)
    if r == "smoke-tier1":
        return Step(r, name, "game", [{"argv": smoke_cmd(ctx, "--tier", "tier1"), "env": env_smoke}], 3600)
    if r == "syncval" or r.startswith("syncval:"):
        arm = r.partition(":")[2] or "tier1"
        sv = {"MC2_VULKAN_VALIDATION": "sync", **env_smoke}
        if os.environ.get("MC2_PC_VVL"):
            sv["VK_LAYER_PATH"] = os.environ["MC2_PC_VVL"]
        if arm not in SYNCVAL_ARMS:
            return Step(r, name, "unsupported", note=f"unknown syncval arm {arm}")
        if arm == "tier1":
            c = [{"argv": smoke_cmd(ctx, "--tier", "tier1"), "env": sv}]
        elif arm in ("aa_off", "aa_fxaa", "aa_cmaa"):
            c = [{"argv": smoke_cmd(ctx, "--lite"), "env": {**sv, "MC2_OPTIONS_OVERRIDE": "SpatialAA=" + {"aa_off": "0", "aa_fxaa": "2", "aa_cmaa": "3"}[arm]}}]
        elif arm == "cold_bake":
            home = str(out / "coldhome")
            c = [{"argv": smoke_cmd(ctx, "--lite"), "env": {**sv, "USERPROFILE": home, "APPDATA": home, "LOCALAPPDATA": home, "MC2_USER_DIR": home}}]
        elif arm == "nowater":
            c = [{"argv": [PY, "scripts/run_smoke.py", "--mission", "gaea_peaks_01", "--allow-any-mission", "--keep-logs", "--exe", exe, "--gpu", LANE_GPU], "env": sv}]
        elif arm == "gpuav":
            c = [{"argv": [PY, "scripts/run_smoke.py", "--mission", "mc2_01", "--duration", "30", "--grace-s", "900", "--keep-logs", "--exe", exe, "--gpu", LANE_GPU],
                  "env": {**env_smoke, "MC2_VULKAN_VALIDATION": "gpu-assisted"}}]
        elif arm in ("imgui", "resize"):
            # one direct launch on the XTX (tools/local_syncval.py leases the host slot through nofocus.spawn); the four engine VUIDs the
            # 2070 reported are waived by name (XTX baseline not re-measured yet, 12-16) and printed, anything else is red
            c = [{"argv": [PY, "tools/local_syncval.py", arm, "--install", inst, "--out", str(out / name), "--waive-2070-baseline"], "env": {"MC2_LANE_SCRATCH": str(out)}}]
            return Step(r, name, "game", c, 1800)
        else:  # canary: temp-commits the patch in THIS worktree, rebuilds, deploys, runs, restores (tools/local_canary.py)
            return Step(r, name, "game", [{"argv": [PY, "tools/local_canary.py", "--install", inst], "env": {"MC2_LANE_SCRATCH": str(out)}}], 5400, needs_build=False,
                        note="rebuilds the canary exe in this worktree and redeploys the clean exe afterwards (needs a clean tracked tree)")
        return Step(r, name, "game", c, 3600 if arm != "gpuav" else 1500)
    if r == "valsum":
        return Step(r, name, "game", [], 3600, prep="valsum", note="2 modes x 2 bookmarks, 300 s each, each capture leases the XTX slot itself")
    if r.startswith("capture:"):
        mission, bm, cev, res = split_capture(r)
        cmd = [PY, "scripts/run_visual_capture.py", "--mission", mission, "--bookmarks", bookmark_path(ctx.repo, bm), "--exe", exe, "--classic-assets",
               *env_declares(res, cev), "--out-dir", str(out / name)]
        return Step(r, name, "game", [{"argv": cmd, "env": env_smoke}], 1500)
    if r.startswith("seq:"):
        res = ""
        body = r
        m = re.search(r"@(\d+x\d+)$", body)
        if m:
            res, body = m.group(1), body[:m.start()]
        mission, bm, tail, _ = split_capture(body)
        fields = tail.split(":") if tail else []
        sq = ["--frames", fields[0] if fields else "30"]
        if len(fields) > 1 and fields[1]:
            drot, _, dpos = fields[1].partition(",")
            sq += ["--drot", drot]
            if dpos:
                sq += ["--dpos", dpos]
        if res:
            sq += ["--size", res]
        cmd = [PY, "scripts/run_frame_sequence.py", "--mission", mission, "--bookmarks", bookmark_path(ctx.repo, bm), "--exe", exe, "--classic-assets", *sq, "--out-dir", str(out / name)]
        return Step(r, name, "game", [{"argv": cmd, "env": env_smoke}], 900)
    if r.startswith("screen:"):
        return Step(r, name, "game", [{"argv": [PY, "scripts/screen_shot.py", "--screen", r.partition(":")[2], "--exe", exe, "--out-dir", str(out / name)], "env": env_smoke}], 600)
    if r.startswith("determinism:"):
        m = r.partition(":")[2]
        env = dict(env_smoke)
        if m.endswith(":audit"):
            m = m[:-6]
            env["MC2_SIM_OVERLAP_AUDIT"] = "12"
        cmd = [PY, "tools/sim_determinism.py", "check", m, "--install", inst, "--headless-both", "--out", str(out / name)]
        if m == "mc2_24":
            cmd += ["--ticks", "2600"]
        return Step(r, name, "cpu", [{"argv": cmd, "env": env}], 900)   # headless: no GPU, no window, no host slot
    if r == "saveload" or r.startswith("saveload:"):
        from merge_gate import HEADLESS_SAVELOAD   # the gate's mode, not a copy: headless has no audio, so mc2_03's tutorial ABL diverges (728)
        m = r.partition(":")[2] or "mc2_01"
        headless = m in HEADLESS_SAVELOAD
        cmd = [PY, "tools/saveload_roundtrip.py", "check", "--mission", m, "--install", inst, "--mask", "tools/save_noise_mask.json", "--first-save-only",
               *(["--headless"] if headless else []), "--out", str(out / name), "--save-dir", str(out / (name + ".savegame"))]
        if headless:
            return Step(r, name, "cpu", [{"argv": cmd, "env": env_smoke}], 900)
        return Step(r, name, "game", [{"argv": cmd, "env": {**GPU_ENV, **env_smoke}}], 900)   # windowed: run_smoke leases the XTX itself
    if r.startswith("mission-load:"):
        cmds = [{"argv": [PY, "scripts/run_smoke.py", "--duration", "0", "--mission", m, "--keep-logs", "--exe", exe, "--gpu", LANE_GPU, *(["--wait-timeout", "600"] if merge_jobs() else [])],
                 "env": {"MC2_SMOKE_ARTIFACT_ROOT": str(out / f"load-{m}")}} for m in r.partition(":")[2].split(",")]
        return Step(r, name, "game", cmds, 660 * max(1, len(cmds)))
    if r == "scripted-moves":
        return Step(r, name, "cpu", [[PY, "scripts/ninja_build.py", "mc2_scripted_moves", j],
                                           [PY, "-c", "import shutil,sys; shutil.copy2(sys.argv[1], sys.argv[2])", str(ctx.repo / (os.environ.get("MC2_NINJA_TREE") or "build64-ninja") / "mc2_scripted_moves.exe"), str(ctx.install / "mc2_scripted_moves.exe")],
                                           [PY, "tools/play_mission.py", "--install", inst, "--batch", "issue-10"]], 3600,
                    note="mc2_scripted_moves is a build target copied into the lane install (as box_run does); play_mission drives the lane install")
    if r.startswith("perf:"):   # perf:<scene,scene>[+<arm>+<arm>], an arm as profile_4k takes it: perf:battle-day+off:MC2_X=0+on:MC2_X=1
        scenes, *arms = perf_parts(r[5:])
        cmd = [PY, "scripts/profile_4k.py", "run", "--exe", exe, "--scenes", scenes, "--out", str(out / name)]
        for a in arms:
            cmd += ["--arm", a]
        return Step(r, name, "game", [{"argv": cmd, "env": env_smoke}], 5400, note="timing: takes the card itself, per capture, on a quiet PC; never reused")
    if r == "gpu-passes":
        return Step(r, name, "game", [{"argv": [PY, "tools/box_gpu_passes.py", "run", "--install", inst, "--out", str(out), "--name", "gpu_passes"], "env": env_smoke}], 1500,
                    note="lane XTX numbers run beside builds: ratio-only; ms come from the quiet-lease XTX perf rows")
    if r.startswith("toy:"):
        _, tp, *tc = r.split(":")
        tc = (tc[0] if tc else "low")
        png = str(out / f"toy_{tp}_{re.sub(r'[^A-Za-z0-9]', '_', tc)}.png")
        return Step(r, name, "game", [{"argv": [ctx.toy_exe, "--capture", png, "--preset", tp, "--camera", tc], "cwd": inst, "env": GPU_ENV}], 600, needs_toy=True)
    if r.startswith("scene:"):
        f = (r.split(":") + ["", "", "", ""])[1:5]
        sn, sc, sp, sx = f[0], f[1] or "-", f[2] or "-", f[3]
        tag = re.sub(r"[^A-Za-z0-9]", "_", f"{sn}_{sc}_{sp}_{sx}")
        argv = [ctx.toy_exe, "--scene", sn, "--capture", str(out / f"scene_{tag}.png")]
        if sc != "-":
            argv += ["--camera", sc]
        if sp != "-":
            argv += ["--preset", sp]
        argv += [a for a in sx.replace("+", " ").split() if a]
        return Step(r, name, "game", [{"argv": argv, "cwd": inst, "env": GPU_ENV}], 600, needs_toy=True)
    if r.startswith("toyfx:"):
        f = (r.split(":") + ["", "", "", ""])[1:5]
        argv = [PY, "tools/toy_scene/fx_sheet.py", "--exe", ctx.toy_exe, "--cwd", inst, "--out", str(out / "toyfx"), "--fx", f[0] or "all",
                "--presets", f[1] or "day,night", "--res", f[2] or "1920x1080", "--strip", f[3] or "0", "--gpu", LANE_GPU]
        return Step(r, name, "game", [{"argv": argv, "env": GPU_ENV}], 1800, needs_toy=True)
    if r.startswith("toybeam:"):
        # LOOK-TGT-A (look-neutral): every shot with its beams and without (`--fx none`: the toy ignores an unknown name, the last --fx wins),
        # then beam width / flash size / hierarchy per pair against the review's reference table (toybeam/beam_table.md).
        # One fx per scene: a scene with every fx draws all beams at once and the table cannot tell them apart ("all" = the four beam fx).
        f = (r.split(":") + ["", "", "", ""])[1:5]
        fxs = [x for x in (f[0] if f[0] not in ("", "all") else "laser,mlaser,pulse,mpulse").split(",") if x]
        cmds = []
        for fx in fxs:
            d = str(out / "toybeam" / fx)
            argv = [PY, "tools/toy_scene/fx_sheet.py", "--exe", ctx.toy_exe, "--cwd", inst, "--out", d, "--fx", fx,
                    "--presets", f[1] or "day", "--res", f[2] or "1920x1080", "--cameras", f[3] or "game;low;close", "--gpu", LANE_GPU,
                    "--ab", "fire=", "bg=--fx none"]
            cmds += [{"argv": argv, "env": GPU_ENV}, {"argv": [PY, "tools/toy_scene/beam_readability.py", "batch", d]}]
        return Step(r, name, "game", cmds, 1800 * len(fxs), needs_toy=True)
    if r.startswith("ab:"):
        return Step(r, name, "game", [], 3600, prep="ab", note="builds the before ref in AB_TREE (sccache), captures both arms, compares")
    if r.startswith("nvprof:"):
        return Step(r, name, "unsupported", note="Nsight Systems traces ran on the Linux box; the PC equivalent is tools/tracy_capture_compare.py (owner4k poses), run by the orchestrator")
    return Step(r, name, "unsupported", note=f"unknown row {r!r}")


# ---------------------------------------------------------------------------------------------------------------- execution

# 12-22: five lanes stopped unfinished because the owner's game or another lane had the card for more than the 10 min a row waited. A lane has nothing better
# to do with its proof than wait; the wait ends at once when the card is free.
LANE_LOCK_WAIT_S = 5400


def merge_jobs() -> int | None:
    """Merge-window build width: the whole host build pool (12 at 8 cores; ninja_build still takes tokens from it, and the compile mask keeps
    cores 0/1 free), not the 4 a lane build gets. None outside a merge (MC2_IN_GATE / MC2_BOX_MERGE)."""
    if not (os.environ.get("MC2_IN_GATE") == "1" or os.environ.get("MC2_BOX_MERGE") == "1"):
        return None
    import build_tokens
    return max(1, int(build_tokens.pool_size()))


def overlappable(s: Step) -> bool:
    """Only the allowlisted independent rows (lint, unit[:name]) may run beside the game rows: they read the source tree, write only their own logs and
    hold no GPU lease. Every other cpu row (pytest, contracts, cpu:/sh: commands ...) may depend on, or be consumed by, an earlier or later row, so it
    stays an ordering barrier on the main thread until it declares its dependencies."""
    return s.kind == "cpu" and not s.needs_build and not s.prep and bool(s.cmds) and (s.row == "lint" or s.row == "unit" or s.row.startswith("unit:"))


def overlap_split(steps: list) -> tuple:
    """-> (cpu_steps, main_steps): the allowlisted independent rows (lint, unit) run beside the game rows on their own thread; everything else keeps its order."""
    side = [s for s in steps if overlappable(s)]
    return side, [s for s in steps if s not in side]


def runs_beside(main_steps: list) -> bool:
    """Worth a second thread for lint and unit: a game row, or (12-22) contracts. A lane's `lint contracts unit` ran one after the other, 57 to 69 min at
    10:32, while unit's first 12 to 20 min were a place in the line for compile places. Replayed over the 71 such runs of 12-22: 1,069 -> 728 min."""
    return any(m.kind == "game" or m.row == "contracts" for m in main_steps)


SIM_ROWS = ("determinism:", "saveload")


def sim_row_split(steps: list) -> tuple:
    """-> (sim_steps, rest): headless determinism / saveload rows. One install holds ONE smoke run at a time (smoke.<token>.lock), so in a merge
    they share ONE clone of the install and run one after another there, in parallel with the game rows on the main install."""
    sim = [s for s in steps if s.kind == "cpu" and s.needs_build and s.row.startswith(SIM_ROWS) and s.cmds]
    return sim, [s for s in steps if s not in sim]


def clone_install_for(steps, ctx: Ctx, log) -> Path | None:
    """Snapshot ctx.install beside it as <install>-sim (make-isolated-deploy hardlinks the read-only data) and point every step at it.
    None (steps stay on the shared install, serialised by the smoke lock) when the clone fails.
    SSD-WEAR-1215: ONE clone for all sim rows. Each clone is a real copy of ~8.8 GB (paks/ are never hardlinked: a mapped pak blocks
    deletes), and one clone per row wrote 532 GB on 12-15 (59 clones); the rows run serially on the shared clone instead. A merge keeps the
    6.9 GB of paks from one window's clone to the next (delete_sim_clone)."""
    steps = [steps] if isinstance(steps, Step) else list(steps)
    dest = ctx.install.with_name(f"{ctx.install.name}-sim")
    owner = _SIM_OWNERS.get(str(dest)) or sim_clone_owner(dest)
    if owner is None:   # another pc_run holds this install's clone: never delete it under it; run on the shared install instead
        if log is not None:
            log.write(f"[pc_run] {dest} is owned by another live run; sim rows stay on the shared install\n".encode())
        return None
    _SIM_OWNERS[str(dest)] = owner
    delete_sim_clone(dest)
    keep = ["--kept-paks", str(kept_paks(dest))] if merge_jobs() else []
    if run_cmd([PY, "scripts/make-isolated-deploy.py", "--from", str(ctx.install), "--to", str(dest), "--snapshot", "--share-payload", *keep], ctx, log, 1800):
        release_sim_clone(dest)
        return None
    old, new = str(ctx.install), str(dest)
    for step in steps:
        if step.key_cmds is None:
            step.key_cmds = step.cmds
        step.cmds = [dict(c, argv=[new if a == old else a for a in c["argv"]]) for c in step.cmds]
    return dest


_SIM_OWNERS: dict = {}   # str(clone) -> open lock file this process holds for the clone's whole life


def sim_clone_owner(dest: Path):
    """Take <clone>.owner exclusively (non-blocking OS byte lock, freed by the OS if this process dies) -> open file, or None when another
    live run holds it. The clone is created, used and deleted only under this lock, so no run deletes a clone another run's rows use."""
    path = dest.with_name(dest.name + ".owner")
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        fh = open(path, "a+b")
    except OSError:
        return None
    try:
        if os.name == "nt":
            import msvcrt
            fh.seek(0)
            msvcrt.locking(fh.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(fh.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        fh.close()
        return None
    return fh


def kept_paks(dest: Path) -> Path:
    return dest.with_name(dest.name + ".kept")


def delete_sim_clone(dest: Path) -> None:
    """Delete the clone. In a merge its private paks go to <clone>.kept first: the next window's clone moves the unchanged ones back in instead of
    copying 6.9 GB (make-isolated-deploy.KeptPaks judges them). A lane's clone goes whole: its next one may never come, and the paks fill the drive."""
    kept = kept_paks(dest) / "paks"
    if merge_jobs() and (dest / "paks").is_dir():
        shutil.rmtree(kept, ignore_errors=True)
        try:
            kept.parent.mkdir(parents=True, exist_ok=True)
            (dest / "paks").rename(kept)
        except OSError:   # still mapped by a dying game: they go with the clone
            pass
    shutil.rmtree(dest, ignore_errors=True)


def release_sim_clone(dest: Path) -> None:
    """Delete our own clone (only while we still hold its owner lock), then drop the lock."""
    fh = _SIM_OWNERS.pop(str(dest), None)
    if fh is None:
        return
    try:
        delete_sim_clone(dest)
    finally:
        try:
            if os.name == "nt":
                import msvcrt
                fh.seek(0)
                msvcrt.locking(fh.fileno(), msvcrt.LK_UNLCK, 1)
        except OSError:
            pass
        fh.close()


def git(repo: Path, *a: str) -> str:
    return console_child.run_console(subprocess.run, ["git", "-C", str(repo), *a], capture_output=True, text=True, check=True).stdout.strip()


def branch_name(repo: Path) -> str:
    name = git(repo, "rev-parse", "--abbrev-ref", "HEAD")
    return "" if name == "HEAD" else name


def tree_dirty(repo: Path) -> str:
    """Porcelain status of the tree for run.json provenance. Non-ignored untracked files count: an untracked failing test is part of what ran."""
    return git(repo, "status", "--porcelain", "--untracked-files=normal")


def bash_exe() -> str:
    g = shutil.which("git")
    if g and len(Path(g).parents) > 2:
        cand = Path(g).parents[2] / "bin" / "bash.exe"
        if cand.is_file():
            return str(cand)
    return shutil.which("bash") or "bash"


def child_env(extra: dict | None, ctx: Ctx) -> dict:
    env = console_child.scratch_env()   # TEMP/TMP never on C:
    launcher = shutil.which("py")
    if launcher:
        env["PATH"] = str(Path(launcher).parent) + os.pathsep + env.get("PATH", "")
    if ctx.lock_wait is not None:   # the harnesses ask for the card themselves. Here, where every command of a row passes, those a prep hook makes too
        env["MC2_HOST_LEASE_TIMEOUT"] = str(ctx.lock_wait)
    env.update({"INSTALL": str(ctx.install), "I": str(ctx.install), "OUT": str(ctx.out), "S": str(ctx.repo), "PYTHONUNBUFFERED": "1"})
    env.update(extra or {})
    return env


@contextlib.contextmanager
def own_temp(s: Step, ctx: Ctx):
    """A TEMP of its own for a unit row, gone afterwards; -> the row's commands. 12-22: ~50 unit tests use fixed names in TEMP (mc2-prop-burst,
    mc2_mods_model_fixture), all lanes and the check of main have one TEMP, and main went red twice within the hour because one run deleted another run's files."""
    if not (s.row == "unit" or s.row.startswith("unit:")):
        yield s.cmds
        return
    env = console_child.scratch_env()
    d = Path(env.get("TEMP") or SCRATCH_ROOT) / f"unit-{ctx.repo.name}-{os.getpid()}-{s.name}"[:80]
    shutil.rmtree(d, ignore_errors=True)   # of a killed run whose pid came again
    d.mkdir(parents=True, exist_ok=True)
    try:
        yield [{**(c if isinstance(c, dict) else {"argv": c}), "env": {**((c.get("env") if isinstance(c, dict) else None) or {}), **dict.fromkeys(("TEMP", "TMP", "TMPDIR"), str(d))}}
               for c in s.cmds]   # not part of the receipt key: that was made from s.cmds
    finally:
        shutil.rmtree(d, ignore_errors=True)


def run_cmd(cmd, ctx: Ctx, log, timeout: int, row: str = "") -> int:
    spec = cmd if isinstance(cmd, dict) else {"argv": cmd}
    argv = spec.get("argv")
    if argv is None:
        argv = [bash_exe(), "-c", spec["shell"]]
    cwd = spec.get("cwd") or str(ctx.repo)
    log.write(f"\n$ {' '.join(map(str, argv))}   (cwd {cwd})\n".encode())
    log.flush()
    proc = subprocess.Popen(argv, cwd=cwd, stdout=log, stderr=subprocess.STDOUT, env=child_env(spec.get("env"), ctx),
                            **console_child.child_kwargs(redirected=True))
    rc, how = row_watchdog.watch(proc, log, row or Path(str(argv[1] if len(argv) > 1 else argv[0])).name, timeout, where="pc_run")
    if how == "timeout":
        log.write(f"\n[pc_run] TIMEOUT after {timeout}s\n".encode())
    return rc


@contextlib.contextmanager
def lane_gpu_slot(label: str, wait_s: int):
    """The XTX's host-lease slot around a launch pc_run makes itself (the toy exe). Harness rows never call this: run_smoke and
    run_visual_capture lease the same slot, and a second holder in the parent would deadlock them. Yields False when the wait ran out."""
    old = os.environ.get("MC2_VK_DEVICE")
    os.environ["MC2_VK_DEVICE"] = "AMD"     # host_lease.device_hint() reads this to pick the XTX slot (the only GPU since 12-16)
    t0 = time.monotonic()
    got = False
    try:
        try:
            host_lease.acquire(label, timeout_s=wait_s)
            got = True
            print(f"[pc_run] XTX lease slot taken for {label} (waited {time.monotonic() - t0:.0f}s)", flush=True)
        except host_lease.HostLeaseBusy as exc:
            print(f"[pc_run] XTX lease wait ran out for {label}: {exc}", flush=True)
        yield got
    finally:
        if got:
            host_lease.release()
            print(f"[pc_run] XTX lease slot released after {label}", flush=True)
        if old is None:
            os.environ.pop("MC2_VK_DEVICE", None)
        else:
            os.environ["MC2_VK_DEVICE"] = old


_WHOSE_LAST = [None]


def whose_mc2() -> int:
    """whose_mc2.py exit code (0 free, 3 owner game, 4 lane game; -1 when the script is missing); printed."""
    p = OPS / "whose_mc2.py"
    if not p.is_file():
        print("[pc_run] whose_mc2.py not found; continuing", flush=True)
        return -1
    r = console_child.run_console(subprocess.run, [PY, str(p)], capture_output=True, text=True)
    tail = (r.stdout or "").strip().splitlines()[-1:] or [""]
    if r.returncode == _WHOSE_LAST[0]:   # polled while a row waits: one line per change, not one per look
        return r.returncode
    _WHOSE_LAST[0] = r.returncode
    print(f"[pc_run] whose_mc2 rc={r.returncode} {tail[0][:160]} ({'owner game running: game rows wait for it (one GPU, the owner\'s)' if r.returncode == 3 else 'no owner game'})", flush=True)
    return r.returncode


OWNER_POLL_S = 10.0


def owner_game_reason() -> str:
    """'' when no owner game runs, else what was seen: whose_mc2 (rc 3) or the scan every game launch waits on (host_lease.owner_engines).
    Either one blocks, so pc_run is never looser than the gate beside it."""
    if whose_mc2() == 3:
        return "owner game running (whose_mc2 rc 3)"
    engines = host_lease.owner_engines()
    return "owner game running: " + ", ".join(f"{img} pid {pid}" for pid, img in engines) if engines else ""


GROUP_ROWS = ("smoke-lite", "capture:", "seq:", "screen:", "mission-load:", "saveload")   # short games on the lane install, each through a harness
CHECKING_ROWS = ("smoke-lite", "mission-load:", "saveload")   # those that go through run_smoke and its install checks
GROUP_START_S = host_lease.GROUP_START_S   # no further game starts under a hold this old: with a median game of 51 s [launch-history 12-22] the card goes back in about 3 min
TIMING_ROWS = ("perf:", "gpu-passes")   # a measurement is never reused: it says how fast the PC was then


def groupable(s: Step) -> bool:
    return s.kind == "game" and not s.needs_toy and not s.prep and s.row.startswith(GROUP_ROWS)


class CardGroup:
    """The card for a lane's games that follow each other on one install. Until 12-22 every game joined the line at its end again: 148 of 188 lane games
    came within 2 min of the lane's last one and waited 254 of the 340 min [launch-history 03:47 to 11:45]. A group asks once, after the install checks,
    which need no card. A waiting merge gets the card between two games (host_lease._yield_batch, at the next launch), the owner's game as soon as it is
    seen, other lanes after GROUP_START_S. A merge's own rows never come here: they go first anyway."""

    def __init__(self, ctx: Ctx, lock_wait: int, checks: bool):
        self.ctx, self.lock_wait, self.checks = ctx, lock_wait, checks
        self.tag, self.coherent = "", None

    def held_s(self) -> float | None:
        """Age of our hold, or None when it is gone (idle, or past its limit). A merge that had the card in between starts it anew."""
        rec = next((r for _, r in host_lease._records() if r and r.get("batch") == self.tag), None) if self.tag else None
        return host_lease._age(rec, "since", unknown=0.0) if rec else None

    def enforce(self, row: str) -> None:
        """pc_run's coherence gate, once per state of the install: between two games of a group nothing is read again while the card stands still."""
        now = install_seal.take(self.ctx.install)
        if not install_seal.same(self.coherent, now):
            deploy_coherence_gate.enforce(self.ctx.install, f"pc_run row {row}", None)
            self.coherent = now

    def ready(self) -> bool:
        """run_smoke's install checks, before the card is asked for. False: no group; each run says for itself what is wrong."""
        if not self.checks:
            return True
        with open(self.ctx.out / "install-check.log", "ab") as log:
            return run_cmd({"argv": [PY, "scripts/run_smoke.py", "--check-only", "--exe", self.ctx.exe, "--gpu", LANE_GPU], "env": self.env()}, self.ctx, log, 900) == 0

    def env(self, last: bool = False) -> dict:
        """`last`: no game of the group follows this command, so its tool gives the card back when the game has ended (host_lease.game_over)."""
        return {install_seal.CHECKED_ENV: str(self.ctx.out / "install-checked.json"), **({host_lease.BATCH_ENV: self.tag} if self.tag else {}),
                **({host_lease.LAST_GAME_ENV: self.tag} if self.tag and last else {})}

    def before(self, more: bool) -> str:
        """The next game may start now; `more`: another one follows it. -> '' or why the card was not to be had."""
        age = self.held_s()
        if age is None:
            self.tag = ""
        elif age >= GROUP_START_S:
            self.give_back("other lanes get their turn")
        if self.tag or not more or not self.ready():
            return ""
        tag = f"{host_lease.LANE_GROUP}{re.sub(r'[^A-Za-z0-9_.-]', '-', self.ctx.repo.name)}-{os.getpid()}"
        try:
            host_lease.hold(tag, timeout_s=self.lock_wait, log=lambda m: print(m, flush=True))
        except host_lease.HostLeaseBusy as exc:
            return f"gave up after {self.lock_wait} s: host game lease: {exc}"
        self.tag = tag
        print(f"[pc_run] card taken for the games that follow ({tag})", flush=True)
        return ""

    def give_back(self, why: str) -> None:
        if self.tag:
            age = self.held_s()
            host_lease.release_batch(self.tag)
            print(f"[pc_run] card given back after {age:.0f}s: {why}" if age is not None else f"[pc_run] the card was already given back; {why}", flush=True)
            self.tag = ""


def unknown_name(row: str, ctx: Ctx) -> str:
    """'' or the mission, screen or timing scene of `row` that does not exist. A mission counts when the smoke list or a file of the install (or its mods) has it."""
    kind, _, rest = row.partition(":")
    if kind == "screen":
        import screen_shot   # scripts/
        try:
            screen_shot.parse_screen(rest)
        except ValueError as exc:
            return str(exc)
        return ""
    if kind == "perf":
        import profile_4k   # scripts/
        gone = [n for n in profile_4k.scene_names(perf_parts(rest)[0]) if not profile_4k.known_scene(n)]
        return f"no timing scene {', '.join(gone)}; known: {', '.join(profile_4k.ALL_SCENES)}, and every stock mission mc2_01 to mc2_24" if gone else ""
    if kind not in ("capture", "seq", "determinism", "saveload", "mission-load") or not rest:
        return ""
    from smoke_lib import manifest
    known = {e.stem for e in manifest.parse_manifest(ctx.repo / "tests" / "smoke" / "smoke_missions.txt")}
    dirs = [ctx.install / "data" / "missions", ctx.repo / "data" / "missions", *ctx.install.glob("mods/*/data/missions")]
    gone = [m for m in rest.partition(":")[0].split(",") if m not in known and not any((d / f"{m}{x}").is_file() for d in dirs for x in (".fit", ".pak"))]
    return f"no mission {', '.join(gone)} in tests/smoke/smoke_missions.txt or in the install" if gone else ""


def preflight(steps: list, ctx: Ctx) -> list:
    """What would fail later for sure, found before the build and the card: rows nobody can run, missions, screens, scenes and bookmark files that are not
    there, settings no code reads, two rows that would write one folder."""
    bad = [f"row {s.row}: {s.note}" for s in steps if s.kind == "unsupported"]
    bad += [f"row {s.row}: {why}" for s in steps if s.kind != "unsupported" and (why := unknown_name(s.row, ctx))]
    names, folders = {}, {}
    for s in steps:
        if folders.setdefault(s.name, s.row) != s.row:
            bad.append(f"row {s.row}: same log and folder ({s.name}) as row {folders[s.name]}")
        for c in s.cmds:
            argv = [str(a) for a in c.get("argv", [])] if isinstance(c, dict) else []
            for flag, value in zip(argv, argv[1:]):
                if flag == "--bookmarks" and not Path(value).is_file():
                    bad.append(f"row {s.row}: no bookmark file {value}")
                elif flag == "--env-declare":
                    names.setdefault(value.partition("=")[0], s.row)
            arms = [value for flag, value in zip(argv, argv[1:]) if flag == "--arm"]
            if arms:
                import profile_4k   # scripts/: the timing tool's own rules (two arms, own labels, MC2_ settings)
                try:
                    for _, env, _ in profile_4k.parse_arms(arms):
                        names.update({k: s.row for k in env if k not in names})
                except ValueError as exc:
                    bad.append(f"row {s.row}: {exc}")
    for name, row in names.items():
        try:
            git(ctx.repo, "grep", "-q", "-w", "-F", "-e", name, "--", ":!*.md", ":!docs")
        except subprocess.CalledProcessError as exc:
            if exc.returncode == 1:   # 1 = no hit; anything else is git's own trouble and no verdict
                bad.append(f"row {row}: no code in this tree reads the setting {name}")
    return bad


class OwnerGameWait:
    """One wait budget per run for the owner's game: merge-1220-150808 and -202332 probed once, refused the save row at once and shrank a green
    stack, while the gate beside them waited 442 s for the same game and passed. A spent budget leaves one look per later row."""

    def __init__(self, budget_s: float):
        self.budget_s, self.left = budget_s, float(budget_s)
        self.on_busy = None   # called with the reason when the owner's game is seen: a group gives the card back at once

    def clear(self, row: str) -> str:
        """'' when the row may launch, else why it may not (after the wait)."""
        seen, t0 = [""], time.monotonic()

        def ready() -> str:
            seen[0] = owner_game_reason()
            if seen[0] and self.on_busy:
                self.on_busy(seen[0])
            return seen[0]
        ok = bounded_wait.wait_until(ready, "host game lease", self.left, poll_s=OWNER_POLL_S, log=lambda m: print(m, flush=True))
        self.left = max(0.0, self.left - (time.monotonic() - t0))
        return "" if ok else f"gave up after {self.budget_s:.0f} s: host game lease: {seen[0]}; {row} not run"


def bootstrap_cmds(install: Path, seed: Path = None) -> tuple:
    """-> (pre_steps, deploy_args) for an install that does not exist yet. The lane-rules method: scripts/make-isolated-deploy.py hardlinks the
    read-only data/cache from the lean seed (about 8 GB private, the pak stays a private copy) where deploy_payload --bootstrap-from makes
    11-12 GB of real copies. No seed, or an install dir that already holds anything: the old deploy_payload path / plain deploy."""
    seed = SEED if seed is None else seed
    if (install / "mc2.exe").is_file() or not seed.is_dir():
        return [], []
    if (seed / ".deployed_manifest.csv").is_file() and not install.exists():
        return [[PY, "scripts/make-isolated-deploy.py", "--from", str(seed), "--to", str(install)]], []
    return [], ["--bootstrap-from", str(seed)]


def ensure_built(ctx: Ctx, need_toy: bool, dry: bool) -> int:
    """Build HEAD (ninja_build) and deploy it to the lane install (deploy_payload). 1 when a ninja_build step fails (the tree does not compile: a red tree,
    never infra), RC_INFRA (3) when anything else fails (deploy, bootstrap)."""
    ctx.out.mkdir(parents=True, exist_ok=True)
    with open(ctx.out / "build.log", "ab") as log:
        steps = [[PY, "scripts/ninja_build.py", f"-j{ctx.jobs}"]]
        if need_toy:
            steps.append([PY, "scripts/ninja_build.py", "mc2_toy_scene", f"-j{ctx.jobs}"])
        pre, extra = bootstrap_cmds(ctx.install)
        steps += pre
        steps.append([PY, "scripts/deploy_payload.py", str(ctx.install), "--ninja", "--allow-new-target", *extra])
        for s in steps:
            if dry:
                print("  would run: " + " ".join(s))
                continue
            t0 = time.monotonic()
            rc = run_cmd({"argv": s}, ctx, log, 7200)
            print(f"[pc_run] {' '.join(Path(s[1]).name if i == 1 else a for i, a in enumerate(s))[:100]} rc={rc} secs={time.monotonic() - t0:.0f}", flush=True)
            if rc:
                return 1 if Path(s[1]).name == "ninja_build.py" else RC_INFRA
        if not dry and not merge_jobs():
            name_stray_stock(ctx.repo, ctx.install, lambda m: (print(m, flush=True), log.write((m + "\n").encode())))
    if not dry and merge_jobs():
        snapshot_for_gate(ctx)
    return 0


def name_stray_stock(repo: Path, install: Path, say, seed: Path | None = None) -> None:
    """Lane only, right after the deploy: is the install's data what this checkout's determinism and saveload baselines were recorded on? 12-22: a stray
    partisan.ini stopped 218 and 970 hours later, at their last rows. It only says so, with the names of the files that differ from the seed: nothing in an
    install is written here, because an edit that a deploy kept looks the same."""
    import sim_determinism as sd  # noqa: PLC0415
    from gate_proc import data_fingerprint_check  # noqa: PLC0415
    from smoke_lib.paths import seed_near  # noqa: PLC0415
    try:
        verdict, why = data_fingerprint_check(str(repo), install=str(install))
        if verdict != "FAIL":
            return
        seed, odd = Path(seed or seed_near(install)), []
        for tree in sd.FINGERPRINT_TREES:
            sizes = [{f.relative_to(d).as_posix(): f.stat().st_size for f in (d / tree).rglob("*") if f.is_file()} for d in (install, seed)]
            odd += [rel for rel in sorted(sizes[0].keys() | sizes[1].keys()) if sizes[0].get(rel) != sizes[1].get(rel)
                    and not rel.endswith((".cookstamp", ".biome.fit")) and ".beauty/" not in rel
                    and not (tree == "data/tgl" and rel.lower().endswith(sd.PACKED_RENDER_ONLY_EXTS))]
        more = f" and {len(odd) - 20} more" if len(odd) > 20 else ""
        say(f"[pc_run] NOTE install data is not what the determinism and saveload baselines were recorded on: {why}. Those rows will fail on it, unless this "
            f"branch changes that data and its baselines. Files unlike {seed}: {', '.join(odd[:20]) + more or 'none by size'}. If they are no work of this branch, "
            + (f"put the install back to the seed: py -3 scripts/make-isolated-deploy.py --from {seed} --to {install} --for {branch_name(repo) or 'detached'}, then the same rows"
               if is_place_install(install.name) else f"use the standing install of this place: the same rows with --install {lane_install_root() / place_in_use(repo)}" if place_in_use(repo) else
               f"{install} is no lane's: nothing there is yours to delete; run the rows in a lane install" if is_protected_install(install.name) else
               f"delete {install} and run the same rows again: they make it new"))
    except (OSError, ValueError, KeyError, StopIteration) as ex:
        say(f"[pc_run] install data not checked: {ex}")


def snapshot_for_gate(ctx: Ctx) -> None:
    """Merge only: right after the deploy (install still pristine) save it as merge_gate's deployed seed, so the gate's own deploy stage hits
    gate_reuse.deployed_seed instead of redeploying the same HEAD payload (825 s measured 12-14). Best effort: a miss only costs the redeploy."""
    try:
        import gate_reuse  # noqa: PLC0415
        gate_reuse.save_deployed(ctx.install, ctx.repo, ctx.sha)
    except Exception as ex:  # noqa: BLE001 - never fail the rows over a cache write
        print(f"[pc_run] gate seed not saved: {ex}", flush=True)


def prep_valsum(ctx: Ctx, log) -> int:
    bad = 0
    summary = []
    for mode in ("sync", "best-practices"):
        for bm in ("mc2_01_saved_205644", "mc2_10_saved_204523"):
            d = ctx.out / f"val_{mode}_{bm}"
            cmd = [PY, "tools/visual_verify/capture.py", "--install", str(ctx.install), "--bookmarks", bm, "--duration", "300", "--env-declare", f"MC2_VULKAN_VALIDATION={mode}", "--out", str(d)]
            rc = run_cmd({"argv": cmd, "env": {**GPU_ENV, "MC2_SMOKE_ARTIFACT_ROOT": str(ctx.out / "smokes" / "valsum")}}, ctx, log, 1500)   # leases itself
            lines = [ln for f in d.rglob("*") if f.is_file() for ln in f.read_text(errors="replace").splitlines() if "VK_VALIDATION v1" in ln] if d.is_dir() else []
            err = sum("severity=error" in ln for ln in lines)
            hz = sum("SYNC-HAZARD" in ln for ln in lines)
            live = any("id=layer_enabled" in ln for ln in lines)
            summary.append(f"=== {mode} {bm} total={len(lines)} err={err} hazard={hz} layer_live={live} capture_rc={rc}")
            if rc != 0 or not live or err or hz:   # a capture that crashed or timed out after logging layer_enabled proves nothing
                bad = 1
    (ctx.out / "valsum.txt").write_text("\n".join(summary) + "\n")
    log.write(("\n".join(summary) + "\n").encode())
    return bad


#: The log line of a before side that tools/main_build.py had ready.
KEPT_BUILD = "[pc_run] ab: nothing to compile, the merge's own build is kept:"
#: The before side of an ab row builds here. 12-22 23:30: a new tree per commit in the scratch root lay outside the compile cache's fixed roots, so
#: configure_ninja refused every ab row (lane 1091). This root is in that list since before the pools, so older commits build in it too; its first user,
#: the nightly gate, ended 12-17. It stays: a turn writes only the files that differ.
AB_TREE = "A:/Games/mc2-nightly"  # drive-path: ok fixed PC cache identity (configure_ninja.SCCACHE_FIXED_ROOTS)


@contextlib.contextmanager
def ab_turn(folder, wait_s: int):
    """One ab row at a time uses `folder` (the before tree, or the before install of one lane install). The lock ends with its process."""
    from smoke_lib import host_os  # noqa: PLC0415
    Path(folder).parent.mkdir(parents=True, exist_ok=True)
    with open(f"{folder}.ab-lock", "ab+") as fh, host_os.file_lock(fh, f"an ab row's turn in {folder}", wait_s):
        fh.truncate(1)   # behind the locked byte: who holds it, for main_build's refusal
        fh.write(f"pid {os.getpid()}, {Path(sys.argv[0]).name} in {Path.cwd().as_posix()}, since {time.strftime('%H:%M')}".encode())
        fh.flush()
        try:
            yield
        finally:
            fh.truncate(1)


def prep_ab(step: Step, ctx: Ctx, log) -> int:
    """The ab row's result. What git or the disk refuses (an unknown ref, a tree or lock file nobody can read) ends this row, not the run."""
    try:
        return _prep_ab(step, ctx, log)
    except TimeoutError as exc:
        log.write(f"[pc_run] ab: {exc}\n".encode())
        return RC_LOCK_TIMEOUT
    except (OSError, subprocess.CalledProcessError) as exc:
        log.write(f"[pc_run] ab: {exc}\n{getattr(exc, 'stderr', None) or ''}\n".encode())
        return RC_INFRA


def _prep_ab(step: Step, ctx: Ctx, log) -> int:
    """ab:<ref>[=marks][@WxH]: the before ref builds in AB_TREE, both arms capture on the XTX, ab.py compares."""
    body = step.row[3:]
    res = ""
    m = re.search(r"@(\d+x\d+)$", body)
    if m:
        res, body = m.group(1), body[:m.start()]
    ref, _, marks = body.partition("=")
    marks = marks or AB_MARKS
    before_sha = git(ctx.repo, "rev-parse", "--verify", ref + "^{commit}")
    wt = Path(AB_TREE)
    ainst = ctx.install.parent / f"{ctx.install.name}-abbefore"
    if ctx.install.name.lower().endswith("-b") and is_place_install(ctx.install.name):
        log.write(f"[pc_run] ab: {ctx.install} is where the before build goes; run the row in the place's first install\n".encode())
        return RC_INFRA
    if place := place_in_use(ctx.repo) or (ctx.install.name if is_place_install(ctx.install.name) and not place_of_tree(ctx.repo) else ""):
        ainst = ctx.install.parent / f"{place}-b"   # the place's second install stays; the next baseline writes only what differs
    log.write(f"[pc_run] ab before={before_sha[:8]} tree={wt} install={ainst}\n".encode())
    wait_s = 600 if ctx.lock_wait is None else ctx.lock_wait
    with ab_turn(ainst, wait_s):   # from the deploy to the cleanup: two runs of one lane have the same before install
        try:
            with ab_turn(wt, wait_s):
                rc = _ab_before(ctx, log, wt, ainst, before_sha)
            return rc or _ab_compare(ctx, log, ainst, marks, res)
        finally:
            _ab_cleanup(log, ainst)


def _ab_cleanup(log, ainst: Path) -> None:
    """DISK-G-RCA-1211: the before install (~8-12 GB) is deleted when the row ends."""
    if ainst.name.endswith("-abbefore") and ainst.parent in (INSTALL_ROOT, lane_install_root(), *map(Path, LANE_INSTALL_ROOTS)) and ainst.is_dir():
        shutil.rmtree(ainst, ignore_errors=True)
        log.write(f"[pc_run] ab cleanup: removed {ainst}\n".encode())


def _ab_before(ctx: Ctx, log, wt: Path, ainst: Path, before_sha: str) -> int:
    """The before commit, built and deployed. Everything in the tree but its build folder is made equal to the commit first: a deploy also ships
    cooked files that git ignores (data/textures/vehicle_pbr/*.ktx2), and those of another commit would be compared as if they were this one's."""
    rc = 0
    if not (wt / ".git").exists():
        rc = run_cmd(["git", "-C", str(ctx.repo), "worktree", "add", "--detach", str(wt), before_sha], ctx, log, 600)
    elif changed := git(wt, "status", "--porcelain", "--untracked-files=no"):
        log.write(f"[pc_run] ab: {wt} has uncommitted changes, nothing touched:\n{changed[:600]}\n".encode())
        return RC_INFRA
    else:
        console_child.drop_links(wt)   # git clean would empty the folder a junction points at
        rc = (run_cmd(["git", "-C", str(wt), "clean", "-ffdx", "-e", "/build64-ninja/"], ctx, log, 600)   # first: a file it removes could be in the checkout's way
              or run_cmd(["git", "-C", str(wt), "checkout", "-q", "--detach", before_sha], ctx, log, 600))
    if rc:
        return RC_INFRA
    import standing_install  # noqa: PLC0415
    try:   # the before tree is detached and may be older than this rule, so its own deploy would not clean up after the last lane
        deploy = wt / "scripts/deploy_payload.py"
        if not deploy.is_file() or standing_install.COMPAT_KEY not in deploy.read_text(encoding="utf-8", errors="replace"):
            standing_install.drop_packs(ainst)
        standing_install.hand_over(ainst, branch_name(ctx.repo), say=lambda m: log.write(f"[pc_run] {m}\n".encode()), force=True)   # nor after this lane's last use
    except SystemExit as ex:
        log.write(f"[pc_run] ab: {ex}\n".encode())
        return RC_INFRA
    sub = Ctx(wt, ainst, ctx.out, ctx.jobs, lock_wait=ctx.lock_wait)
    pre, extra = bootstrap_cmds(ainst)
    deploy = [PY, "scripts/deploy_payload.py", str(ainst), "--ninja", "--allow-new-target", *extra]
    import main_build   # tools/
    with main_build.build_for(before_sha, wt) as kept:   # a main that a merge built is not built again (12-23: 19 times a day)
        if kept:
            log.write(f"{KEPT_BUILD} {kept}\n".encode())
        steps = [*pre, [*deploy, "--build-dir", str(kept)]] if kept else [[PY, "scripts/ninja_build.py", f"-j{ctx.jobs}"], *pre, deploy]
        for s in steps:
            if run_cmd({"argv": s, "cwd": str(wt), "env": {"MC2_NO_SYMBOL_ARCHIVE": "1"} if kept else None}, sub, log, 7200):
                return RC_INFRA
    return 0


def _ab_compare(ctx: Ctx, log, ainst: Path, marks: str, res: str) -> int:
    out_a, out_b = ctx.out / "ab" / "a", ctx.out / "ab" / "b"
    res_args = [] if not res else ["--env-declare", f"MC2_WIDTH={res.split('x')[0]}", "--env-declare", f"MC2_HEIGHT={res.split('x')[1]}"]
    for inst, out in ((ainst, out_a), (ctx.install, out_b)):
        rc = run_cmd({"argv": [PY, "tools/visual_verify/capture.py", "--install", str(inst), "--bookmarks", marks, *res_args, "--out", str(out)],
                      "env": {**GPU_ENV, "MC2_SMOKE_ARTIFACT_ROOT": str(ctx.out / "smokes" / "ab")}}, ctx, log, 1500)   # leases itself; both arms are one run
        if rc:
            return rc
    return run_cmd([PY, "tools/visual_verify/ab.py", "--compare-only", str(out_a), str(out_b), "--allow-data-delta", "--out-root", str(ctx.out / "ab" / "compare")], ctx, log, 900)


def verdict_code(row: str, rc: int, logtext: str) -> int:
    if rc and row.startswith(("determinism:", "saveload")) and re.search(r"baseline FAIL no baseline at|check: no baseline for", logtext):
        return RC_NO_BASELINE
    return rc


def run_rows(rows: list, repo: Path, **kw) -> int:
    cap = row_watchdog.LEASE_PAUSE_MAX_S
    try:
        return _run_rows(rows, repo, **kw)
    finally:
        row_watchdog.LEASE_PAUSE_MAX_S = cap


def _run_rows(rows: list, repo: Path, *, install: Path | None = None, jobs: int | None = None, dry_run: bool = False, lock_wait: int | None = None,
             no_build: bool = False, fresh: bool = False) -> int:
    if lock_wait is None:   # here and not in main(): box_run calls this directly
        lock_wait = 600 if merge_jobs() else LANE_LOCK_WAIT_S
    repo = Path(repo)
    sha = git(repo, "rev-parse", "HEAD")
    branch = git(repo, "rev-parse", "--abbrev-ref", "HEAD")
    # A detached tree (wt-pool-NN, maintools, merge trees) keeps ONE install named after the worktree, so a new sha redeploys into it
    # incrementally instead of making a new 11 GB detached-<sha8> install per sha (DISK-G-RCA-1211 F3).
    leaf = branch.split("/")[-1] if branch not in ("", "HEAD") else (re.sub(r"[^A-Za-z0-9._-]", "_", repo.name).strip("._") or f"detached-{sha[:8]}")
    nonce = uuid.uuid4().hex
    out = PROOFS / re.sub(r"[^A-Za-z0-9._-]", "_", repo.name) / sha[:8] / nonce
    ctx = Ctx(repo, Path(install) if install else lane_install(leaf, repo), out, jobs or int(os.environ.get("MC2_BUILD_JOBS") or merge_jobs() or pc_profile.jobs()), sha, nonce)
    steps = [plan(r, ctx) for r in rows]
    print(f"[pc_run] repo={repo.name} branch={branch} sha={sha[:12]} install={ctx.install} jobs={ctx.jobs} reports={out}", flush=True)
    if dry_run:
        for s in steps:
            print(f"[pc_run] row={s.row} kind={s.kind} build={'yes' if s.needs_build else 'no'}" + (f" note: {s.note}" if s.note else ""))
            for c in s.cmds:
                spec = c if isinstance(c, dict) else {"argv": c}
                print("    " + (" ".join(map(str, spec["argv"])) if "argv" in spec else "bash -c " + spec["shell"]) + (f"  env {spec['env']}" if spec.get("env") else ""))
            if s.prep:
                print(f"    (prep: {s.prep})")
        if any(s.needs_build for s in steps):
            ensure_built(ctx, any(s.needs_toy for s in steps), True)
        return 0
    lane = merge_jobs() is None
    game_ctx = replace(ctx, lock_wait=lock_wait) if lane else ctx
    if lane:
        row_watchdog.LEASE_PAUSE_MAX_S = max(row_watchdog.LEASE_PAUSE_MAX_S, 3.0 * lock_wait)   # one run may wait for the line, the owner's game and its install folder
    bad = preflight(steps, ctx) if lane and len(steps) > 1 else []
    if bad:
        print("[pc_run] REFUSED before the build, nothing ran:\n" + "\n".join(f"    {b}" for b in bad), flush=True)
        return RC_UNSUPPORTED
    out.mkdir(parents=True, exist_ok=True)
    dirty = tree_dirty(repo)
    (out / "run.json").write_text(json.dumps({"repo": str(repo), "branch": branch, "sha": sha, "dirty": bool(dirty)}), encoding="utf-8")   # provenance for main_run_proof
    if dirty:
        print("[pc_run] note: uncommitted changes are built and tested as-is; the exe fingerprint is tagged -dirty (untracked files enter the receipt key too)", flush=True)
    t0 = time.monotonic()
    results = []
    tree = tree_key(repo)
    rtree = runtime_tree_key(repo)

    def tree_of(s) -> str:   # a row on the built game is keyed on the game inputs (+ the exe sha); every other row on the whole tree
        return rtree if s.needs_build else tree
    reused = {}   # id(step) -> receipt

    def game_id() -> str:
        """The game a row ran on: the exe, and for a lane also the rest of its install (data, mods, options.cfg), which no commit describes. The deploy's
        own two lists are left out: a deploy that changed no file may write them again."""
        if not lane:
            return exe_sha(ctx.exe)
        seal = install_seal.take(ctx.install)
        if not seal or seal["marker"] is not None:   # not readable, or a deploy at work: equal to nothing
            return uuid.uuid4().hex
        return exe_sha(ctx.exe) + "|" + install_seal.check_key({"files": seal["files"], "options": seal["hashes"].get("options.cfg")})

    def find_reuse(pending: list) -> None:
        if fresh:
            return
        exe = game_id() if any(s.needs_build for s in pending) else ""
        stamped = None   # the install exe embeds HEAD (read once per pass, only when a game row is pending)
        for s in pending:
            if s.kind == "unsupported" or id(s) in reused or s.row.startswith(TIMING_ROWS):
                continue
            rp = receipt_path(ctx, step_key(s, ctx, tree_of(s), exe))
            try:
                rec = json.loads(rp.read_text(encoding="utf-8"))
            except (OSError, ValueError):
                continue
            if rec.get("rc") == 0 and rec.get("row") == s.row and rec.get("tree") == tree_of(s):
                if s.needs_build:
                    if stamped is None:
                        stamped = exe_at_head(ctx.exe, ctx.sha)
                    if not stamped:   # same game inputs, but the exe is stamped with another commit: relink + deploy first (merge-1217-153443)
                        print(f"[pc_run] row={s.row} PASS receipt not reused: install exe does not embed HEAD {ctx.sha[:12]} (relink first)", flush=True)
                        continue
                reused[id(s)] = rec

    find_reuse(steps)   # before the build: an unchanged exe + tree can skip the build when every row that needs it is reused
    if lane:
        try:
            host_lease._launch_queue().refuse_extra(rows=[s.row for s in steps if id(s) not in reused], root=str(out))
        except host_lease.HostLeaseBusy as exc:
            print(f"[pc_run] {exc}", flush=True)
            return RC_UNSUPPORTED
    if any(s.needs_build and id(s) not in reused for s in steps) and not no_build and not any(s.kind == "unsupported" for s in steps if len(steps) == 1):
        rc = ensure_built(ctx, any(s.needs_toy and id(s) not in reused for s in steps), False)
        if rc:
            print(f"[pc_run] {'BUILD' if rc == 1 else 'DEPLOY'} FAILED (see build.log)", flush=True)
            (out / "rows.tsv").write_text(f"build\t{rc}\n")
            return rc
    find_reuse([s for s in steps if id(s) not in reused])   # the build may have produced the exe a receipt was keyed on
    owner_wait = OwnerGameWait(lock_wait)
    done = {}
    saved = []

    group = CardGroup(game_ctx, lock_wait, any(s.row.startswith(CHECKING_ROWS) for s in steps)) if lane else None
    owner_wait.on_busy = group.give_back if group else None

    def run_step(s, more: bool = False) -> None:
        t1 = time.monotonic()
        rc = 0
        if id(s) in reused:
            rec = reused[id(s)]
            print(f"[pc_run] row={s.row} reused PASS receipt (same tree {tree[:12]}) saved={rec.get('secs', 0):.0f}s log={rec.get('log')}", flush=True)
            done[id(s)] = 0
            saved.append(rec.get("secs", 0))
            return
        if s.kind == "unsupported":
            print(f"[pc_run] row={s.row} NOT SUPPORTED on the PC: {s.note}", flush=True)
            done[id(s)] = RC_UNSUPPORTED
            return
        row_ctx = game_ctx if s.kind == "game" else ctx
        if s.kind == "game" and not s.needs_toy:
            try:   # HARD STOP: exe vs shaders/data from different commits (MC2_ALLOW_INCOHERENT_DEPLOY=1 overrides, logged)
                if group:
                    group.enforce(s.row)
                else:
                    deploy_coherence_gate.enforce(ctx.install, f"pc_run row {s.row}", None)
            except SystemExit as e:
                done[id(s)] = int(e.code or 2)
                return
        blocked = owner_wait.clear(s.row) if s.kind == "game" else ""
        if not blocked and group and groupable(s):
            blocked = group.before(more)
        cmds = [dict(c, env={**(c.get("env") or {}), **group.env(last=not more and c is s.cmds[-1])}) for c in s.cmds] if group and groupable(s) else s.cmds
        if blocked:
            (out / f"{s.name}.log").write_text(f"[pc_run] {blocked}\n", encoding="utf-8")
            print(f"[pc_run] row={s.row} rc={RC_LOCK_TIMEOUT} {blocked}", flush=True)
            done[id(s)] = RC_LOCK_TIMEOUT
            return
        logpath = out / f"{s.name}.log"
        # The build row's log IS ensure_built's build.log (ninja + deploy output): append, never truncate it (merge-1217-011201: 0 bytes).
        with open(logpath, "ab" if s.row == "build" else "wb") as log:
            if s.note:
                log.write(f"[pc_run] {s.note}\n".encode())
            if s.prep == "valsum":
                rc = prep_valsum(row_ctx, log)
            elif s.prep == "ab":
                rc = prep_ab(s, row_ctx, log)
            elif s.kind == "game" and s.needs_toy:
                with lane_gpu_slot(s.row, lock_wait) as got:
                    if not got:
                        rc = RC_LOCK_TIMEOUT
                    else:
                        for c in s.cmds:
                            rc = run_cmd(c, row_ctx, log, s.timeout)
                            if rc:
                                break
                        lost = host_lease.lost_lease()
                        if lost:                 # it ran beside whoever has the card now: no pass, no receipt
                            log.write(f"[runner] VOID: {s.row} lost the host game lease ({lost}); no verdict, run it again\n".encode())
                            rc = host_lease.VOID_RC
            elif s.kind == "cpu":
                with own_temp(s, ctx) as own:
                    for c in own:
                        rc = run_cmd(c, ctx, log, s.timeout)
                        if rc:
                            break
            else:
                for c in cmds:
                    rc = run_cmd(c, row_ctx, log, s.timeout)
                    if rc:
                        break
        text = logpath.read_text(errors="replace")
        rc = verdict_code(s.row, rc, text)
        tailsel = [ln for ln in text.splitlines() if re.search(r"DEPLOY_FINGERPRINT|PASS|FAIL|result=|^\| mc2_", ln)][:6]
        print(f"[pc_run] row={s.row} rc={rc} secs={time.monotonic() - t1:.0f} log={logpath}", flush=True)
        for ln in tailsel:
            print("    " + ln[:200], flush=True)
        done[id(s)] = rc
        if rc == 0 and s.kind != "unsupported" and not s.row.startswith(TIMING_ROWS):
            rp = receipt_path(ctx, step_key(s, ctx, tree_of(s), game_id() if s.needs_build else ""))
            rp.parent.mkdir(parents=True, exist_ok=True)
            rp.write_text(json.dumps({"row": s.row, "rc": 0, "tree": tree_of(s), "sha": sha, "secs": time.monotonic() - t1, "log": str(logpath)}), encoding="utf-8")

    def run_in_order(rows: list) -> None:
        """The main thread's rows. The card stays with a group only from one of its games to the next."""
        todo = [s for s in rows if id(s) not in reused]
        try:
            for s in rows:
                after = todo[todo.index(s) + 1:][:1] if s in todo else []
                if group and s in todo and not groupable(s):
                    group.give_back("the next row is no game of the group")
                run_step(s, more=bool(after) and groupable(after[0]))
        finally:
            if group:
                group.give_back("no further game")

    import threading

    def guarded(group: list) -> None:
        """A worker thread that dies must not leave its rows without a verdict (the main thread would KeyError past them): record RC_INFRA for every
        row that never finished, so the run ends as an infrastructure failure instead of a missing result."""
        for x in group:
            try:
                run_step(x)
            except Exception as ex:  # noqa: BLE001 - recorded as the row's infra verdict
                print(f"[pc_run] row={x.row} worker crashed: {type(ex).__name__}: {ex}", flush=True)
                done.setdefault(id(x), RC_INFRA)
    # Clones cost ~140 s each (parallel, disk-bound; MEASURED 12-14): worth it only beside game rows to overlap with, else serial is faster.
    sim, rest = sim_row_split(steps) if merge_jobs() and any(s.kind == "game" for s in steps) else ([], steps)
    sim = [s for s in sim if id(s) not in reused]   # lazy: a reused row needs no clone, and no clone is made when every sim row is reused
    clones = []
    workers = []
    if len(sim) >= 2:   # a single sim row gains nothing from a clone
        rest = [s for s in steps if s not in sim]

        def run_sim() -> None:   # one clone (~8.8 GB written, ~100 s), then the sim rows one after another on it, overlapping the game rows
            with open(out / "sim.clone.log", "ab") as clog:
                made = clone_install_for(sim, ctx, clog)
            if made:
                clones.append(made)
            guarded(sim)
        t = threading.Thread(target=run_sim, name="pc_run-sim")
        t.start()
        workers.append(t)
    else:
        rest = steps
    try:
        side, main_steps = overlap_split(rest)
        if side and runs_beside(main_steps):
            t = threading.Thread(target=lambda: guarded(side), name="pc_run-cpu-rows")
            t.start()
            workers.append(t)
            run_in_order(main_steps)
        else:
            run_in_order(rest)
    finally:   # every row worker joins BEFORE our scratch clone goes (a main-thread exception must not delete it under a running sim row)
        for t in workers:
            t.join()
        for d in clones:
            if d.name == ctx.install.name + "-sim" and d != ctx.install:
                release_sim_clone(d)
        if clones:
            seed_restamp.restamp(log=lambda m: print(m, flush=True), gone=ctx.install)  # clone deletes bumped the seed's ChangeTime
    results = [(s.row, done[id(s)]) for s in steps]
    (out / "rows.tsv").write_text("".join(f"{r}\t{c}\n" for r, c in results))
    bad = [c for _, c in results if c]
    final = RC_UNSUPPORTED if any(c == RC_UNSUPPORTED for _, c in results) and len(bad) == sum(c == RC_UNSUPPORTED for _, c in results) else \
        (RC_LOCK_TIMEOUT if RC_LOCK_TIMEOUT in bad else RC_NO_BASELINE if RC_NO_BASELINE in bad else 1 if bad else 0)
    if saved:
        print(f"[pc_run] reused {len(saved)}/{len(results)} rows, saved ~{sum(saved):.0f}s", flush=True)
    print(f"[pc_run] verdict={'PASS' if not bad else 'FAIL'} rows={len(results)} total={time.monotonic() - t0:.0f}s reports={out}", flush=True)
    return final


def check_merge_binding(raw_args, repo, expect_head, merge: bool) -> str | None:
    """-> why the run must not start, else None. A merge run must name its repo and expected HEAD explicitly; any run that names --expect-head must match it."""
    flags = [x for x in raw_args if isinstance(x, str)]
    if merge:
        if not any(x == "--repo" or x.startswith("--repo=") for x in flags):
            return "MC2_BOX_MERGE=1 requires an explicit --repo <the merge slot worktree> (the default is the tool's own checkout)"
        if not expect_head:
            return "MC2_BOX_MERGE=1 requires --expect-head <stack sha>"
    if expect_head:
        try:
            head = git(Path(repo), "rev-parse", "HEAD")
        except Exception as ex:  # noqa: BLE001
            return f"cannot read HEAD of {repo}: {ex}"
        if not head.startswith(expect_head.lower()):
            return f"{repo} HEAD is {head[:12]}, expected {expect_head[:12]} (wrong checkout?)"
    return None


def run_as_job(name: str, args: list, head: str = "") -> int:
    """The same command as a detached job, waited for here. Meant for a Bash call with run_in_background: the lane ends its turn or goes on, and this
    process wakes it with the result. Stopped at the Bash limit, it leaves the job running. `head`: the commit the rows are for, part of the command: the
    same rows after a new commit are another job, not the one that still tests the old commit."""
    import detached_job   # tools/
    cmd = [PY, str(Path(__file__).resolve()), *(["--expect-head", head] if head else []), *args]
    print(f"[pc_run] job {name} runs on its own; if this command is stopped first: py -3 tools/detached_job.py wait {name}", flush=True)
    st = detached_job.start(cmd, name=name)   # starts it, or finds the one that runs under this name; under one lock, so two callers cannot both start
    if st["cmd"] != cmd:
        print(f"[pc_run] REFUSED: job {name} is still running other rows or another commit ({' '.join(map(str, st['cmd'][2:]))}); wait for it or take another name", flush=True)
        return 2
    began, st = st["started"], detached_job.wait(name) or st
    rc, secs = st["rc"] if st["state"] == "done" else 125, int((st.get("ended") or time.time()) - began)   # 125: lost, as detached_job.run says it
    try:
        lines = Path(st["log"]).read_text(encoding="utf-8", errors="replace").splitlines()
    except (OSError, TypeError, KeyError):
        lines = []
    start = max((i for i, ln in enumerate(lines) if ln.startswith("[pc_run] repo=")), default=0)   # a job name's log is appended to
    print("\n".join(ln[:240] for ln in lines[start:] if re.match(r"\[pc_run\] (repo=|row=.* (rc|reused|NOT)|verdict=|reused|REFUSED|BUILD|DEPLOY|card )|    (row|no) ", ln)))
    if rc and not any("verdict=" in ln for ln in lines[start:]):   # it ended before any row had a verdict: show how
        print("\n".join(lines[-15:]))
    print(f"[pc_run] job {name} rc={rc} secs={secs} log={(st or {}).get('log')}", flush=True)
    return rc


def main(argv=None) -> int:
    if argv is None and len(sys.argv) > 1 and sys.argv[1] == "--main-run-proof":   # --main-run-proof <run dir> <main sha>: may this run be cited as base-red/green at main?
        return main_run_proof_main(sys.argv[2:])
    try:   # lane builds run BELOW_NORMAL off the game cores from birth; children inherit (scripts/smoke_lib/lane_pin.py)
        from smoke_lib import lane_pin
        lane_pin.pin_self(__file__)
    except Exception:  # noqa: BLE001 a pin failure never fails a build
        pass
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--repo", default=str(ROOT), help="worktree to build/test. A merge run (MC2_BOX_MERGE=1) must pass it explicitly with --expect-head")
    ap.add_argument("--expect-head", help="refuse to run unless <repo> HEAD starts with this sha (merge-1216-012159 spent 29 min on the tool checkout's HEAD instead of the stack)")
    ap.add_argument("--install", help="lane install (default: INSTALL_ROOT/<branch leaf>)")
    ap.add_argument("-j", dest="jobs", type=int, help="build jobs (default: scripts/pc_profile.py, 4 at 8 cores)")
    ap.add_argument("--dry-run", action="store_true", help="print each row's commands and the build steps, run nothing")
    ap.add_argument("--no-build", action="store_true", help="the install already holds HEAD's exe")
    ap.add_argument("--lock-wait", type=int, help=f"seconds to wait for the XTX before a row ends as LOCK_TIMEOUT (default: a merge 600, a lane {LANE_LOCK_WAIT_S})")
    ap.add_argument("--fresh", action="store_true", help="ignore PASS receipts: rerun every row (default reuses a PASS from the same tree)")
    ap.add_argument("--job", metavar="NAME", help="run as the detached job NAME and wait for it: for a Bash call with run_in_background, which then wakes the lane")
    ap.add_argument("rows", nargs="+")
    a = ap.parse_args([x for x in (argv if argv is not None else sys.argv[1:]) if x != "--"])
    bad = check_merge_binding(argv if argv is not None else sys.argv[1:], a.repo, a.expect_head, os.environ.get("MC2_BOX_MERGE") == "1")
    if bad:
        print(f"[pc_run] REFUSED: {bad}", file=sys.stderr, flush=True)
        return 2
    if a.job:
        args = list(argv if argv is not None else sys.argv[1:])
        at = next(i for i, x in enumerate(args) if x == "--job" or x.startswith("--job="))
        del args[at:at + (1 if "=" in args[at] else 2)]
        return run_as_job(a.job, args, "" if a.expect_head else git(Path(a.repo), "rev-parse", "HEAD"))
    if not a.dry_run:   # owner 12-16: the G: scratch SSD died; refuse before building rather than write onto whatever drive holds the letter
        from smoke_lib import drive_guard
        try:
            drive_guard.check(Path(a.install) if a.install else lane_install_root(), drive_guard.FAST)
            drive_guard.check(PROOFS, drive_guard.BULK)
        except drive_guard.DriveRefused as ex:
            print(f"[pc_run] REFUSED: {ex}", file=sys.stderr, flush=True)
            return 2
    return run_rows(a.rows, Path(a.repo), install=Path(a.install) if a.install else None, jobs=a.jobs, dry_run=a.dry_run, lock_wait=a.lock_wait, no_build=a.no_build, fresh=a.fresh)


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Run the merge gate for a staged candidate on the farm laptop, pull the evidence and payload back.

PC side (orchestrator):   py -3 tools/laptop_gate.py W [--reseed] [-- <extra merge_gate args>]
--reseed refreshes a stale PC lean seed from the published install before the normal laptop sync and gate.
Scheduled: py -3 tools/laptop_gate.py nightly (Sundays weekly), or W -- --nightly.
Scheduled runs build nifty, publish dated isolated verdicts, and never pack a promotion payload.
  Host: one ssh probe with a 10 s connect timeout; a laptop that does not answer moves the same rows to the PC (pc_nightly).
  1. push claude/stage-W (and nifty) to the persistent laptop clone  C:/mc2gate/drv/A/Games/mc2-main
  2. over ssh: build there (warm Ninja tree, cold the first time), run merge_gate.py --full against the laptop install
  3. pull gate-verdict.json, gate.log, summary.json and the payload delta (tar of every manifest file that differs from
     the PC's published v0.4) with sha256 checks into E:/mc2-live/proofs/laptop-gate/W/
Then, on PASS (orchestrator only):
  py -3 tools/lane_merge.py --promote W --verdict <pulled>/gate-verdict.json
  py -3 scripts/deploy_payload.py --target game --from-payload <pulled>/payload

The laptop has no A:/E: drive, so the remote half substs A: and E: onto C:/mc2gate/drv/{A,E}; merge_gate.py then runs
unchanged with its hard-coded paths. The laptop's v0.4 and _lean-seed are junctions to C:/mc2gate/install.
Remote half: this same file, uploaded to C:/mc2gate/bin, run as `--remote <step>`.

ONE laptop job: sim-sensitive diffs add the six sim rows; mission diffs add only promoted rows, on the SAME
  deployed candidate the gate just verified, so the payload and sim manifests are identical by construction; the sim result is merged
  into summary.json as "sim" and a red sim fails the run. --no-sim skips it. The run itself is a detached job (tools/detached_job.py,
  state in <scratch root>/jobs/laptop-gate-W.json): if the launching session dies it keeps going; a relaunch re-attaches, and
  `py -3 tools/detached_job.py wait laptop-gate-W` resumes the wait.
Determinism + saveload rerun alone (rerun-only; the full run already did this), after a run (or --keep-candidate) left the deployed candidate:
  py -3 tools/laptop_gate.py W --sim [--sim-rows determinism-mc2_01,saveload-mc2_10] [--sim-pair] [--dry-run]
  No push, build or capture: the laptop runs merge_gate.sim_plan() (merge_gate's OWN determinism-mc2_01/03/10/24 and saveload-mc2_03/10
  step definitions: same args, --mask, tick ranges) on a stock copy of the gate's deployed candidate (_gate-reuse/deployed), under the
  farm queue lock. Results land in <proofs>/laptop-gate/W/sim/ and a "sim" key in that window's summary.json; exit 0 only when every row is
  green. --dry-run prints the command list and runs nothing. The clone must still be at the stage tip the gate deployed (else a clear error).
Every run (and --sim) also mirrors the PC's E:/mc2-ref/campaign-mods (MechCommanderOmnitech, mco-compat; the sources of --keep-candidate's
  mods and of merge_gate's MC2_GATE_MODS_SOURCE default) into the laptop's drv/E/mc2-ref/campaign-mods, size+mtime-synced and idempotent.
  It only reads the PC folder; nothing is written under A:/Games/mc2-opengl.
"""
import argparse, csv, hashlib, importlib.util, json, os, re, shutil, subprocess, sys, tarfile, time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
# The remote half runs from C:/mc2gate/bin alone: every module it imports (module level, plus r_run's queue_lock) is a HELPER,
# repo-relative, that provision() uploads next to it (scripts/tests/test_laptop_gate.py fails when an import is missing).
HELPERS = ("scripts/console_child.py", "tools/farm/queue_lock.py")
try:
    import console_child  # noqa: E402  (BELOW_NORMAL + CREATE_NO_WINDOW for every child)
except ImportError as exc:
    sys.exit(f"laptop_gate: helper missing next to {__file__} ({exc}); run laptop_gate.py from the PC, which provisions "
             f"{', '.join(HELPERS)} into C:/mc2gate/bin")

HOST = os.environ.get("MC2_LAPTOP_HOST") or "Kaitlyn@192.168.68.81"  # static IP (owner 12-10); MC2_LAPTOP_HOST overrides
KEY = "C:/SPB_Data/.ssh/mc2farm_ed25519"
G = "C:/mc2gate"
REPO = G + "/drv/A/Games/mc2-main"
INSTALL = G + "/install"
PC_V04 = Path("A:/Games/mc2-opengl/mc2-win64-v0.4")
if "--remote" not in sys.argv:  # remote helpers run without the repository package tree
    from smoke_lib.paths import INSTALL_ROOT, PROOF_ROOT, SCRATCH_ROOT
    PC_SEED = Path(INSTALL_ROOT) / "_lean-seed"
    PROOFS = Path(PROOF_ROOT) / "laptop-gate"
    PC_TMP = Path(os.environ.get("MC2_LANE_SCRATCH", SCRATCH_ROOT + "/gatelaptop"))
STOCK_MISSIONS = G + "/stock-missions"
MODS_SRC = Path("E:/mc2-ref/campaign-mods")   # merge_gate.CANDIDATE_MODS_SOURCE on the PC (EROOT + /mc2-ref/campaign-mods)
MODS_DST = G + "/drv/E/mc2-ref/campaign-mods"   # the same path under the laptop's MC2_GATE_EROOT
MODS_NAMES = ("MechCommanderOmnitech", "mco-compat")   # merge_gate.CANDIDATE_MODS
CATALOG = "docs/assets/catalog.json"
CATALOG_DST = "drv/E/mc2-archive-2026-10/asset-modernize/" + CATALOG  # scifi_kit counts.CATALOG
PC_REPO = Path("A:/Games/mc2-maintools")  # drive-path: ok PC-side fallback for untracked cooked assets (detached origin/main; A:/Games/mc2-main is parked)


def optional_cooked(rel):
    """True when `rel` (clone-relative) is a cooked_outputs.json single-file row with required=false."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import cooked_outputs
    return any(rel == r["out"] or rel.endswith("/" + r["out"])
               for r in cooked_outputs.load()["unpinned"] if not r.get("required"))


def cooked_extra(kind, repo=None):
    """Gitignored deploy inputs whose cook sources exist only on the PC, from tools/cooked_outputs.json (PC half only: the remote half
    in C:/mc2gate/bin has no manifest). kind 'published': the laptop clone gets the published v0.4 copies (without them the laptop
    deploy omits and then prunes them, and compare-captures fails on the cliffs and concrete, W129 run 3: MAD 0.20/0.52). kind
    'worktree': the PC worktree copy, the published v0.4 predates it (grass turf normal, W147; the tree upscale sidecars, W138h)."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import cooked_outputs
    return cooked_outputs.provision_paths(kind, str(repo or Path(__file__).resolve().parents[1]))
# flip_evaluator: compare-captures' FLIP columns (no cp315 wheel: build the sdist under vcvars64 with CC=CXX=cl, not MinGW)
PACKAGES = ("numpy", "PIL", "scipy", "skimage", "pefile", "pytest", "flip_evaluator")
GIT_BASH = "C:/Program Files/Git/bin/bash.exe"
JOBS = "A:/Games/mc2-ops/JOBS"   # kit_payload.build_importer reads it at this path (A: is subst'd on the laptop)
SSH_OPTS = ["-i", KEY, "-o", "BatchMode=yes", "-o", "LogLevel=ERROR", "-o", "ServerAliveInterval=30"]


def env():
    return dict(os.environ, HOME="C:/SPB_Data")


def ssh(cmd, check=True, stream=False):
    argv = ["ssh", *SSH_OPTS, HOST, cmd]
    if stream:
        r = subprocess.run(argv, env=env(), **console_child.child_kwargs())
        out = ""
    else:
        r = subprocess.run(argv, env=env(), capture_output=True, text=True, **console_child.child_kwargs(redirected=True))
        out = r.stdout
    if check and r.returncode:
        sys.exit(f"laptop_gate: ssh failed rc={r.returncode}: {cmd[:120]}\n{getattr(r, 'stderr', '') or ''}")
    return r.returncode, out


def laptop_probe(timeout_s=10, tries=1, pause_s=5, sleep=time.sleep):
    """Bounded ssh probe -> (ok, detail). detail keeps ssh's own stderr (or the OSError) of the last failed try, so an unreachable
    laptop is diagnosed from the log instead of a bare 'laptop-unreachable' (RCA 12-14 fix 1)."""
    argv = ["ssh", *SSH_OPTS, "-o", f"ConnectTimeout={timeout_s}", HOST, "exit 0"]
    detail = ""
    for i in range(max(1, tries)):
        if i:
            sleep(pause_s)
        try:
            r = subprocess.run(argv, env=env(), capture_output=True, text=True, **console_child.child_kwargs(redirected=True))
        except OSError as exc:
            detail = f"{type(exc).__name__}: {exc}"
            continue
        if r.returncode == 0:
            return True, ""
        detail = f"ssh rc={r.returncode}: {' '.join((getattr(r, 'stderr', '') or getattr(r, 'stdout', '') or '').split())[-300:]}"
    return False, detail


def laptop_reachable(timeout_s=10):
    """One bounded ssh probe: a laptop that is off, away or refuses the key costs the schedule 10 s, not ssh's own connect timeout."""
    ok, detail = laptop_probe(timeout_s)
    if not ok:
        print(f"laptop not reachable at {HOST} ({detail}); set MC2_LAPTOP_HOST", file=sys.stderr)
    return ok


def scp(src, dst, recursive=False):
    argv = ["scp", "-q", *(["-r"] if recursive else []), *SSH_OPTS, str(src), str(dst)]
    r = subprocess.run(argv, env=env(), **console_child.child_kwargs())
    if r.returncode:
        sys.exit(f"laptop_gate: scp failed: {src} -> {dst}")


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def remote_py(step, *args):
    return f'py -3 {G}/bin/laptop_gate.py --remote {step} ' + " ".join(args)


def remote_run_cmd(window, gate_args):
    """The remote run command; merge_gate args go after `--` (W130 run 1: without it the remote parse put `deploy` into the
    positionals and handed merge_gate `deploy --stages --keep-candidate`)."""
    return remote_py("run", window, *(["--", *gate_args] if gate_args else []))


# ---------------------------------------------------------------- laptop half

def r_subst():
    """A: and G: for this logon session (the laptop's D:/E: are a card reader, so E-paths use MC2_GATE_EROOT instead).
    G: holds the PC's E:/mc2-assets stock mirror that the kit_art contract row reads at hard-coded paths. Never I:."""
    for letter, target in (("A:", G + "/drv/A"), ("G:", G + "/drv/G")):
        os.makedirs(target, exist_ok=True)
        cur = subprocess.run(["subst"], capture_output=True, text=True, **console_child.child_kwargs(redirected=True)).stdout
        if any(line.upper().startswith(letter) for line in cur.splitlines()):
            continue
        subprocess.run(["subst", letter, target.replace("/", "\\")], check=True, **console_child.child_kwargs())


def junction(link, target):
    link = Path(link)
    if link.exists():
        return
    link.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["cmd", "/c", "mklink", "/J", str(link).replace("/", "\\"), str(target).replace("/", "\\")], check=True, capture_output=True,
                   **console_child.child_kwargs(redirected=True))


def r_init():
    Path(G, "tmp").mkdir(parents=True, exist_ok=True)
    Path(INSTALL).mkdir(parents=True, exist_ok=True)
    r_subst()
    # cmd.exe keeps git's single quotes around the repo path; this wrapper ignores its argument
    Path(G, "bin").mkdir(parents=True, exist_ok=True)
    Path(G, "bin/rp.cmd").write_text(f"@git receive-pack {REPO}\r\n")
    repo = Path(REPO)
    if not (repo / ".git").exists():
        repo.parent.mkdir(parents=True, exist_ok=True)
        console_child.run_console(subprocess.run, ["git", "clone", "-q", "C:/mc2lint/repo", str(repo)], check=True)
        console_child.run_console(subprocess.run, ["git", "-C", str(repo), "config", "receive.denyCurrentBranch", "ignore"], check=True)
    import shutil
    for sub in ("cmake", "lib"):   # untracked build deps, same recipe as C:/mc2lint/msvc.cmd
        dst = repo / "3rdparty" / sub
        if not dst.exists():
            shutil.copytree("C:/mc2lint/deps/" + sub, dst)
    ops = Path(G, "drv/A/Games/mc2-ops")
    ops.mkdir(parents=True, exist_ok=True)
    (ops / "JOBS").write_text("6\n")
    junction(G + "/drv/A/Games/mc2-opengl/mc2-win64-v0.4", INSTALL)
    junction(G + "/drv/E/mc2-installs/_lean-seed", INSTALL)
    Path(G, "drv/E/mc2-archive-2026-10/proofs").mkdir(parents=True, exist_ok=True)
    print("init ok; install has mc2.exe:", Path(INSTALL, "mc2.exe").exists())


def run(cmd, log, **kw):
    t = time.time()
    with open(log, "a", encoding="utf-8", errors="replace") as lf:
        r = subprocess.run(cmd, cwd=REPO, stdout=lf, stderr=subprocess.STDOUT, **console_child.child_kwargs(redirected=True, **kw))
    return r.returncode, round(time.time() - t, 1)


def gate_env():
    return dict(os.environ, TEMP=G + "/tmp", TMP=G + "/tmp", TMPDIR=G + "/tmp", PYTHONUTF8="1",
                MC2_KEEP_TEMP="1",   # A: is subst'd here, so console_child.scratch_env would move TEMP to the PC's scratch folder under drv/A, which no clean-up here covers
                MC2_BUILD_JOBS="3", MC2_BUILD_TOKENS="0", MC2_COMPILE_CACHE="0", MC2_GATE_EROOT=G + "/drv/E",
                MC2_ALLOW_COLD="1",   # the gate tree sits outside the sccache-covered roots by design; the harnesses stage (--compile-cache) would otherwise exit "[sccache] REFUSED"
                MC2_NO_CPU_PIN="1",   # CPU_SPLIT is the PC's 16-CPU split; on the 8-thread laptop it would pin 7 jobs to 4 CPUs
                # the laptop's only fixed drive is C: (its E: is a card reader): every E:-rooted gate path lives under drv/E
                MC2_GATE_REUSE_ROOT=G + "/drv/E/mc2-installs/_gate-reuse", MC2_STAGE_BASE=G + "/drv/E/mc2-installs",
                MC2_GATE_SEED_SNAPSHOT="1",   # laptop --sim reads the deployed seed this gate saves (gate_reuse: off by default on the PC, SSD-WEAR-1215)
                MC2_ISO_ALLOW_SYSTEM_DRIVE="1", MC2_STOCK_MISSIONS_DIR=STOCK_MISSIONS,
                MC2_GATE_HOST="laptop",   # tools/gate_hosts.json: mfc=no (CMake leaves EditRel out of the default build, the editor stage is SKIPPED)
                FXTEST_INSTALL_DATA=INSTALL + "/data",   # the seeded install's data/ carries the package .glb files (seed_glbs); the nightly package-chassis scan reads them
                MC2_HOST_INFRA_OK="1",   # check-contracts.sh: a row whose tool/data cannot exist here is reported INFRA (never PASS), not red
                # Git's usr/bin is not on the laptop PATH; bin/bash.exe is the wrapper that puts coreutils on it
                MC2_BASH=GIT_BASH)


def fast_red(log, e):
    """The laptop-environment reds that used to surface only after a full gate, in minutes, before merge_gate.py: the art/kit
    suite (W129 run 1: no catalog under drv/E, after 2.5 min of contracts) and the deploy row's shader inventory against the
    published install (W129 run 2: 'published shader inventory != HEAD build', after contracts + harnesses + capture-before)."""
    bad = []
    rc, s = run([sys.executable, "scripts/run_tools_tests.py", "--suite", "art", "--jobs", "3"], log, env=e)
    if rc:
        bad.append(f"art/kit suite rc={rc} ({s} s, see preflight.log)")
    sys.path.insert(0, REPO + "/scripts")
    import deploy_payload
    problems = deploy_payload.shader_inventory_problems(REPO, INSTALL)
    with open(log, "a", encoding="utf-8") as lf:
        lf.write("\n".join(problems or ["shader inventory OK"]) + "\n")
    bad += problems
    print("fast red: " + ("; ".join(bad) if bad else "OK"), flush=True)
    return bad


FARM_QUEUE_LOCK = "C:/mc2farm/queue.lock"   # the runner's lock: perf timing never overlaps this build + gate (p31)


def window_number(window):
    """Merge-window number from a window name: the leading digits ("138f" -> 138, "138g2" -> 138), None without any (the gate needs no number)."""
    m = re.match(r"\d+", window or "")
    return int(m.group()) if m else None


def scheduled(window):
    return window.startswith("nightly-")


NIGHTLY_SRC = "origin/main"            # PC ref the scheduled gate tests and the default --base
NIGHTLY_BRANCH = "claude/nightly-main"  # laptop-clone branch the bundle lands on


def gate_branch(window):
    return NIGHTLY_BRANCH if scheduled(window) else "claude/stage-" + window


def r_run(window, extra):
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import queue_lock   # uploaded next to this file by pc_main (tools/farm/queue_lock.py)
    with queue_lock.hold(FARM_QUEUE_LOCK, timeout=1200, log=lambda m: print("laptop_gate: " + m, flush=True)):
        return _r_run(window, extra)


ISOLATE_MAX_BYTES = 8 << 20


def isolate_install(install, repo=None):
    """Break every hardlink the guard would count in `install` (mutated-class files with st_nlink > 1) so deploy_payload's
    LINK_GUARD passes. gate_reuse.save_deployed snapshots the deployed install into _gate-reuse/deployed with hardlinks, so
    the next night's deploy into the same install saw 972 shared mods files (2026-12-13 nightly). Each shared file is copied
    to a sibling temp and os.replace()d over the entry: the new inode is private and the peer keeps the old one untouched.
    The guard is not weakened. Returns the number of files detached."""
    install = Path(install)
    if not install.is_dir():
        return 0
    spec = importlib.util.spec_from_file_location("check_hardlink_isolation",
                                                  Path(repo or REPO, "scripts", "check-hardlink-isolation.py"))
    guard = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(guard)
    n = 0
    rels = set(guard.iter_mutated_relpaths(install, deep=True))
    # The guard also counts the deploy's own payload rels (mods/*, data/tgl/*/cook.json ...), which no static class list covers
    # (2026-12-13 reruns named mods/magic-brain-1.45/* then data/tgl/128/cook.json): detach every shared file up to
    # ISOLATE_MAX_BYTES; the big read-only assets stay shared (the guard never counts them).
    for dirpath, _dirs, files in os.walk(install):
        for fn in files:
            f = Path(dirpath, fn)
            try:
                st = f.lstat()
            except OSError:
                continue
            if st.st_nlink > 1 and st.st_size <= ISOLATE_MAX_BYTES:
                rels.add(f.relative_to(install).as_posix())
    for rel in sorted(rels):
        f = install / rel
        try:
            if f.is_symlink() or not f.is_file() or f.stat().st_nlink <= 1:
                continue
            tmp = f.with_name(f.name + ".isolate-tmp")
            shutil.copy2(f, tmp)
            os.replace(tmp, f)
            n += 1
        except OSError as exc:
            print(f"isolate_install: could not detach {rel}: {exc}", flush=True)
    print(f"isolate_install: {install}: detached {n} hardlinked file(s)", flush=True)
    return n


def _r_run(window, extra):
    r_subst()
    out = Path(G, "out", window)
    # nothing from an earlier run may survive: a gate that dies before writing its verdict must leave no verdict to copy
    shutil.rmtree(out, ignore_errors=True)
    shutil.rmtree(Path(G, "drv/E/mc2-archive-2026-10/proofs/merge-gate", window), ignore_errors=True)
    out.mkdir(parents=True, exist_ok=True)
    branch = gate_branch(window)
    e = gate_env()
    sm = {"window": window, "host": "laptop"}
    git = lambda *a: console_child.run_console(subprocess.run, ["git", "-C", REPO, *a], capture_output=True, text=True, env=e)
    for step in (["checkout", "-q", "-f", branch], ["clean", "-fdq"]):   # no -x: build tree and deps survive
        r = git(*step)
        if r.returncode:
            sys.exit("remote git failed: " + r.stderr)
    head = git("rev-parse", "HEAD").stdout.strip()
    sm["head"] = head
    cold = not Path(REPO, "build64-ninja/build.ninja").exists()
    sm["cold_build"] = cold
    blog = out / "build.log"
    if cold:
        rc, s = run([sys.executable, "scripts/configure_ninja.py", "--no-compile-cache"], blog, env=e)
        sm["configure_seconds"] = s
        if rc:
            sm["error"] = "configure failed"
    if "error" not in sm:
        rc, s = run([sys.executable, "scripts/ninja_build.py"], blog, env=e)
        sm["build_seconds"], sm["build_rc"] = s, rc
        if rc:
            sm["error"] = "build failed"
    if "error" not in sm and not scheduled(window):
        sm["fast_red"] = fast_red(out / "preflight.log", e)
        if sm["fast_red"]:
            sm["error"] = "fast red: " + "; ".join(sm["fast_red"])
    if "error" not in sm:
        proof =G + "/drv/E/mc2-archive-2026-10/proofs/merge-gate/" + window
        if scheduled(window):
            isolate_install(G + "/drv/E/mc2-installs/merge-gate", REPO)   # the previous night's gate-reuse snapshot hardlinks it
        cmd = [sys.executable, "scripts/merge_gate.py", "--full",
               "--proofs-dir", proof, "--expect-head", head]
        if scheduled(window):
            sys.path.insert(0, REPO + "/scripts")
            import nightly_gate
            base = extra[extra.index("--base") + 1] if "--base" in extra else nightly_gate.nightly_base()
            if not base:
                raise RuntimeError("nightly needs a previous nifty-green window as --base")
            cmd += ["--isolated-verdict", "--install", G + "/drv/E/mc2-installs/merge-gate", "--keep-going", "--base", base, "--stages",
                    *nightly_gate.stage_names("--weekly" in extra)]
        if window_number(window) is not None:
            cmd += ["--window", str(window_number(window))]
        rc, s = run(cmd + extra, out / "gate.console.log", env=e)
        sm["gate_seconds"], sm["gate_rc"] = s, rc
        for name, dst in (("gate-verdict.json", "gate-verdict.json"), ("gate.log", "gate.log")):
            src = Path(G, "drv/E/mc2-archive-2026-10/proofs/merge-gate", window, name)
            if src.is_file():
                (out / dst).write_bytes(src.read_bytes())
        proof_dir = Path(G, "drv/E/mc2-archive-2026-10/proofs/merge-gate", window)
        for sub in EVIDENCE_DIRS:   # the capture images and A/B montages the orchestrator views before --publish
            if (proof_dir / sub).is_dir():
                shutil.copytree(proof_dir / sub, out / "evidence" / sub, dirs_exist_ok=True,
                                ignore=shutil.ignore_patterns("*.log", "*.exe", "*.dll", "*.pdb"))
        if (out / "gate-verdict.json").is_file():
            v = json.loads((out / "gate-verdict.json").read_text())
            sm["verdict"], sm["timings"] = v.get("verdict"), v.get("timings")
    (out / "summary.json").write_text(json.dumps(sm, indent=1))
    print(json.dumps({k: v for k, v in sm.items() if k != "timings"}))


# ---------------------------------------------------------------- port-smoke profile (RCA 12-14 section 4)
# One question: can this revision build and run the stock control mission (and one converted MC1 mission) on the 1050 Ti?
# No contracts, editor, dual-GPU, pixel history, mission sweeps, determinism or save matrices (those stay in the nightly gate).
PORT_GPU = "1050"
PORT_CONTROL = "mc2_01"
PORT_BOOKMARK = "mc2_01_saved_205644"
PORT_INSTALL = G + "/port-install"
PC_PORT_MISSIONS = Path(os.environ.get("MC2_PORT_INSTALL", "D:/mc2-installs/claude-mc1-port")) / "data" / "missions"  # drive-path: ok PC-side default install of the converted MC1 data (env override)
PORT_STAGE_TAR = G + "/tmp/port-missions.tar"
VALIDATION_RX = re.compile(r"\[VK_VALIDATION v1\] severity=error|Validation Error: \[")   # info (canary) and warning lines are not errors


def png_nonblank(path, min_std=2.0):
    """(ok, why): the screenshot exists, is not tiny, and is not one flat colour (a black/white frame has ~0 deviation)."""
    p = Path(path)
    if not p.is_file() or p.stat().st_size < 10_000:
        return False, f"{p} missing or under 10 KB"
    from PIL import Image, ImageStat
    with Image.open(p) as im:
        sd = max(ImageStat.Stat(im.convert("RGB")).stddev)
    return (sd >= min_std), f"stddev {sd:.1f} (min {min_std})"


PORT_STAGE_DIRS = ("data/missions", "data/missions/warriors", "data/campaign", "data/objects", "data/textures",
                   "data/tgl", "data/tgl/128", "data/tgl/512", "saved_bookmarks")   # the only folders a port stage may write (never an .fst or a pak under paks/)
PORT_POOL_FILES = "data/objects/mc1_pool_files.json"   # written by tools/mc1_convert/install_pool.py


def port_stage_ok(name):
    """True when an install-relative name may be staged: a file directly in one of PORT_STAGE_DIRS, no dot/drive/backslash parts, no .fst."""
    parts = name.split("/")
    return ("/".join(parts[:-1]) in PORT_STAGE_DIRS and not name.lower().endswith(".fst")
            and not any(not x or x.startswith(".") or "\\" in x or ":" in x for x in parts))


def port_stage_files(src, specs):
    """Install-relative names to stage for the converted MC1 missions (src = <port root>/data/missions): every <stem>.* file, the shared
    mc1*_*.abi scripts and warriors/mc1*_* brains (mc1_ base, mc1dm_ Desperate Measures), data/textures/<stem>.*, data/campaign/mc1*_*.fit
    and the stand-in units install_pool listed in PORT_POOL_FILES: each deploy puts the stock object2.pak back, without those units.
    saved_bookmarks/<stem>_*.json beside data/ are extra views to photograph (port_views).
    specs: stems and/or 'all' (every mc1*_* stem that has a .fit). A stem with no .fit raises SystemExit."""
    src = Path(src)
    root = src.parent.parent
    have = {p.stem for p in src.glob("mc1*_*.fit")} if src.is_dir() else set()
    if "all" in specs and not have:   # 'all' must never certify zero missions (only the stock control would run)
        sys.exit(f"port-smoke: --missions all found no converted mc1_*.fit in {src}")
    stems = sorted(have) if "all" in specs else list(dict.fromkeys(specs))
    for st in stems:
        if st not in have:
            sys.exit(f"port-smoke: no converted mission {st}.fit in {src}")
    files = [*src.glob("mc1*_*.abi"), *(src / "warriors").glob("mc1*_*"), *(root / "data/campaign").glob("mc1*_*.fit")]
    for st in stems:
        files += [*src.glob(st + ".*"), *(root / "data/textures").glob(st + ".*"), *(root / "saved_bookmarks").glob(st + "_*.json")]
    names = {p.relative_to(root).as_posix() for p in files if p.is_file()}
    pool = root / PORT_POOL_FILES
    if pool.is_file():
        names |= {rel for rel in [PORT_POOL_FILES, *json.loads(pool.read_text(encoding="utf-8"))["files"]] if port_stage_ok(rel) and (root / rel).is_file()}
    return stems, sorted(names)


def port_views(tar_path, missions):
    """Bookmark stems the staged tar brought for these missions (saved_bookmarks/<mission>_<view>.json); a stem ending in _hud keeps the HUD."""
    with tarfile.open(tar_path) as t:
        names = [m.name for m in t.getmembers() if m.isfile() and port_stage_ok(m.name)]
    return sorted(Path(n).stem for n in names if n.startswith("saved_bookmarks/") and any(Path(n).stem.startswith(s + "_") for s in missions))


def port_engine_verdict(play_text):
    """The engine's own last [MISSION_VERDICT v1] line from the mission log a play_mission run names ("log: <path>"), else "no verdict".
    play_mission rewrites the verdict of a run with a content warning to ERROR, which hid whether the mission was won."""
    tag = "[MISSION_VERDICT v1]"
    for log in reversed([ln[5:].strip() for ln in play_text.splitlines() if ln.startswith("log: ")]):
        lines = Path(log).read_text(errors="replace").splitlines() if Path(log).is_file() else []
        hit = next((ln[ln.index(tag):] for ln in reversed(lines) if tag in ln), None)
        if hit:
            return hit
    return "no verdict"


def port_stage_extract(tar_path, dest):
    """Extract the staged tar (install-relative names, PORT_STAGE_DIRS only) into the install dest; returns the file count. Replaces, never rewrites in place."""
    n = 0
    with tarfile.open(tar_path) as t:
        for m in t.getmembers():
            if not m.isfile() or not port_stage_ok(m.name):
                continue
            target = Path(dest, m.name)
            target.parent.mkdir(parents=True, exist_ok=True)
            target.unlink(missing_ok=True)
            with t.extractfile(m) as f, open(target, "wb") as o:
                shutil.copyfileobj(f, o)
            n += 1
    return n


def port_smoke_verdict(rows):
    """rows: [(name, ok, detail)] -> verdict dict. Any failed row is FAIL; when every failed row is 'infra:*' it is INFRA, not FAIL."""
    failed = [(n, d) for n, ok, d in rows if not ok]
    infra = [(n, d) for n, d in failed if n.startswith("infra:")]
    verdict = "PASS" if not failed else "INFRA" if len(infra) == len(failed) else "FAIL"
    return dict(verdict=verdict, rows=[dict(name=n, ok=ok, detail=d) for n, ok, d in rows], failed=[n for n, _ in failed])


def r_port_smoke(window, tokens):
    """Remote `port-smoke` step: tokens = BRANCH HEAD [--mission STEM]... Runs under the farm queue lock; writes out/<window>/port-smoke.json."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import queue_lock   # uploaded next to this file by provision()
    with queue_lock.hold(FARM_QUEUE_LOCK, timeout=1200, log=lambda m: print("laptop_gate: " + m, flush=True)):
        return _r_port_smoke(window, tokens)


def _r_port_smoke(window, tokens):
    r_subst()
    branch, expected = tokens[0], tokens[1]
    missions = [tokens[i + 1] for i, t in enumerate(tokens) if t == "--mission" and i + 1 < len(tokens)]
    out = Path(G, "out", window)
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True, exist_ok=True)
    e = gate_env()
    e.update(MC2_VULKAN_VALIDATION="1", MC2_SMOKE_ARTIFACT_ROOT=str(out / "smoke"))
    rows, sm = [], dict(window=window, host="laptop", branch=branch, expected_head=expected)
    git = lambda *a: console_child.run_console(subprocess.run, ["git", "-C", REPO, *a], capture_output=True, text=True, env=e)

    def row(name, ok, detail=""):
        rows.append((name, bool(ok), str(detail)[:300]))
        print(f"port-smoke {'PASS' if ok else 'FAIL'} {name}: {detail}", flush=True)
        return ok

    def finish():
        v = port_smoke_verdict(rows)
        v.update(sm, written=time.time())
        (out / "port-smoke.json").write_text(json.dumps(v, indent=1))
        print(json.dumps({k: v.get(k) for k in ("verdict", "failed", "head")}))
        return 0 if v["verdict"] == "PASS" else 1

    # 1. identity: the clone is at the staged tip, the GPU is the 1050 Ti, the seeded content is present
    ok = git("checkout", "-q", "-f", branch).returncode == 0 and git("clean", "-fdq").returncode == 0
    head = git("rev-parse", "HEAD").stdout.strip()
    sm["head"] = head
    if not row("infra:identity", ok and head == expected, f"head {head[:9]} expected {expected[:9]}"):
        return finish()
    gpus = subprocess.run(["wmic", "path", "win32_VideoController", "get", "name"], capture_output=True, text=True,
                          **console_child.child_kwargs(redirected=True)).stdout
    row("infra:gpu", PORT_GPU in gpus, " ".join(gpus.split())[:120])
    row("infra:content", Path(INSTALL, "data").is_dir(), f"{INSTALL}/data")
    if not all(ok for _, ok, _ in rows):
        return finish()
    # 2. build (warm tree; cold the first time)
    blog = out / "build.log"
    if "--clean-build" in tokens:
        shutil.rmtree(Path(REPO, "build64-ninja"), ignore_errors=True)
    cold = not Path(REPO, "build64-ninja/build.ninja").exists()
    sm["cold_build"] = cold
    if cold:
        rc, _ = run([sys.executable, "scripts/configure_ninja.py", "--no-compile-cache"], blog, env=e)
        if not row("configure", rc == 0, f"rc={rc}"):
            return finish()
    rc, secs = run([sys.executable, "scripts/ninja_build.py"], blog, env=e)
    sm["build_seconds"] = secs
    if not row("build", rc == 0, f"rc={rc} {secs}s cold={cold}"):
        return finish()
    # 3. deploy into the isolated port install (never the gate's v0.4 or the owner's installs)
    if not Path(PORT_INSTALL, "data").is_dir():
        rc, _ = run([sys.executable, "scripts/make-isolated-deploy.py", "--from", INSTALL, "--to", PORT_INSTALL], blog, env=e)
        if not row("install", rc == 0, f"rc={rc}"):
            return finish()
    rc, _ = run([sys.executable, "scripts/deploy_payload.py", PORT_INSTALL, "--ninja", "--allow-new-target"], blog, env=e)
    if not row("deploy", rc == 0, f"rc={rc}"):
        return finish()
    if "--staged" in tokens:
        try:
            n = port_stage_extract(PORT_STAGE_TAR, PORT_INSTALL)
        except (OSError, tarfile.TarError) as ex:
            n, why = 0, ex
        if not row("stage", n > 0, f"{n} files into {PORT_INSTALL}/data" if n else why):
            return finish()
    if "--chain" in tokens:   # port-chain: the campaign chain driver runs here, on the host its fence names (scripts/sweep_campaign.py)
        chain = tokens[tokens.index("--chain") + 1]
        extra = tokens[tokens.index("--chain-args") + 1].split(",") if "--chain-args" in tokens else []
        ce = {k: v for k, v in e.items() if k != "MC2_VULKAN_VALIDATION"}
        rc, secs = run([sys.executable, "scripts/sweep_campaign.py", "--chain", chain, "--exe", PORT_INSTALL + "/mc2.exe",
                        "--out", str(out / "chain"), *extra], out / "chain.log", env=ce)
        row(f"chain:{chain}", rc == 0, f"sweep_campaign rc={rc} {secs}s log={out / 'chain.log'}")
        return finish()
    # 4. missions (stock control first, then any converted one): mission ready, clean exit; the harness fails the row on validation errors
    for stem in [PORT_CONTROL, *missions]:
        slog = out / f"smoke-{stem}.log"
        rc, secs = run([sys.executable, "scripts/run_smoke.py", "--exe", PORT_INSTALL + "/mc2.exe", "--mission", stem,
                        "--duration", "20", "--keep-logs", "--allow-any-mission"], slog, env=e)
        row(f"mission:{stem}", rc == 0, f"run_smoke rc={rc} {secs}s log={slog}")
    bad = [f.name for f in (out / "smoke").rglob("*") if f.is_file() and f.suffix in (".log", ".txt")
           and VALIDATION_RX.search(f.read_text(errors="replace"))] if (out / "smoke").is_dir() else []
    # 4b. optional play-through (owner 12-16 17:24 "it can just launch and play mc1"): each converted mission is played to a result
    # by the headless player brain (tools/play_mission.py); the row carries the engine's [MISSION_VERDICT v1] line
    if "--play" in tokens:
        minutes = tokens[tokens.index("--play") + 1]
        # A headless play never confirms the validation layer, and play_mission then turns every verdict into ERROR; the smoke rows keep it on.
        pe = {k: v for k, v in e.items() if k != "MC2_VULKAN_VALIDATION"}
        for stem in missions:
            plog = out / f"play-{stem}.log"
            cmd = [sys.executable, "tools/play_mission.py", "--mission", stem, "--install", PORT_INSTALL, "--minutes", minutes,
                   "--allow-any-mission"] + (["--invulnerable"] if "--play-invulnerable" in tokens else [])
            drv = Path(PORT_INSTALL, "data", "missions", stem + ".drive.json")
            if "--drive" in tokens and drv.is_file():   # the converter's per-objective route (tools/mc1_convert/drive.py): the lance walks to what the script names
                route = json.loads(drv.read_text()).get(stem, {}).get("route")
                cmd += ["--goto", route] if route else []
            rc, secs = run(cmd, plog, env=pe)
            verdict = port_engine_verdict(plog.read_text(errors="replace") if plog.is_file() else "")
            sm.setdefault("play", {})[stem] = verdict
            row(f"play:{stem}", "verdict=" in verdict, f"{'driven' if '--goto' in cmd else 'undriven'} rc={rc} {secs}s {verdict}")
    row("validation", not bad, "clean" if not bad else "validation text in " + ", ".join(sorted(set(bad))[:5]))
    # 5. fresh nonblank gameplay screenshot from the stock control view
    shots = out / "shots"
    rc, _ = run([sys.executable, "tools/visual_verify/capture.py", "--install", PORT_INSTALL, "--bookmarks", PORT_BOOKMARK,
                 "--clean", "--out", str(shots)] + (["--allow-asset-drift"] if "--staged" in tokens else []), blog, env=e)   # the staged stand-in units differ from v0.4 on purpose
    pngs = sorted(shots.rglob("*.png"), key=lambda f: f.stat().st_mtime) if shots.is_dir() else []
    ok, why = png_nonblank(pngs[-1]) if pngs else (False, "no png")
    row("screenshot", rc == 0 and ok, f"capture rc={rc}; {why}")
    for view in port_views(PORT_STAGE_TAR, missions) if "--staged" in tokens else []:   # views of the converted missions
        vdir = out / "views" / view
        rc, _ = run([sys.executable, "tools/visual_verify/capture.py", "--install", PORT_INSTALL, "--bookmarks", view, "--out", str(vdir),
                     "--allow-asset-drift"] + ([] if view.endswith("_hud") else ["--clean"]), blog, env=e)
        got = [png_nonblank(f)[0] for f in vdir.rglob("*.png")] if vdir.is_dir() else []
        row(f"view:{view}", rc == 0 and bool(got) and all(got), f"capture rc={rc}; {len(got)} pictures, {sum(got)} not blank")
    # 6. clean shutdown: nothing of ours left running
    left = subprocess.run(["tasklist", "/FI", "IMAGENAME eq mc2.exe", "/FO", "CSV", "/NH"], capture_output=True, text=True,
                          **console_child.child_kwargs(redirected=True)).stdout
    row("shutdown", "mc2.exe" not in left, "no mc2.exe left" if "mc2.exe" not in left else left.strip()[:100])
    return finish()


def r_sim(window, tokens):
    """Remote `sim` step: merge_gate.sim_plan() rows on a stock copy of the gate's deployed candidate, under the farm queue lock."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import queue_lock   # uploaded next to this file by provision()
    with queue_lock.hold(FARM_QUEUE_LOCK, log=lambda m: print("laptop_gate: " + m, flush=True)):
        return _r_sim(window, tokens)


def sim_checkout(git, branch, expected_head=None):
    """Put the clone on `branch` for a sim run -> (head, problem). A sim result must name the staged window's head: a missing branch or a
    HEAD that is not the branch tip (W133 review P1-1) is a problem, never a run at whatever HEAD the clone happens to be on."""
    if git("rev-parse", "--verify", "-q", branch).returncode:
        return "", f"{branch} is missing on the laptop clone: push the staged window first (a sim must not run at another head)"
    tip_result = git("rev-parse", branch)
    tip = tip_result.stdout.strip()
    if tip_result.returncode or not expected_head or tip != expected_head:
        return "", f"{branch} tip {tip or '(none)'} is not the expected staged head {expected_head or '(missing)'}"
    if git("checkout", "-q", "-f", branch).returncode:
        return "", "remote git checkout failed for " + branch
    result = git("rev-parse", "HEAD")
    head = result.stdout.strip()
    if result.returncode or not head or head != tip:
        return head, f"laptop clone HEAD {head[:9] or '(none)'} is not {branch} ({tip[:9] or '(none)'})"
    return head, ""


def sim_args(tokens):
    """(rows, pair) from the remote `sim` tokens: row names plus --pair."""
    return [t for t in tokens if not t.startswith("-")], "--pair" in tokens


def _r_sim(window, tokens):
    r_subst()
    rows, pair = sim_args(tokens)
    e = gate_env()
    os.environ.update(e)   # merge_gate / gate_reuse read MC2_GATE_EROOT and MC2_GATE_REUSE_ROOT at import
    git = lambda *a: console_child.run_console(subprocess.run, ["git", "-C", REPO, *a], capture_output=True, text=True, env=e)
    branch = "claude/stage-" + window
    expected = next((t.split("=", 1)[1] for t in tokens if t.startswith("--expect-head=")), None)
    head, problem = sim_checkout(git, branch, expected)
    if problem:
        sys.exit("laptop_gate --sim: " + problem)
    out = Path(G, "out", window, "sim")
    shutil.rmtree(out, ignore_errors=True)   # nothing from an earlier sim run may survive; the gate's own out/<W> files stay
    out.mkdir(parents=True, exist_ok=True)
    sm = {"window": window, "host": "laptop", "head": head, "rows": {}, "pair": pair}
    sys.path.insert(0, REPO + "/scripts")
    import gate_reuse
    import merge_gate
    if not hasattr(merge_gate, "sim_plan"):
        sm["error"] = f"{REPO}/scripts/merge_gate.py at {head[:9]} has no sim_plan (stage the window from a tip that has it)"
    seed = None if "error" in sm else gate_reuse.deployed_seed(Path(REPO), head)
    if "error" not in sm and seed is None:
        sm["error"] = (f"no deployed candidate seed for {head[:9]} under {gate_reuse.CACHE_ROOT}: run the laptop gate (or --keep-candidate) "
                       f"for {window} first, and keep the clone at claude/stage-{window}")
    rc = 1
    if "error" not in sm:
        sm["seed"] = str(seed)
        sm["manifest_sha256"] = sha256(Path(seed) / ".deployed_manifest.csv")
        try:
            with merge_gate.stock_copy(seed, parent=Path(merge_gate.CANDIDATE_SEED).parent) as install:
                steps = merge_gate.sim_plan(install, out, rows, pair)
                sm["commands"] = {n: subprocess.list2cmdline(c) for n, c, _ in steps}
                merge_gate.ROW_RESULTS.clear()
                rc = merge_gate.execute_parallel(steps, head)
        except Exception as exc:  # noqa: BLE001 - recorded in the summary the PC pulls
            sm["error"] = f"{type(exc).__name__}: {exc}"
        sm["rows"] = {n: {k: r.get(k) for k in ("status", "seconds", "wait")} for n, r in merge_gate.ROW_RESULTS.items()}
    sm["rc"] = rc
    sm["verdict"] = sim_verdict(sm, [n for n, _, _ in steps] if "commands" in sm else [])
    (out / "summary.json").write_text(json.dumps(sm, indent=1))
    print(json.dumps({k: v for k, v in sm.items() if k != "commands"}))


def sim_verdict(sm, planned):
    """PASS only when the run had no error, rc 0, and every planned row reported a green status; else FAIL."""
    green = lambda st: st == "PASS" or st.startswith(("REUSED:", "PASS (perf_counter-only WARN", "PASS (load-timing WARN"))   # merge_gate.stage_passed
    rows = sm.get("rows", {})
    ok = "error" not in sm and sm.get("rc") == 0 and bool(planned) and all(green(str(rows.get(n, {}).get("status", ""))) for n in planned)
    return "PASS" if ok else "FAIL"


def manifest_rows(p):
    lines = Path(p).read_text(encoding="utf-8-sig").splitlines()[1:]
    return {r["relpath"]: r for r in csv.DictReader(lines)}


def manifest_delta(mine, theirs):
    """relpaths in manifest `mine` whose sha256 manifest `theirs` lacks."""
    return sorted(rel for rel, r in mine.items() if theirs.get(rel, {}).get("sha256") != r["sha256"])


def candidate_install(head=None, keep=False):
    """The gate's deployed candidate: a kept stock copy (<seed>-stock-*), --keep-candidate's merge-gate-candidate (only when
    `keep`: a non --keep-candidate run must not pack a leftover one, its manifest differs from the sim seed and promote refuses
    the identity mismatch), else the
    pristine deployed seed gate_reuse snapshots right after the candidate deploy (the stock copy is removed at cleanup).
    Never INSTALL: that is the published v0.4 the candidate is diffed against. With `head`, an install whose mc2.exe row was
    built from another commit is skipped (W138e: a merge-gate-candidate kept from an older run, src 6063ca51a, was packed as
    the payload of the 2247a9a73 gate; W138d hit the same leftover and moved it aside by hand)."""
    base = Path(G, "drv/E/mc2-installs")
    stock = sorted(base.glob("*-stock-*"), key=lambda p: p.stat().st_mtime, reverse=True) if base.is_dir() else []
    for p in (*stock, *([base / "merge-gate-candidate"] if keep else []), base / "_gate-reuse/deployed"):
        if (p / ".deployed_manifest.csv").is_file():
            src = (manifest_rows(p / ".deployed_manifest.csv").get("mc2.exe", {}).get("src_commit") or "").removesuffix("-dirty")
            if head and not (src and (head.startswith(src) or src.startswith(head))):
                print(f"laptop_gate pack: skipping {p}: mc2.exe src_commit {src or '(none)'} is not the gate head {head[:9]}")
                continue
            if head:
                print(f"candidate_install: {p} (src_commit {src[:12]} matches HEAD {head[:12]})", flush=True)
            return p
    sys.exit(f"laptop_gate pack: no candidate install with a .deployed_manifest.csv under {base}"
             + (f" built from {head[:9]}" if head else ""))


def clone_head():
    """The laptop clone's HEAD (the stage tip the gate built), or None when it cannot be read."""
    r = console_child.run_console(subprocess.run, ["git", "-C", REPO, "rev-parse", "HEAD"], capture_output=True, text=True)
    return r.stdout.strip() or None if r.returncode == 0 else None


def candidate_identity_problems(cand, seed=None):
    """[] unless the packed candidate's manifest differs from the sim seed's (promote binds the payload manifest to the sim
    summary, which hashes the seed): the mismatch costs a whole gate run, so say it before packing or before the gate starts."""
    seed = seed or (Path(G, "drv/E/mc2-installs/_gate-reuse/deployed") if Path(G, "drv/E/mc2-installs/_gate-reuse/deployed").is_dir() else None)
    if seed is None or Path(cand) == Path(seed):
        return []
    a, b = (Path(p, ".deployed_manifest.csv") for p in (cand, seed))
    if not (a.is_file() and b.is_file()) or sha256(a) == sha256(b):
        return []
    return [f"candidate {cand} manifest differs from the sim seed {seed}: promote will refuse the sim manifest identity "
            f"(remove a leftover merge-gate-candidate or run with --keep-candidate for both)"]


def r_pack(window, keep=False):
    """tar of every file in the candidate's manifest that differs from the PC's v0.4 manifest (in/<W>/pc.manifest.csv)."""
    out = Path(G, "out", window)
    cand = candidate_install(clone_head(), keep=keep)
    for line in candidate_identity_problems(cand):
        print("laptop_gate pack WARN: " + line, flush=True)
    delta = manifest_delta(manifest_rows(cand / ".deployed_manifest.csv"), manifest_rows(Path(G, "in", window, "pc.manifest.csv")))
    tarp = out / "payload.tar"
    with tarfile.open(tarp, "w") as tar:
        for rel in delta:
            tar.add(cand / rel, arcname="files/" + rel, recursive=False)
        tar.add(cand / ".deployed_manifest.csv", arcname=".deployed_manifest.csv")
    (out / "payload.sha256").write_text(f"{sha256(tarp)}  payload.tar\n{len(delta)} files\n")
    print(f"payload from {cand}: {len(delta)} files, {tarp.stat().st_size} bytes")


EVIDENCE_DIRS = ("before", "after", "ab")   # merge_gate proof subdirs holding the day/night captures and montages
SYNC_SKIP = {".seeded", ".tree-synced"}   # laptop-only markers (seed() and the first sha-mode sync)
# Runtime outputs any game run on either side rewrites (pipeline cache, vegetation diag), not inputs to a capture: W129 run 4's
# preflight failed because a PC run touched them between sync_tree's listing and its tar. debug_state/ holds per-session
# diagnostics (crash_content.jsonl is rewritten by every launch): W138's preflight failed on a v0.4 game started mid-sync.
SYNC_SKIP_RUNTIME = ("cache/", "veg_diag.txt", "debug_state/")


def tree_rows(root, sha=False):
    """Sorted "rel|size|mtime" rows for every file under root (links not followed); sha=True appends "|sha256"."""
    root, rows = Path(root), []
    for d, _, files in os.walk(root):
        for f in files:
            p = Path(d, f)
            rel = p.relative_to(root).as_posix()
            if rel in SYNC_SKIP or rel.startswith(SYNC_SKIP_RUNTIME):
                continue
            st = p.stat()
            rows.append(f"{rel}|{st.st_size}|{int(st.st_mtime)}" + (f"|{sha256(p)}" if sha else ""))
    return sorted(rows)


def tree_diff(src, dst):
    """(copy, touch, delete) relpaths making dst equal src. copy: missing in dst or different size/mtime (sha rows: different
    content); touch: sha rows with equal content and another mtime; delete: only in dst."""
    s = {r.split("|", 1)[0]: r.split("|")[1:] for r in src}
    d = {r.split("|", 1)[0]: r.split("|")[1:] for r in dst}
    # The laptop is NTFS (case-insensitive): a dst name differing from a src name only by case is the same file. Matching by
    # casefold keeps the delete from removing what the copy just placed (W148 run 1: mcl_cm_5.png / mcl_mn_4.png).
    dfold = {rel.casefold(): rel for rel in d}
    sfold = {rel.casefold() for rel in s}
    copy, touch = [], []
    for rel, (size, mt, *sh) in sorted(s.items()):
        o = d.get(rel) or d.get(dfold.get(rel.casefold(), ""))
        if o is None or o[0] != size or (sh and o[2:] != sh) or (not sh and o[1] != mt):
            copy.append(rel)
        elif o[1] != mt:
            touch.append(rel)
    return copy, touch, sorted(rel for rel in d if rel.casefold() not in sfold)


def tree_digest(rows):
    """"<count>:<sha256>" of the sorted size+mtime rows (sha columns dropped)."""
    rows = sorted("|".join(r.split("|")[:3]) for r in rows)
    return f"{len(rows)}:{hashlib.sha256(chr(10).join(rows).encode()).hexdigest()}"


def tree_problems(pc_rows, mine):
    """[] when the size+mtime listings match, else the digest mismatch plus the first 10 differing rows."""
    fold = lambda r: "|".join([r.split("|")[0].casefold(), *r.split("|")[1:3]])   # noqa: E731 (NTFS: case-only names are equal)
    a, b = (sorted(fold(r) for r in x) for x in (pc_rows, mine))
    if tree_digest(a) == tree_digest(b):
        return []
    diffs = sorted([f"pc-only {r}" for r in set(a) - set(b)] + [f"laptop-only {r}" for r in set(b) - set(a)],
                   key=lambda s: s.split(" ", 1)[1])
    return [f"install tree {tree_digest(b)} != PC v0.4 {tree_digest(a)}", *diffs[:10]]


def r_tree(sha="0", root=INSTALL, name="tree.txt"):
    """Write root's (default INSTALL) tree rows to tmp/<name> for the PC to fetch."""
    Path(G, "tmp", name).write_text("\n".join(tree_rows(root, sha == "1")) + "\n", encoding="utf-8")


def r_apply(listfile, root=INSTALL):
    """Apply "D|rel" (delete) and "T|rel|mtime" (set mtime) lines to root (default INSTALL)."""
    for line in Path(listfile).read_text(encoding="utf-8").splitlines():
        op, rel, *mt = line.split("|")
        if not rel.strip("./"):
            continue   # never the root itself
        p = Path(root, rel)
        if op == "D":
            p.unlink(missing_ok=True)
        elif op == "T":
            os.utime(p, (int(mt[0]), int(mt[0])))


def toolchain_problems(cn, e):
    """The executables and files configure_ninja/ninja_build/kit_payload.build_importer launch or read, resolved as they resolve them.
    Other deploy_payload children: sys.executable, git (PATH check), wmic (psutil fallback, failure tolerated), ldd (Linux only)."""
    need = {"VCVARS": cn.VCVARS, "NINJA": cn.NINJA, "JOBS file": JOBS}
    if e.get("MC2_COMPILE_CACHE") != "0":
        need["SCCACHE_EXE"] = cn.SCCACHE_EXE
    bad = [f"missing {k}: {v}" for k, v in need.items() if not Path(v).exists()]
    try:
        cn.find_cmake()
    except SystemExit:
        bad.append("missing cmake (find_cmake: VS2022 BuildTools or PATH)")
    return bad


def published_problems(src, published, tip, is_ancestor):
    """merge_gate's capture-before and stage_published read the published install (the laptop's v0.4 junction = INSTALL):
    its mc2.exe must be the PC's published v0.4 build and an ancestor of the stage tip, else the before-captures are stale."""
    if not src:
        return ["published install mc2.exe has no MC2FP1 fingerprint"]
    bad = []
    if published and not (src.startswith(published) or published.startswith(src)):
        bad.append(f"published install mc2.exe src {src} != the PC's published v0.4 {published} (laptop_gate refreshes it)")
    if tip and not is_ancestor(src, tip):
        bad.append(f"published install mc2.exe src {src} is not an ancestor of {tip}")
    return bad


def r_preflight(window="-", published=""):
    """Everything the stages need before a full run: Python packages, data roots, tools. Prints one line per problem."""
    import importlib
    import shutil
    bad = provision_problems()   # first: a missing helper or seed is a preflight red, never a mid-gate one
    for m in PACKAGES:   # import, not find_spec: a source-built extension can be present and still fail to load its DLLs
        try:
            importlib.import_module(m)
        except Exception as exc:  # noqa: BLE001
            bad.append(f"python package missing or broken: {m} ({exc})")
    for path, why in ((REPO + "/.git", "laptop clone"), (INSTALL + "/.seeded", "seeded install"),
                      (GIT_BASH, "MC2_BASH")):
        if not Path(path).exists():
            bad.append(f"missing {why}: {path}")
    bad += [f"tool not on PATH: {t}" for t in ("git", "tar") if not shutil.which(t)]
    r_subst()   # JOBS is read at A:/Games/mc2-ops/JOBS
    sys.path.insert(0, REPO + "/scripts")
    import configure_ninja
    bad += toolchain_problems(configure_ninja, gate_env())
    import exe_fingerprint
    fp = exe_fingerprint.parse_literal(Path(INSTALL, "mc2.exe").read_bytes()) if Path(INSTALL, "mc2.exe").is_file() else None
    tip = None if window in (None, "-") else gate_branch(window)
    bad += published_problems((fp or {}).get("sha"), published, tip,
                              lambda a, b: console_child.run_console(subprocess.run, ["git", "-C", REPO, "merge-base", "--is-ancestor", a, b]).returncode == 0)
    sys.path.insert(0, REPO + "/tools")
    from mc2data.stock_missions import resolve_missions_dir, StockDataError
    try:
        resolve_missions_dir(STOCK_MISSIONS, quiet=True)
    except StockDataError as exc:
        bad.append(str(exc))
    bad += mods_problems()
    pc_tree = Path(G, "in/pc.tree.txt")   # the PC v0.4's rows, uploaded by sync_tree
    bad += tree_problems(pc_tree.read_text(encoding="utf-8").splitlines(), tree_rows(INSTALL)) if pc_tree.is_file() \
        else [f"missing {pc_tree} (the PC v0.4 tree listing sync_tree uploads)"]
    print("\n".join(bad) if bad else "preflight OK")
    if Path(G, "drv/E/mc2-installs/merge-gate-candidate").is_dir():   # not a red: pack ignores it unless --keep-candidate
        print("note: a leftover merge-gate-candidate exists; only a --keep-candidate run packs it (its manifest differs from the sim seed)")
    return 1 if bad else 0


def mods_problems(dst=MODS_DST):
    """One line per campaign mod --keep-candidate stages that is not mirrored (with its data/) under the laptop's EROOT."""
    return [f"missing campaign mod {n} under {dst}: run tools/laptop_gate.py from the PC, which mirrors E:/mc2-ref/campaign-mods"
            for n in MODS_NAMES if not Path(dst, n, "data").is_dir()]


# ------------------------------------------------------------------- PC half


def refresh_pc_seed():
    from seed_parity import refresh_seed

    manifest = ".deployed_manifest.csv"
    published = manifest_rows(PC_V04 / manifest).get("mc2.exe")
    if not published or published["sha256"] != sha256(PC_V04 / "mc2.exe"):
        sys.exit("published install invalid: mc2.exe manifest row missing or sha256 differs from mc2.exe")
    try:
        local = manifest_rows(PC_SEED / manifest).get("mc2.exe")
        if local == published and sha256(PC_SEED / "mc2.exe") == published["sha256"]:
            return
    except FileNotFoundError:
        pass
    refresh_seed(PC_SEED, PC_V04)


def seed_identity():
    """Compare the seed's exe manifest row and actual bytes; a marker alone cannot certify a seed."""
    row = manifest_rows(PC_SEED / ".deployed_manifest.csv").get("mc2.exe")
    want = sha256(PC_SEED / "mc2.exe")
    if not row or row.get("sha256", "").lower() != want:
        sys.exit("PC seed invalid: mc2.exe manifest row missing or sha256 differs from mc2.exe")
    rc, out = ssh(
        f'powershell -NoProfile -Command "$ErrorActionPreference = \'Stop\'; '
        f'$row = if (Test-Path \'{INSTALL}/.deployed_manifest.csv\') {{ '
        f'Get-Content \'{INSTALL}/.deployed_manifest.csv\' | Select-Object -Skip 1 | ConvertFrom-Csv | '
        f'Where-Object {{ $_.relpath -ceq \'mc2.exe\' }} }}; '
        f'$hash = if (Test-Path \'{INSTALL}/mc2.exe\') {{ (Get-FileHash \'{INSTALL}/mc2.exe\' -Algorithm SHA256).Hash }}; '
        f'@{{ seeded = (Test-Path \'{INSTALL}/.seeded\'); row = $row; sha256 = $hash }} | ConvertTo-Json -Compress"')
    identity = json.loads(out)
    theirs, got = identity.get("row"), (identity.get("sha256") or "").lower()
    if isinstance(theirs, dict):
        theirs = {key: value or "" for key, value in theirs.items()}
    why = ("missing .seeded marker" if not identity.get("seeded") else
           "missing mc2.exe manifest row" if not theirs else
           "mc2.exe sha256 differs" if got != want else
           "mc2.exe manifest row differs" if theirs != row else "")
    print(f"laptop-vs-PC seed identity: {'STALE: ' + why if why else 'MATCH'}; "
          f"PC mc2.exe sha256={want}; laptop mc2.exe sha256={got or 'missing'}", flush=True)
    return why


SEED_MAX_BYTES = int(os.environ.get("MC2_SEED_MAX_BYTES", 8 << 30))


def seed_delta(mine, theirs):
    """Manifest relpaths whose sha256 the laptop's manifest (relpath -> sha256) lacks or holds differently; mc2.exe always rides."""
    out = {r for r, row in mine.items() if (theirs.get(r) or "").lower() != (row.get("sha256") or "").lower()}
    if "mc2.exe" in mine:
        out.add("mc2.exe")
    return sorted(out)


def remote_manifest_shas():
    """relpath -> sha256 from the laptop install's .deployed_manifest.csv ({} when absent)."""
    m = INSTALL.replace("/", chr(92)) + "\\.deployed_manifest.csv"
    out = ssh(f'cmd /c "if exist {m} type {m}"', check=False)[1]
    return {r[0]: r[1] for r in list(csv.reader(out.splitlines()))[2:] if len(r) > 1}


def seed():
    """Stream the PC's lean seed into C:/mc2gate/install when its identity is stale."""
    why = seed_identity()
    if not why:
        print("laptop install already seeded"); return
    print(f"laptop seed stale: {why}", flush=True)
    print("seeding laptop install from", PC_SEED, flush=True)
    t = time.time()
    # Incremental: tar only manifest files whose sha256 differs from the laptop's own .deployed_manifest.csv. The old tar of the
    # whole seed dir swept in unmanifested data/ extracts and cache/ (>31 GB). A piped ssh stdin on Windows OpenSSH crawls
    # (~0.5 MB/s); one tar file through scp, extracted on the laptop, is ~20x faster.
    PC_TMP.mkdir(parents=True, exist_ok=True)
    local, listing = PC_TMP / "mc2gate-seed.tar", PC_TMP / "mc2gate-seed.lst"
    mine = manifest_rows(PC_SEED / ".deployed_manifest.csv")
    delta = seed_delta(mine, remote_manifest_shas())
    size = sum(int(mine[r].get("bytes") or 0) for r in delta)
    print(f"seed delta: {len(delta)} of {len(mine)} manifest files, {size >> 20} MB", flush=True)
    if size > SEED_MAX_BYTES:
        sys.exit(f"seed delta {size >> 20} MB exceeds the {SEED_MAX_BYTES >> 20} MB cap; refusing a bulk reseed")
    try:
        listing.write_text("\n".join(delta + [".deployed_manifest.csv"]) + "\n", encoding="utf-8")
        if subprocess.run(["tar", "-cf", str(local), "-C", str(PC_SEED), "-T", str(listing)], **console_child.child_kwargs()).returncode:
            sys.exit("seed tar failed")
        scp(local, f"{HOST}:{G}/tmp/seed.tar")
        ssh(f"tar -xf {G}/tmp/seed.tar -C {INSTALL} && del {G.replace('/', chr(92))}\\tmp\\seed.tar")
    finally:
        local.unlink(missing_ok=True)
        listing.unlink(missing_ok=True)
    want = sha256(PC_SEED / "mc2.exe")
    got = ssh(f'certutil -hashfile "{INSTALL}/mc2.exe" SHA256')[1].splitlines()[1].strip()
    if got.lower() != want.lower():
        sys.exit(f"seed mc2.exe sha mismatch {got} != {want}")
    ssh(f"cmd /c echo ok> {INSTALL.replace('/', chr(92))}\\.seeded")
    print(f"seeded in {time.time() - t:.0f}s, mc2.exe sha256 {want}")


def needed_glbs(tgl):
    """name -> bytes of every model .glb a *.package.json in `tgl` names as its sourceGlb (tests/unit/test_package_chassis.cpp reads them).
    The deploy manifest does not list these, so seed() never ships them; the nightly's harnesses stage needs them (FXTEST_INSTALL_DATA)."""
    out = {}
    for pj in sorted(Path(tgl).glob("*.package.json")):
        try:
            name = json.loads(pj.read_text(encoding="utf-8")).get("sourceGlb")
        except (OSError, ValueError):
            continue
        if name and (Path(tgl) / name).is_file():
            out[name] = (Path(tgl) / name).stat().st_size
    return out


def glb_delta(mine, theirs):
    """Names in `mine` (name -> bytes) that the laptop lacks or holds at another size."""
    return sorted(n for n, size in mine.items() if theirs.get(n) != size)


def remote_glb_sizes():
    """name -> bytes of the .glb files already in the laptop install's data/tgl ({} when none)."""
    out = ssh(f'cmd /c "dir /-c /a-d {INSTALL.replace("/", chr(92))}\\data\\tgl\\*.glb"', check=False)[1]
    sizes = {}
    for line in out.splitlines():
        parts = line.split(None, 3)
        if len(parts) == 4 and parts[2].isdigit() and parts[3].lower().endswith(".glb"):
            sizes[parts[3].strip()] = int(parts[2])
    return sizes


def seed_glbs():
    """Ship the package .glb files that the deploy manifest omits (the laptop nightly's package-chassis scan: 4532/4533 until then)."""
    mine = needed_glbs(PC_SEED / "data/tgl")
    delta = glb_delta(mine, remote_glb_sizes())
    if not delta:
        print(f"laptop glbs: {len(mine)} package model(s) present"); return
    size = sum(mine[n] for n in delta)
    print(f"seeding {len(delta)} package glb(s), {size >> 20} MB", flush=True)
    PC_TMP.mkdir(parents=True, exist_ok=True)
    local, listing = PC_TMP / "mc2gate-glb.tar", PC_TMP / "mc2gate-glb.lst"
    try:
        listing.write_text("\n".join("data/tgl/" + n for n in delta) + "\n", encoding="utf-8")
        if subprocess.run(["tar", "-cf", str(local), "-C", str(PC_SEED), "-T", str(listing)], **console_child.child_kwargs()).returncode:
            sys.exit("glb tar failed")
        scp(local, f"{HOST}:{G}/tmp/glb.tar")
        ssh(f"tar -xf {G}/tmp/glb.tar -C {INSTALL} && del {G.replace('/', chr(92))}\\tmp\\glb.tar")
    finally:
        local.unlink(missing_ok=True)
        listing.unlink(missing_ok=True)


def battery_inputs(root):
    """Read only the six battery mods' overlay inputs; leave PC installs untouched."""
    import mod_smoke
    rels = []
    for _, folder, _ in mod_smoke.BATTERY:
        layer = Path(root, folder)
        if not (layer / "data").is_dir():
            sys.exit(f"missing battery mod data: {layer / 'data'}")
        rels += [f"{folder}/{name}" for name in ("data", "assets") if (layer / name).is_dir()]
        rels += [f"{folder}/{p.name}" for p in sorted(layer.iterdir())
                 if p.is_file() and (p.suffix.lower() in (".fst", ".pak", ".fit")
                                     or p.name.lower() in mod_smoke.CONFIG_FILES)]
    return rels


def seed_battery():
    """One-time laptop mod-data seed for both nightly advisory and weekly battery receipts."""
    marker = G + "/battery-configs-v2.seeded"
    if ssh(f"if exist {marker.replace('/', chr(92))} echo yes")[1].strip() == "yes":
        return
    PC_TMP.mkdir(parents=True, exist_ok=True)
    listing, archive = PC_TMP / "battery.lst", PC_TMP / "battery.tar"
    try:
        listing.write_text("\n".join(battery_inputs(PC_V04.parent)) + "\n", encoding="utf-8")
        subprocess.run(["tar", "-cf", str(archive), "-C", str(PC_V04.parent), "-T", str(listing)],
                       check=True, **console_child.child_kwargs())
        print(f"seeding six battery mod overlays: {archive.stat().st_size >> 20} MB", flush=True)
        scp(archive, f"{HOST}:{G}/tmp/battery.tar")
        ssh(f"tar -xf {G}/tmp/battery.tar -C {G}/drv/A/Games/mc2-opengl && "
            f"del {G.replace('/', chr(92))}\\tmp\\battery.tar && "
            f"cmd /c echo ok> {marker.replace('/', chr(92))}")
    finally:
        listing.unlink(missing_ok=True)
        archive.unlink(missing_ok=True)


def published_sha():
    """The MC2FP1 source sha of the PC's published v0.4 mc2.exe (what merge_gate on the PC captures 'before' with)."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
    import exe_fingerprint
    return (exe_fingerprint.parse_literal((PC_V04 / "mc2.exe").read_bytes()) or {}).get("sha", "")


CHUNK = 2 << 30   # bytes per tar chunk


def remote_rows(sha, step="tree", name="tree.txt"):
    ssh(remote_py(step, "-", "1" if sha else "0"))
    local = PC_TMP / ("laptop." + name)
    scp(f"{HOST}:{G}/tmp/{name}", local)
    try:
        # an empty tree is written as "\n": without the filter its "" row became a delete of the root itself (W133 sync_mods)
        return [r for r in local.read_text(encoding="utf-8").splitlines() if r]
    finally:
        local.unlink(missing_ok=True)


def chunks(rels, sizes, limit=CHUNK):
    """rels split into consecutive groups of at most `limit` bytes (a larger file gets a group of its own)."""
    out, cur, n = [], [], 0
    for rel in rels:
        if cur and n + sizes[rel] > limit:
            out.append(cur); cur, n = [], 0
        cur.append(rel); n += sizes[rel]
    return out + ([cur] if cur else [])


def sync_tree():
    """Make the laptop's published install (v0.4 junction = INSTALL) equal the PC's v0.4 file for file, the tree merge_gate's
    capture-before and stage_published read. Both ways: copy missing/different files in ~2 GB tar chunks (tar keeps mtimes),
    then delete laptop-only files. The first sync compares sha256 (only real differences cross the wire, mtimes are fixed in
    place); later syncs size+mtime. Re-running resumes: every call re-diffs. Uploads the PC rows for the preflight."""
    PC_TMP.mkdir(parents=True, exist_ok=True)
    first = ssh(f"if exist {INSTALL.replace('/', chr(92))}\\.tree-synced (echo yes) else (echo no)")[1].strip() != "yes"
    t = time.time()
    pc = tree_rows(PC_V04, sha=first)
    copy, touch, delete = tree_diff(pc, remote_rows(first))
    sizes = {r.split("|", 1)[0]: int(r.split("|")[1]) for r in pc}
    print(f"sync_tree ({'sha256' if first else 'size+mtime'}, {time.time() - t:.0f}s): copy {len(copy)} files "
          f"({sum(sizes[r] for r in copy) >> 20} MB), touch {len(touch)}, delete {len(delete)}", flush=True)
    lst, local, ops = PC_TMP / "sync.lst", PC_TMP / "sync.tar", PC_TMP / "sync.ops"
    try:
        for i, group in enumerate(chunks(copy, sizes), 1):
            lst.write_text("\n".join(group) + "\n", encoding="utf-8", newline="\n")
            if subprocess.run(["tar", "-cf", str(local), "-C", str(PC_V04), "-T", str(lst)], **console_child.child_kwargs()).returncode:
                sys.exit("sync tar failed")
            scp(local, f"{HOST}:{G}/tmp/sync.tar")
            ssh(f"tar -xf {G}/tmp/sync.tar -C {INSTALL} && del {G.replace('/', chr(92))}\\tmp\\sync.tar")
            print(f"  chunk {i}: {len(group)} files, {local.stat().st_size >> 20} MB, {time.time() - t:.0f}s", flush=True)
        if touch or delete:
            mt = {r.split("|", 1)[0]: r.split("|")[2] for r in pc}
            ops.write_text("".join([*(f"T|{r}|{mt[r]}\n" for r in touch), *(f"D|{r}\n" for r in delete)]), encoding="utf-8")
            scp(ops, f"{HOST}:{G}/tmp/sync.ops")
            ssh(remote_py("apply", "-", f"{G}/tmp/sync.ops"))
        lst.write_text("\n".join("|".join(r.split("|")[:3]) for r in pc) + "\n", encoding="utf-8", newline="\n")
        ssh("cmd /c if not exist C:\\mc2gate\\in mkdir C:\\mc2gate\\in")
        scp(lst, f"{HOST}:{G}/in/pc.tree.txt")
        if first:
            ssh(f"cmd /c echo ok> {INSTALL.replace('/', chr(92))}\\.tree-synced")
    finally:
        for p in (lst, local, ops):
            p.unlink(missing_ok=True)
    print(f"sync_tree done in {time.time() - t:.0f}s", flush=True)


def sync_mods(src=MODS_SRC):
    """Idempotent size+mtime mirror of the PC's campaign-mods reference (read only on the PC) into MODS_DST on the laptop, where
    merge_gate's stage_candidate_mods reads it (W132 keep-candidate: 'MechCommanderOmnitech missing under ...campaign-mods').
    Copies missing/different files in tar chunks (tar keeps mtimes), fixes mtimes, deletes laptop-only files; a second run is a no-op."""
    missing = [n for n in MODS_NAMES if not Path(src, n, "data").is_dir()]
    if missing:
        sys.exit(f"laptop_gate: campaign mod(s) {', '.join(missing)} missing under {src} on the PC")
    PC_TMP.mkdir(parents=True, exist_ok=True)
    t = time.time()
    pc = tree_rows(src)
    copy, touch, delete = tree_diff(pc, remote_rows(False, "mods-tree", "mods.tree.txt"))
    sizes = {r.split("|", 1)[0]: int(r.split("|")[1]) for r in pc}
    print(f"sync_mods (size+mtime): copy {len(copy)} files ({sum(sizes[r] for r in copy) >> 20} MB), touch {len(touch)}, delete {len(delete)}", flush=True)
    lst, local, ops = PC_TMP / "mods.lst", PC_TMP / "mods.tar", PC_TMP / "mods.ops"
    try:
        for group in chunks(copy, sizes):
            lst.write_text("\n".join(group) + "\n", encoding="utf-8", newline="\n")
            if subprocess.run(["tar", "-cf", str(local), "-C", str(src), "-T", str(lst)], **console_child.child_kwargs()).returncode:
                sys.exit("campaign-mods tar failed")
            scp(local, f"{HOST}:{G}/tmp/mods.tar")
            ssh(f'powershell -c "New-Item -ItemType Directory -Force {MODS_DST} | Out-Null" && tar -xf {G}/tmp/mods.tar -C {MODS_DST} '
                f"&& del {G.replace('/', chr(92))}\\tmp\\mods.tar")
        if touch or delete:
            mt = {r.split("|", 1)[0]: r.split("|")[2] for r in pc}
            ops.write_text("".join([*(f"T|{r}|{mt[r]}\n" for r in touch), *(f"D|{r}\n" for r in delete)]), encoding="utf-8")
            scp(ops, f"{HOST}:{G}/tmp/mods.ops")
            ssh(remote_py("mods-apply", "-", f"{G}/tmp/mods.ops"))
    finally:
        for p in (lst, local, ops):
            p.unlink(missing_ok=True)
    print(f"sync_mods done in {time.time() - t:.0f}s", flush=True)


def cooked_source(repo, rel, kind):
    roots = (PC_V04, repo, PC_REPO, PC_SEED) if kind == "published" else (repo, PC_REPO, PC_SEED, PC_V04)
    return next((root / rel for root in roots if (root / rel).is_file()), roots[0] / rel)


def golden_material_files():
    """The 14 golden terrain material files (scripts/terrain_materials.json, sha1-pinned), read-only from the PC's golden install,
    to the laptop's A: drive at the path deploy_payload.GOLDEN_MATERIAL_ROOT expects (12-12: the laptop nightly deploy failed on the
    missing mat0_normal.tga)."""
    root = Path("A:/Games/mc2-opengl/mc2-win64-v0.4c")
    path = next((r / "scripts/terrain_materials.json" for r in (Path(__file__).resolve().parents[1], PC_REPO)
                 if (r / "scripts/terrain_materials.json").is_file()), None)
    manifest = json.loads(path.read_text(encoding="utf-8")) if path else {}
    return [("drv/A/Games/mc2-opengl/mc2-win64-v0.4c/" + rel, root / rel) for rel in sorted(manifest)]


def provision_files():
    """Map laptop paths to PC helpers and generated deploy inputs from current sources."""
    repo = Path(__file__).resolve().parents[1]
    clone = REPO.removeprefix(G + "/")

    def source(rel, *roots):
        return next((root / rel for root in roots if (root / rel).is_file()), roots[0] / rel)

    return ([("bin/laptop_gate.py", Path(__file__).resolve())] + [("bin/" + Path(h).name, repo / h) for h in HELPERS]
            + [(CATALOG_DST, source(CATALOG, repo, PC_REPO, PC_SEED, PC_V04))]
            + golden_material_files()
            + [(f"{clone}/{rel}", cooked_source(repo, rel, kind))
               for kind in ("published", "worktree") for rel in cooked_extra(kind, repo)])


def mission_files():
    """Verified stock bytes only; provision's hash comparison copies them once."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from mc2data.stock_missions import resolve_missions_dir
    source = resolve_missions_dir(quiet=True).dir
    return [("stock-missions/" + p.name, p) for p in sorted(source.iterdir())
            if p.suffix.lower() in (".pak", ".fit")]


def provision(bin_only=False):
    """Self-provisioning, run at the start of every PC-side run (and --preflight): sync every provision_files() entry whose laptop
    sha differs, then upload bin/PROVISION.sha256, which the remote preflight verifies (missing or stale = a clear preflight red).
    bin_only: just the remote half and its helpers (before init)."""
    ssh("cmd /c if not exist C:\\mc2gate\\bin mkdir C:\\mc2gate\\bin")
    lines = []
    for rel, src in provision_files() + ([] if bin_only else mission_files()):
        if bin_only and not rel.startswith("bin/"):
            continue
        if not src.is_file():
            if rel == CATALOG_DST:
                print(f"provision: optional art catalog unavailable in the repositories or published install; skipping {rel}",
                      flush=True)
                continue
            if optional_cooked(rel):
                print(f"provision: optional cooked output absent on the PC, skipping {rel}", flush=True)
                continue
            sys.exit(f"laptop_gate: provision source missing on the PC: {src}")
        want, dst = sha256(src), f"{G}/{rel}"
        rc, out = ssh(f'certutil -hashfile "{dst}" SHA256', check=False)
        if not (rc == 0 and want in out.replace(" ", "").lower()):
            print(f"provision: copying {src} -> {dst}", flush=True)
            ssh(f'cmd /c mkdir "{str(Path(dst).parent).replace("/", chr(92))}" 2>nul & exit /b 0', check=False)
            scp(src, f"{HOST}:{dst}")
        lines.append(f"{want}  {rel}")
    if bin_only:
        return
    sums = PC_TMP / "PROVISION.sha256"
    sums.parent.mkdir(parents=True, exist_ok=True)
    try:
        sums.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
        scp(sums, f"{HOST}:{G}/bin/PROVISION.sha256")
    finally:
        sums.unlink(missing_ok=True)


def provision_problems(root=G):
    """Remote: every file in bin/PROVISION.sha256 exists under `root` with its sha. Missing manifest, file or sha = one line each."""
    sums = Path(root, "bin/PROVISION.sha256")
    if not sums.is_file():
        return [f"missing {sums}: run tools/laptop_gate.py from the PC, which provisions the laptop"]
    bad = []
    for line in sums.read_text(encoding="utf-8").splitlines():
        want, rel = line.split("  ", 1)
        path = Path(root, rel)
        if not path.is_file():
            bad.append(f"missing provisioned file {path} (laptop_gate.py on the PC uploads it)")
        elif sha256(path) != want:
            bad.append(f"stale provisioned file {path}: sha256 != the PC's {want[:12]}")
    return bad


def cooked_preflight(repo=None):
    """Stop before any upload when a PC-cooked output (tools/cooked_outputs.json) is absent or not its pinned bytes (the grass turf
    normal and the tree sidecars are sha256-verified): a clear red here, not an unhashed copy that shows as a laptop compare diff."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import cooked_outputs
    repo = Path(repo) if repo is not None else Path(__file__).resolve().parents[1]
    bad = cooked_outputs.problems(str(repo), source=lambda rel, kind: cooked_source(repo, rel, kind))
    if bad:
        sys.exit("laptop_gate: PC-cooked outputs missing or stale (tools/cooked_outputs.json):\n  " + "\n  ".join(bad))


def pc_main(args):
    w = args.window
    branch = gate_branch(w)
    head = "" if scheduled(w) else console_child.run_console(subprocess.check_output,
        ["git", "rev-parse", branch], text=True).strip()
    t0 = time.time()
    cooked_preflight()
    if getattr(args, "reseed", False):
        refresh_pc_seed()
    provision(bin_only=True)   # the remote half itself, so init can run (init clones the repo the layer seeds go into)
    ssh(remote_py("init"), stream=True)
    provision()   # the remote preflight verifies PROVISION.sha256
    seed()
    seed_glbs()
    sync_mods()
    if scheduled(w):
        seed_battery()
    sync_tree()
    if scheduled(w):
        # A publication can advance during a long first-time data seed.
        head = console_child.run_console(subprocess.check_output, ["git", "rev-parse", NIGHTLY_SRC], text=True).strip()
        if "--base" not in args.gate_args:
            args.gate_args += ["--base", NIGHTLY_SRC]
    print(f"transferring {NIGHTLY_SRC if scheduled(w) else branch} @ {head[:9]}", flush=True)
    if scheduled(w):
        # A local bundle transfer, never a push to a publishing remote.
        rc, old = ssh(f"git -C {REPO} rev-parse {NIGHTLY_BRANCH}", check=False)
        old = old.strip()
        if rc or old != head:
            bundle = PC_TMP / "nightly.bundle"
            console_child.run_console(subprocess.run, ["git", "bundle", "create", str(bundle), NIGHTLY_SRC, "--tags",
                            *(["^" + old] if re.fullmatch(r"[0-9a-f]{40}", old) else [])], check=True)
            scp(bundle, f"{HOST}:{G}/tmp/nightly.bundle")
            bundle.unlink()
            ssh(f'git -C {REPO} fetch --update-head-ok {G}/tmp/nightly.bundle +refs/remotes/{NIGHTLY_SRC}:refs/heads/{NIGHTLY_BRANCH} +refs/remotes/{NIGHTLY_SRC}:refs/remotes/{NIGHTLY_SRC} +refs/tags/*:refs/tags/*', stream=True)
    else:
        transfer_stage(branch)
    ssh(f"cmd /c mkdir C:\\mc2gate\\in\\{w} 2>nul & exit /b 0", check=False)
    scp(PC_V04 / ".deployed_manifest.csv", f"{HOST}:{G}/in/{w}/pc.manifest.csv")
    if ssh(remote_py("preflight", w, published_sha()), check=False, stream=True)[0]:
        sys.exit("laptop preflight failed (above); fix it before a full run")
    print("running build + gate on the laptop (long)", flush=True)
    if scheduled(w):
        run_rc, _ = ssh(remote_run_cmd(w, args.gate_args), check=False, stream=True)
        return pull_nightly(w, head, run_rc)
    return run_candidate(args, head, t0)


def transfer_stage(branch):
    genv = dict(env(), GIT_SSH_COMMAND="ssh " + " ".join(SSH_OPTS))
    url = f"ssh://{HOST}/{REPO}"
    # The LFS pre-push hook runs; the laptop clone has no LFS locking API (a stage adding new LFS objects fails here, loudly).
    nolock = f"lfs.https://{HOST.split('@')[1]}/{REPO}.git/info/lfs.locksverify=false"
    r = console_child.run_console(subprocess.run, ["git", "-c", nolock, "push", "-q", "-f", f"--receive-pack={G}/bin/rp.cmd", url,
                        f"{branch}:refs/heads/{branch}", "claude/nifty-mendeleev:refs/heads/claude/nifty-mendeleev"], env=genv)
    if r.returncode:
        sys.exit("push to laptop clone failed")


def run_candidate(args, head, t0):
    w = args.window
    dest = PROOFS / w
    incoming = PROOFS / (w + ".incoming")
    for stale in (dest, incoming, PROOFS / (w + ".rejected")):   # a failed rerun must never leave an old PASS to read
        shutil.rmtree(stale, ignore_errors=True)
    run_rc, _ = ssh(remote_run_cmd(w, args.gate_args), check=False, stream=True)
    pack_rc, _ = ssh(remote_py("pack", w, *(["--keep-candidate"] if "--keep-candidate" in args.gate_args else [])), check=False, stream=True)
    ok, why, sm = pull_and_accept(w, head, run_rc, pack_rc, dest, incoming)
    print("SUMMARY", json.dumps(sm), f"total_wall_s={time.time() - t0:.0f}")
    if not ok:
        print(f"laptop_gate: result REJECTED: {why} (diagnostics in {PROOFS / (w + '.rejected')})", flush=True)
        return 1
    if (dest / "gate-verdict.json").is_file():
        print("verdict file sha256", sha256(dest / "gate-verdict.json"), dest / "gate-verdict.json")
    rc = exit_code(sm)
    if rc or args.no_sim:
        if rc:
            print("laptop_gate: gate not PASS; the sim rows are skipped", flush=True)
        return rc
    import merge_gate
    base = args.gate_args[args.gate_args.index("--base") + 1] if "--base" in args.gate_args else "claude/nifty-mendeleev"
    paths = console_child.run_console(subprocess.check_output, ["git", "diff", "--name-only", "-z", base, head], text=True).split("\0")
    rows = [r for r in (args.sim_rows or "").split(",") if r] or merge_gate.laptop_sim_rows(paths)
    if not rows:
        print("laptop_gate: no sim-sensitive or promoted mission inputs; sim rows nightly", flush=True)
        return rc
    # One laptop job: the sim rows run now, on the SAME deployed candidate (_gate-reuse/deployed) the gate just built and verified,
    # so the payload manifest and the sim manifest are identical by construction. --sim alone is the rerun-only form.
    print("running the sim rows (determinism + saveload) on the deployed candidate", flush=True)
    sim_rc = sim_step(w, head, rows, args.sim_pair or bool(merge_gate.sim_sensitive(paths)), t0)
    return sim_rc


def sim_command_list(window, rows=None, pair=False):
    """Lines (`env... command`) of the sim rows laptop_gate --sim would run, from the checkout's own merge_gate.sim_plan()."""
    import merge_gate
    steps = merge_gate.sim_plan("<deployed candidate stock copy>", f"{G}/out/{window}/sim", rows, pair)
    return [" ".join(f"{k}={v}" for k, v in env.items()) + " " + subprocess.list2cmdline(cmd) for _, cmd, env in steps]


def reject_sim(dest, sim, why):
    """Keep rejected evidence separate from the accepted window summary."""
    dest.mkdir(parents=True, exist_ok=True)
    (dest / "rejected-sim.json").write_text(json.dumps({"reason": why, "sim": sim}, indent=1), encoding="utf-8")
    return why


def merge_sim_summary(dest, sim, expected_head=None, expected_window=None, run_rc=0):
    """Validate the staged identity and evidence before changing an accepted summary."""
    path = dest / "summary.json"
    try:
        sm = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return reject_sim(dest, sim, "main summary missing or unreadable")
    if not isinstance(sm, dict) or not isinstance(sim, dict):
        return reject_sim(dest, sim, "main or sim summary is not an object")
    why = ""
    if not expected_head or sim.get("head") != expected_head:
        why = f"sim head {sim.get('head') or '(none)'} is not the staged head {expected_head}"
    elif sm.get("head") != expected_head:
        why = f"sim head {sim['head']} is not the window summary head {sm.get('head')}"
    elif not expected_window or sim.get("window") != expected_window or sm.get("window") != expected_window:
        why = f"sim/main summary window does not match {expected_window}"
    elif (run_rc or sim.get("verdict") != "PASS" or not isinstance(sim.get("rows"), dict)
          or sim_verdict(sim, list(sim["rows"])) != "PASS"):
        why = "sim evidence missing or not PASS (ssh status %s)" % run_rc
    if why:
        return reject_sim(dest, sim, why)
    sm["sim"] = sim
    path.write_text(json.dumps(sm, indent=1), encoding="utf-8")
    return ""


def sim_main(a):
    """--sim: provision, run the remote sim step, pull out/<W>/sim into <proofs>/<W>/sim, merge its summary. 0 only on an all-green PASS."""
    w = a.window
    rows = [r for r in (a.sim_rows or "").split(",") if r]
    t0 = time.time()
    dest = PROOFS / w
    try:
        expected = console_child.run_console(subprocess.check_output, ["git", "rev-parse", "claude/stage-" + w], text=True).strip()
    except (OSError, subprocess.CalledProcessError):
        why = reject_sim(dest, None, f"claude/stage-{w} not found on the PC")
        print("laptop_gate --sim: REJECTED: " + why)
        return 1
    provision(bin_only=True)
    provision()
    sync_mods()
    return sim_step(w, expected, rows, a.sim_pair, t0)


def sim_step(w, expected, rows, pair, t0):
    """Remote sim step + pull + summary merge on the candidate the gate just deployed (the default run calls this right after the
    gate; --sim calls it alone). 0 only on an all-green PASS."""
    dest = PROOFS / w
    tokens = [*rows, *(["--pair"] if pair else []), "--expect-head=" + expected]
    run_rc, _ = ssh(remote_py("sim", w, *(["--", *tokens] if tokens else [])), check=False, stream=True)
    incoming = dest / "incoming-sim"
    shutil.rmtree(incoming, ignore_errors=True)
    incoming.mkdir(parents=True, exist_ok=True)
    try:
        if not pull_one(f"{G}/out/{w}/sim", incoming, recursive=True):
            reject_sim(dest, None, "could not pull sim evidence")
            print("laptop_gate --sim: could not pull out/%s/sim (ssh status %s)" % (w, run_rc))
            return 1
        try:
            sim = json.loads((incoming / "sim/summary.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            reject_sim(dest, None, "sim/summary.json missing or unreadable")
            print("laptop_gate --sim: sim/summary.json missing or unreadable")
            return 1
        why = merge_sim_summary(dest, sim, expected_head=expected, expected_window=w, run_rc=run_rc)
        if why:
            print("laptop_gate --sim: REJECTED: " + why)
            return 1
        shutil.rmtree(dest / "sim", ignore_errors=True)
        shutil.move(str(incoming / "sim"), str(dest / "sim"))
        print("SIM", json.dumps({k: v for k, v in sim.items() if k != "commands"}), f"total_wall_s={time.time() - t0:.0f}")
        return 0
    finally:
        shutil.rmtree(incoming)


PULL_REQUIRED = ("summary.json", "gate-verdict.json", "gate.log", "gate.console.log", "build.log", "payload.tar", "payload.sha256")


def pull_one(remote, local, recursive=False):
    """scp one remote path to local; True only on rc 0."""
    r = subprocess.run(["scp", "-q", *(["-r"] if recursive else []), *SSH_OPTS, f"{HOST}:{remote}", str(local)], env=env(),
                       **console_child.child_kwargs())
    return r.returncode == 0


def _same_sha(a, b):
    return bool(a) and bool(b) and (a.startswith(b) or b.startswith(a))


def pull_and_accept(w, expected_head, run_rc, pack_rc, dest, incoming):
    """Pull the laptop's results into `incoming`, accept them only if every check passes, then rename incoming -> dest
    atomically. On any failure `dest` does not exist and the pulled diagnostics sit in <w>.rejected. -> (ok, reason, summary)."""
    incoming.mkdir(parents=True, exist_ok=True)
    missing = [n for n in PULL_REQUIRED if not pull_one(f"{G}/out/{w}/{n}", incoming / n)]
    pull_one(f"{G}/out/{w}/preflight.log", incoming / "preflight.log")   # fast_red's log, optional (absent when it never ran)
    ev_ok = pull_one(f"{G}/out/{w}/evidence", incoming, recursive=True)
    sm = {}
    try:
        sm = json.loads((incoming / "summary.json").read_text())
    except (OSError, ValueError):
        pass
    why = ""
    if run_rc or pack_rc:
        why = f"ssh exit status run={run_rc} pack={pack_rc}"
    elif missing:
        why = "partial pull, missing " + ", ".join(missing)
    elif not ev_ok:
        why = "capture evidence (images/montages) could not be pulled"
    elif sm.get("gate_rc") != 0 or sm.get("build_rc") != 0 or "error" in sm:
        why = f"gate_rc={sm.get('gate_rc')} build_rc={sm.get('build_rc')} error={sm.get('error')}"
    else:
        try:
            verdict = json.loads((incoming / "gate-verdict.json").read_text())
        except (OSError, ValueError):
            verdict = {}
        if not _same_sha(verdict.get("head"), expected_head):
            why = f"verdict head {verdict.get('head')} is not the pushed stage sha {expected_head}"
        elif not _same_sha(sm.get("head"), expected_head):
            why = f"summary head {sm.get('head')} is not the pushed stage sha {expected_head}"
        elif not extract_payload(incoming):
            why = "payload.tar sha256 mismatch"
    if why:
        rej = incoming.with_name(w + ".rejected")
        shutil.rmtree(rej, ignore_errors=True)
        os.replace(incoming, rej)
        return False, why, sm
    shutil.rmtree(dest, ignore_errors=True)
    os.replace(incoming, dest)
    return True, "", sm


def extract_payload(dest):
    """sha-check dest/payload.tar and extract it into a cleared dest/payload (no files left from an earlier run)."""
    tarp = dest / "payload.tar"
    if not tarp.is_file():
        return False
    want = (dest / "payload.sha256").read_text().split()[0]
    got = sha256(tarp)
    print(f"payload.tar sha256 {got} {'OK' if got == want else 'MISMATCH expected ' + want}")
    if got == want:
        shutil.rmtree(dest / "payload", ignore_errors=True)
        with tarfile.open(tarp) as tar:
            tar.extractall(dest / "payload", filter="data")
        print(f"payload extracted: {dest / 'payload'} (deploy with --from-payload)")
    return got == want


def exit_code(sm):
    """0 only for an explicit PASS verdict; FAIL, no verdict or a setup crash are non-zero."""
    return 0 if sm.get("verdict") == "PASS" else 1


def pull_nightly(w, head, run_rc):
    """Publish nightly verdicts, including reds, without touching a window or requiring a payload."""
    dest = PROOFS.parent / "merge-gate" / w
    dest.mkdir(parents=True, exist_ok=True)
    # Publish the verdict last so promotion never sees a half-pulled result.
    missing = [n for n in ("summary.json", "gate.log", "gate.console.log", "build.log")
               if not pull_one(f"{G}/out/{w}/{n}", dest / ("laptop-" + n))]
    local = PC_TMP / (w + "-verdict.json")
    local.parent.mkdir(parents=True, exist_ok=True)
    if not pull_one(f"{G}/out/{w}/gate-verdict.json", local):
        (dest / "gate-verdict.json").write_text(json.dumps(dict(
            verdict="INFRA", head=head, tier=1, written=time.time(), failed=[],
            reason="laptop verdict missing; see laptop logs")), encoding="utf-8")
        print(f"nightly FAIL: missing verdict; diagnostics {dest}")
        return 1
    try:
        try:
            v = json.loads(local.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            v = {}
        if not isinstance(v, dict) or not _same_sha(v.get("head"), head) or not v.get("tier"):
            (dest / "gate-verdict.json").write_text(json.dumps(dict(
                verdict="INFRA", head=head, tier=1, written=time.time(), failed=[],
                reason="laptop verdict identity/tier mismatch")), encoding="utf-8")
            print(f"nightly FAIL: verdict identity/tier mismatch; diagnostics {dest}")
            return 1
        return settle_nightly(dest, v, run_rc, missing)
    finally:
        local.unlink(missing_ok=True)


def settle_nightly(dest, v, run_rc=0, missing=()):
    """The line both hosts end with: the verdict goes to dest/gate-verdict.json (INFRA when the run itself failed) and -> 0 only
    when nothing failed and every required stage of the tier ran green (lane_merge_stage.nightly_unmet)."""
    from lane_merge_stage import nightly_unmet
    if run_rc or missing:
        v.update(verdict="INFRA", written=time.time(), reason=f"run_rc={run_rc}; missing={missing}" + (f"; {v['reason']}" if v.get("reason") else ""))
        v["complete"] = False
    import nightly_gate
    import merge_gate
    executed, skipped = v.get("executed") or {}, v.setdefault("skipped", {})
    for name in nightly_gate.stage_names(v.get("tier") == 2):
        if name not in executed and name not in skipped:
            skipped[name] = v.get("reason") or "execution stopped before stage; see gate.log"
    unmet = nightly_unmet(v)
    v["failure_summary"] = "; ".join(
        [f"{row['name']}: {row['status']} (see gate.log)" for row in v.get("failed", [])]
        + [f"{n}: NOT RUN ({why})" for n, why in skipped.items()
           if merge_gate.NO_BASELINE_REASON not in str(why)]) or "none"
    dest.mkdir(parents=True, exist_ok=True)
    (dest / "gate-verdict.json").write_text(json.dumps(v, indent=1), encoding="utf-8")
    ok = not (run_rc or missing or unmet or v.get("failed")) and v.get("verdict") in ("PASS", "PARTIAL")
    print(f"nightly {'PASS' if ok else 'FAIL'}: {dest}/gate-verdict.json; unmet={unmet}; missing={missing}")
    return 0 if ok else 1


INFRA_RC = 3   # laptop-only run that could not reach the laptop: infrastructure failure, not a gate FAIL


def laptop_only(args):
    """Farm and port runs never move to the PC (their evidence must come from the 1050 Ti): --laptop-only or MC2_LAPTOP_ONLY=1."""
    return bool(getattr(args, "laptop_only", False)) or os.environ.get("MC2_LAPTOP_ONLY") == "1"


def nightly(args, dry_run=False):
    """The scheduled nightly/weekly tier runs on the PC only (owner 12-16 08:05: LAPTOP = MC1 PORT ONLY; 12-17 12:44 a farm nightly still
    built mc2 there). A laptop-only nightly (the old farm mode) is refused: guard alarm laptop_mc2_refused, exit INFRA_RC, no ssh."""
    if laptop_only(args):
        return refuse_laptop_nightly()
    rc = nightly_refused("laptop_gate nightly")
    if rc:
        return rc
    return pc_nightly(args.window, "--weekly" in args.gate_args, dry_run)


def laptop_infra(w, detail, dry_run=False):
    """Laptop-only and unreachable after the retries: no PC gate starts; the INFRA verdict names ssh's error."""
    print(f"NIGHTLY host=none reason=laptop-unreachable (laptop-only; no PC fallback): {detail}", flush=True)
    if dry_run:
        return INFRA_RC
    dest = PROOFS.parent / "merge-gate" / w
    dest.mkdir(parents=True, exist_ok=True)
    (dest / "gate-verdict.json").write_text(json.dumps(dict(
        verdict="INFRA", tier=1, failed=[], written=time.time(), complete=False,
        reason=f"laptop unreachable at {HOST} after 3 tries (infrastructure, not a gate FAIL): {detail}")), encoding="utf-8")
    return INFRA_RC


def pc_nightly(w, weekly, dry_run=False):
    """The laptop is unreachable: the same rows (contracts, deploy and the tier's stages) on the PC, in nightly_gate's detached nifty
    worktree with --isolated-verdict. merge_gate's own rows take the host lease (lane GPU slots, never the owner's game) and nothing
    is published, so A:/Games/mc2-opengl is only read. The verdict lands where pull_nightly puts the laptop's."""
    rc = nightly_refused("laptop_gate pc_nightly")
    if rc:
        return rc
    import nightly_gate
    names = nightly_gate.stage_names(weekly)
    base = nightly_gate.nightly_base()
    if not base:
        sys.exit("nightly needs a previous nifty-green window as --base")
    dest = PROOFS.parent / "merge-gate" / w
    window, proof = nightly_gate.current_window(), dest.as_posix()
    cmd = nightly_gate.gate_cmd(weekly, names, base, window, proof)
    print("NIGHTLY host=pc reason=laptop-mc1-only\nNIGHTLY plan: " + " ".join(cmd), flush=True)
    if dry_run:
        return 0
    infra = dict(verdict="INFRA", tier=2 if weekly else 1, failed=[])
    why = nightly_gate.prepare_worktree()
    if why:
        print(f"nightly gate not prepared on the PC: {why}", flush=True)
        return settle_nightly(dest, dict(infra, reason=why), run_rc=1)
    why = nightly_gate.stage_mismatch_reason(names)
    if why:
        print(f"NIGHTLY INFRA: {why}", flush=True)
        return settle_nightly(dest, dict(infra, reason=why), run_rc=1)
    game = []
    if not nightly_gate.wait_for_lease():
        cpu, game = nightly_gate.cpu_only(names)
        print(f"NIGHTLY NOT RUN (host lease held for {nightly_gate.LEASE_WAIT_S // 60} min): {', '.join(game)}", flush=True)
        cmd = nightly_gate.gate_cmd(weekly, cpu, base, window, proof)
    env = nightly_gate.child_env()
    rc = subprocess.run(cmd, cwd=nightly_gate.ROOT, env=env, **console_child.child_kwargs()).returncode
    try:
        v = json.loads((dest / "gate-verdict.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        v = {}
    v = v if isinstance(v, dict) and v.get("verdict") else dict(infra, reason=f"no verdict; rc={rc}")
    if game:
        v.setdefault("skipped", {}).update({n: "host lease held for 10 min" for n in game})
    return settle_nightly(dest, v, run_rc=0 if v.get("head") else 1)


def port_smoke_main(a):
    """PC half of `laptop_gate.py port-smoke --branch B [--mission STEM]...`: laptop-only (3 ssh tries, else INFRA exit 3), stage the
    branch to the laptop clone, run the remote profile under the farm lock, pull port-smoke.json + logs to <proofs>/port-smoke/<sha8>/."""
    branch = a.branch
    head = console_child.run_console(subprocess.check_output, ["git", "rev-parse", branch], text=True).strip()
    w = "port-" + head[:8]
    specs = [x for x in a.missions.split(",") if x] + [m for m in a.mission if m.startswith(("mc1_", "mc1dm_"))]
    if specs:
        port_stage_files(a.missions_src, specs)   # a missing source or an empty 'all' fails here, before the laptop is touched
    ok, detail = laptop_probe(tries=3)
    if not ok:
        print(f"port-smoke INFRA: laptop unreachable at {HOST}: {detail}", flush=True)
        return INFRA_RC
    provision(bin_only=True)
    ssh(remote_py("init"), stream=True)
    provision()
    genv = dict(env(), GIT_SSH_COMMAND="ssh " + " ".join(SSH_OPTS))
    r = console_child.run_console(subprocess.run, ["git", "-c", f"lfs.https://{HOST.split('@')[1]}/{REPO}.git/info/lfs.locksverify=false", "push", "-q", "-f", "--no-verify",   # the LFS pre-push hook cannot reach the laptop clone
                                   f"--receive-pack={G}/bin/rp.cmd", f"ssh://{HOST}/{REPO}", f"{branch}:refs/heads/{branch}"], env=genv)
    if r.returncode:
        print("port-smoke INFRA: push to the laptop clone failed", flush=True)
        return INFRA_RC
    stage = []
    if a.missions or a.mission:
        stems, names = port_stage_files(a.missions_src, specs) if specs else ([], [])
        if names:
            PC_TMP.mkdir(parents=True, exist_ok=True)
            local = PC_TMP / "port-missions.tar"
            lst = PC_TMP / "port-missions.lst"
            try:
                lst.write_text("\n".join(names) + "\n", encoding="utf-8", newline="\n")
                if console_child.run_console(subprocess.run, ["tar", "-cf", str(local), "-C", str(Path(a.missions_src).parent.parent), "-T", str(lst)]).returncode:
                    sys.exit("port-smoke: mission tar failed")
                scp(local, f"{HOST}:{PORT_STAGE_TAR}")
            finally:
                local.unlink(missing_ok=True)
                lst.unlink(missing_ok=True)
            print(f"port-smoke: staged {len(names)} files for {len(stems)} missions", flush=True)
            stage = ["--staged"]
            a.mission = list(dict.fromkeys([*a.mission, *stems]))
    toks = [branch, head] + stage + [x for m in a.mission for x in ("--mission", m)] + (["--clean-build"] if a.clean_build else [])
    if a.chain:
        toks += ["--chain", a.chain] + ([f"--chain-args={a.chain_args.replace(' ', ',')}"] if a.chain_args else [])   # '=' form: the value starts with '--'
    if a.play:
        toks += ["--play", str(a.play)] + (["--play-invulnerable"] if a.play_invulnerable else []) + (["--drive"] if a.drive else [])
    rc, _ = ssh(remote_py("port-smoke", w, *toks), check=False, stream=True)
    dest = PROOFS.parent / a.window / head[:8]
    shutil.rmtree(dest, ignore_errors=True)
    dest.mkdir(parents=True, exist_ok=True)
    pulled = pull_one(f"{G}/out/{w}", dest, recursive=True)
    print(f"{a.window} rc={rc} evidence={dest} pulled={pulled}", flush=True)
    return rc if pulled else INFRA_RC


LAPTOP_RULE = "owner 12-16 08:05: LAPTOP = MC1 PORT ONLY (no nightly gate, farm or other mc2 work there)"


def nightly_refused(who):
    """Hard off (12-17 13:03 + 20:56 test-leaked farm jobs ran this nightly on the PC): 0 only with env MC2_ALLOW_NIGHTLY_GATE=1 AND
    A:/Games/mc2-ops/state/NIGHTLY-ENABLED; otherwise REFUSED + W135 ALARM + nonzero rc (scripts/nightly_guard.py)."""
    import nightly_guard
    return nightly_guard.check(who)


def refuse_laptop_nightly(ops=None):
    """The laptop nightly is retired (12-17 12:44 a test-leaked farm pass still ran one there). Refuse, raise the guard alarm
    laptop_mc2_refused (state/guard-alarms/ -> NOW ALARM, + W135 GUARD line) and exit INFRA_RC. Never under pytest's live ops dir."""
    msg = f"laptop_gate: nightly REFUSED: {LAPTOP_RULE}"
    print(msg, flush=True)
    try:
        ops = Path(ops or os.environ.get("MC2_SLOT_LOCK_OPS") or os.environ.get("MC2_OPS_DIR") or "A:/Games/mc2-ops")  # drive-path: ok
        d = ops / "state" / "guard-alarms"
        d.mkdir(parents=True, exist_ok=True)
        p = d / "laptop_mc2_refused.json"
        try:
            old = json.loads(p.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            old = {}
        now = time.time()
        hits = (old.get("hits") or [])[-19:] + [{"at": now, "detail": msg[:300]}]
        p.write_text(json.dumps({"name": "laptop_mc2_refused", "at": now, "detail": msg[:300], "hits": hits}), encoding="utf-8")
        with (ops / "W135-queue.txt").open("ab") as f:
            f.write(f"{time.strftime('%H:%M')} GUARD LAPTOP_MC2_REFUSED {msg[:300]}\n".encode("utf-8"))
    except OSError:
        pass
    return INFRA_RC


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("window", nargs="?")
    ap.add_argument("--remote", help=argparse.SUPPRESS)
    ap.add_argument("--preflight", action="store_true", help="check the laptop's packages, data roots and tools; no build or gate")
    ap.add_argument("--reseed", action="store_true", help="refresh a stale PC lean seed from published v0.4 before running the stage gate")
    ap.add_argument("--sim", action="store_true", help="run merge_gate's determinism+saveload rows on the gate's deployed candidate (no push/build)")
    ap.add_argument("--sim-rows", help="comma list of sim rows (default: determinism-mc2_01/03/10/24, saveload-mc2_03/10)")
    ap.add_argument("--sim-pair", action="store_true", help="a/b pair for mc2_03 determinism, as on --weekly or a sim-sensitive diff")
    ap.add_argument("--dry-run", action="store_true",
                    help="with --sim: print the command list; with a scheduled run: print the host and its plan; runs nothing")
    ap.add_argument("--laptop-only", action="store_true",
                    help="scheduled run: never fall back to the PC; 3 ssh tries, then an INFRA verdict with ssh's error, exit 3")
    ap.add_argument("--clean-build", action="store_true", help="port-smoke: delete the laptop build tree first (cold build)")
    ap.add_argument("--branch", help="port-smoke: the lane branch to stage and test")
    ap.add_argument("--missions", default="", help="port-smoke: comma list of converted MC1 stems, or 'all' (staged to the laptop install, then smoked)")
    ap.add_argument("--missions-src", default=str(PC_PORT_MISSIONS), help="port-smoke: converter output dir holding mc1_*.fit/.pak/.abl/.abi")
    ap.add_argument("--mission", action="append", default=[], help="port-smoke: converted mission stem (repeatable)")
    ap.add_argument("--play", type=float, metavar="MINUTES", help="port-smoke: also play each converted mission to a result (headless player brain, MISSION_VERDICT row)")
    ap.add_argument("--play-invulnerable", action="store_true", help="port-smoke --play: keep the player lance alive (objective completion, not brain skill)")
    ap.add_argument("--drive", action="store_true", help="port-smoke --play: walk the lance along each mission's mc1_<stem>.drive.json route (--goto)")
    ap.add_argument("--chain", help="port-chain: campaign name for scripts/sweep_campaign.py --chain, run on the laptop (stage the missions with --missions all)")
    ap.add_argument("--chain-args", default="", help="port-chain: extra sweep_campaign args as one string, e.g. '--stop-after 3 --forced-win-sec 60'")
    ap.add_argument("--no-sim", action="store_true", help="gate only: skip diff-triggered sim rows after a PASS")
    ap.add_argument("--attached", action="store_true", help=argparse.SUPPRESS)   # set on the detached child: run in this process
    ap.add_argument("--base", help="merge_gate --base ref (declared here so its value keeps its place: as an unknown option it went to "
                    "parse_known_args' rest while its value became a positional, and the pair reached the remote reversed)")
    ap.add_argument("gate_args", nargs="*", help="extra merge_gate.py args (after --)")
    ap.add_argument("--quiet", action="store_true",
                    help="print only verdicts, gate rows, failures/warnings, artifact paths and the DEPLOY_FINGERPRINT lines; "
                         "the full output goes to a log (path on the last line)")
    a, rest = ap.parse_known_args()
    if a.base:
        rest = ["--base", a.base] + rest
    if not a.remote:
        import quiet_output
        if quiet_output.wanted(a):
            quiet_output.install_quiet(name="laptop_gate")
    if a.remote:
        step = a.remote
        return {"init": r_init, "run": lambda: r_run(a.window, [x for x in a.gate_args + rest if x != "--"]), "pack": lambda: r_pack(a.window, "--keep-candidate" in a.gate_args + rest),
                "tree": lambda: r_tree(*(a.gate_args + rest)[:1]), "apply": lambda: r_apply((a.gate_args + rest)[0]),
                "mods-tree": lambda: r_tree((a.gate_args + rest)[0], MODS_DST, "mods.tree.txt"),
                "mods-apply": lambda: r_apply((a.gate_args + rest)[0], MODS_DST),
                "port-smoke": lambda: r_port_smoke(a.window, [x for x in a.gate_args + rest if x != "--"] + [x for m in a.mission for x in ("--mission", m)] + (["--clean-build"] if a.clean_build else [])
                                                 + (["--play", str(a.play)] if a.play else []) + (["--play-invulnerable"] if a.play_invulnerable else []) + (["--drive"] if a.drive else [])
                                                 + (["--chain", a.chain] if a.chain else []) + (["--chain-args", a.chain_args] if a.chain_args else [])),
                "sim": lambda: r_sim(a.window, [x for x in a.gate_args + rest if x != "--"]),"preflight": lambda: r_preflight(a.window, *(a.gate_args + rest)[:1])}[step]() or 0
    if a.reseed and (a.preflight or a.sim or not a.window or a.window == "nightly" or scheduled(a.window)
                     or any(x in a.gate_args + rest for x in ("--nightly", "--weekly"))):
        ap.error("--reseed requires a staged candidate gate")
    if a.preflight:
        stale = seed_identity()
        if stale:
            print(f"Re-seed from {PC_SEED} and run the stage gate with: py -3 tools/laptop_gate.py {a.window or 'W'} --reseed",
                  flush=True)
        provision()
        rc = ssh(remote_py("preflight", a.window or "-", published_sha()), check=False, stream=True)[0]
        return rc or int(bool(stale))
    if a.window in ("port-smoke", "port-chain"):
        if not a.branch:
            ap.error(f"{a.window} needs --branch")
        if a.window == "port-chain" and not a.chain:
            ap.error("port-chain needs --chain CAMPAIGN")
        if a.dry_run:   # port_smoke_main pushes, builds, deploys and launches: there is no side-effect-free plan
            ap.error("port-smoke has no --dry-run (it pushes the branch, builds and runs tests on the laptop)")
        return port_smoke_main(a)
    if not a.window:
        ap.error("window required")
    a.gate_args += rest
    if a.window == "nightly" or any(x in a.gate_args for x in ("--nightly", "--weekly")):
        import datetime
        today = datetime.date.today()
        a.window = "nightly-" + today.isoformat()
        if (PROOFS.parent / "merge-gate" / a.window / "gate-verdict.json").exists():
            a.window += datetime.datetime.now().strftime("-%H%M%S")
        if not any(x in a.gate_args for x in ("--nightly", "--weekly")):
            a.gate_args.append("--weekly" if today.weekday() == 6 else "--nightly")
    if scheduled(a.window) and not a.sim:   # before the dry run, detach_self and the queue lock: a refused nightly starts no job at all
        rc = nightly_refused("laptop_gate " + a.window)
        if rc:
            return rc
    if a.dry_run and not (a.sim or scheduled(a.window)):
        ap.error("--dry-run is for --sim or a scheduled run")
    if a.sim and a.dry_run:
        print("\n".join(sim_command_list(a.window, [r for r in (a.sim_rows or "").split(",") if r], a.sim_pair)))
        return 0
    if a.dry_run:
        return nightly(a, dry_run=True)
    if not a.attached:
        return detach_self(a)
    if a.sim:
        return sim_main(a)
    from farm import queue_lock
    import detached_job
    with queue_lock.hold(str(Path(detached_job.jobs_dir()) / "laptop-gate.lock"), timeout=1200,
                         log=lambda m: print(m, flush=True)):
        return nightly(a) if scheduled(a.window) else pc_main(a)


def detach_self(a):
    """Default launch: run this same command line as a detached job (tools/detached_job.py) and wait for it, so the run survives the
    launching session dying. A still-running job for the window is re-attached, never relaunched. Exit code = the run's."""
    import detached_job
    name = f"laptop-gate-{a.window}" + ("-sim" if a.sim else "")
    argv = [sys.executable, str(Path(__file__).resolve()), "--attached", *sys.argv[1:]]
    st = detached_job.status(name)
    print(f"laptop_gate: job {name} " + ("already running, re-attaching" if st and st["state"] in ("starting", "running") else "starting detached")
          + " (resume with: py -3 tools/detached_job.py wait " + name + ")", flush=True)
    log = str(Path(detached_job.jobs_dir()) / (name + ".log"))
    rc, _, st = detached_job.run(argv, name=name, log=log)
    try:
        print(Path(log).read_text(encoding="utf-8", errors="replace")[-20000:], end="")
    except OSError:
        pass
    print(detached_job.verdict_line(st), flush=True)
    return rc if rc == INFRA_RC else 0 if rc == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

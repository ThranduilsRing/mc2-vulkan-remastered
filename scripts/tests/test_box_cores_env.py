"""The repo copy of the box core map (tools/box/cores.env) is the box-reset map (plan A:/Games/mc2-ops/reviews/box-reset-plan.md): 2 physical cores per GPU,
SMT siblings N and N+32 reserved for the games, builds on the other 24 physical cores, a box-wide compile width sized from the 30.72 CPU quota.
No box, no ssh: pure file assertions on the repo cores.env and box_run.py. (The topology and budget checks live in test_box_reset.py.)"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CORES_ENV = ROOT / "tools" / "box" / "cores.env"
BOX_RUN = ROOT / "tools" / "box_run.py"


def env():
    return dict(ln.split("=", 1) for ln in CORES_ENV.read_text().splitlines() if re.match(r"^[A-Z0-9_]+=", ln))


def cpus(spec):
    out = set()
    for part in spec.split(","):
        lo, _, hi = part.partition("-")
        out.update(range(int(lo), int(hi or lo) + 1))
    return out


def test_repo_cores_env_build_cpus_skip_the_game_siblings():
    e = env()
    assert e["BUILD_CPUS"] == "8-31,40-63"
    games = set().union(*(cpus(e[f"GPU{n}_CPUS"]) for n in range(4)))
    siblings = {c + int(e["GAME_SIBLING_OFFSET"]) for c in games}
    assert games == set(range(8)) and siblings == set(range(32, 40))
    assert not (cpus(e["BUILD_CPUS"]) & (games | siblings))       # no build thread shares a physical core with a game
    assert len(cpus(e["BUILD_CPUS"])) == 48


def test_box_run_has_no_nproc_fallback_for_the_build_cpus():
    m = re.search(r"BCPUS=\$\{BUILD_CPUS:-([^}]*)\}", BOX_RUN.read_text())
    assert m and m.group(1) == "", "BCPUS must have no default: a map sized from nproc (64) was the bug, the quota is 30.72"


def test_the_game_sets_do_not_overlap_and_fit_the_64_thread_box():
    e = env()
    sets = [cpus(e[f"GPU{n}_CPUS"]) for n in range(4)]
    assert sum(len(s) for s in sets) == len(set().union(*sets)) == 8
    assert max(max(s) for s in sets) + int(e["GAME_SIBLING_OFFSET"]) < 64
    assert int(e["BUILD_JOBS"]) == int(e["BUILDS"]) * 8                      # 2 builds of -j8 (the PC's 16-core profile)
    assert int(e["GPU_SLOTS"]) * 4 == 8 and e["GATE_GPU"] == "3" and e["CPU_ROW_TOKENS"] == "3"

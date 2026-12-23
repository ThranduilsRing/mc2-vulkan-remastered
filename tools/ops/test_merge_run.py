"""merge_run: the deterministic merge window. Real git (bare origin + slot clone + tip branches), fake rows (no build, no game)."""
import json
import shutil
import subprocess
import sys
import time
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import merge_queue  # noqa: E402
import merge_run as mr  # noqa: E402


def git(cwd, *a):
    r = subprocess.run(["git", "-C", str(cwd), *a], capture_output=True, text=True)  # background-launch: allow test fixture git/clone to completion, never the game
    assert r.returncode == 0, r.stderr
    return r.stdout.strip()


def commit(repo, files, msg):
    for f, body in files.items():
        p = Path(repo) / f
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    git(repo, "add", *files)
    git(repo, "commit", "-q", "-m", msg)
    return git(repo, "rev-parse", "HEAD")


def clone(origin, to):
    subprocess.run(["git", "clone", "-q", origin.as_posix(), str(to)], check=True, capture_output=True)  # background-launch: allow test fixture git/clone to completion, never the game
    git(to, "config", "user.email", "t@t")
    git(to, "config", "user.name", "t")


@pytest.fixture(scope="module")
def three_repos(tmp_path_factory):
    """The repos every world starts from, made once: a dozen git calls less per test."""
    home = tmp_path_factory.mktemp("merge-run-base")
    origin, dev = home / "origin.git", home / "dev"
    subprocess.run(["git", "init", "-q", "--bare", "-b", "main", str(origin)], check=True)  # background-launch: allow test fixture git/clone to completion, never the game
    clone(origin, dev)
    commit(dev, {"code/a.cpp": "a\n", "code/shared.cpp": "s0\n", "tools/t.py": "x=1\n"}, "base")
    git(dev, "push", "-q", "origin", "HEAD:main")
    clone(origin, home / "slot")
    return home


@pytest.fixture
def world(tmp_path, three_repos):
    """origin (bare) <- dev clone (makes main + tip branches) ; slot = the merge worktree clone ; ops = queue dir."""
    origin, dev, slot, ops = tmp_path / "origin.git", tmp_path / "dev", tmp_path / "slot", tmp_path / "ops"
    for repo in (origin, dev, slot):    # plain file copies: no test can change the seed or another test
        shutil.copytree(three_repos / repo.name, repo)
    for repo in (dev, slot):
        config = repo / ".git" / "config"
        text = config.read_text(encoding="utf-8")
        assert text.count((three_repos / "origin.git").as_posix()) == 1
        config.write_text(text.replace((three_repos / "origin.git").as_posix(), origin.as_posix()), encoding="utf-8", newline="\n")
    ops.mkdir()
    (ops / "state").mkdir()

    def tip(name, files, base="origin/main"):
        git(dev, "checkout", "-q", "-B", f"claude/{name}", base)
        sha = commit(dev, files, name)
        git(dev, "push", "-q", "origin", f"claude/{name}")
        with (ops / "merge-queue.txt").open("a", encoding="utf-8") as f:
            f.write(f"READY 12-16 {name} claude/{name} {sha} (t)\n")
        return sha

    return {"origin": origin, "dev": dev, "slot": slot, "ops": ops, "tip": tip, "tmp": tmp_path}


class Rows:
    """Fake row runner. fail(name, slot) -> (rc, log text) decides each row from the stacked tree it runs on."""

    def __init__(self, fail=None, verdict=True):
        self.fail = fail or (lambda name, slot: (0, "ok"))
        self.calls = []
        self.argvs = []
        self.verdict = verdict

    @staticmethod
    def name(argv):
        if any(str(a).endswith("merge_gate.py") for a in argv):
            return argv[argv.index("--stages") + 1].split(",")[0] if "--stages" in argv else "gate"
        rows = argv[argv.index("--") + 1:]
        return rows[0].split(":")[0] if rows[0].startswith("pytest:") else rows[0]

    def __call__(self, argv, cwd, env, log, timeout):
        rows = self
        rows.argvs.append(list(argv))

        class J:
            def wait(self):
                many = argv[argv.index("--") + 1:] if "--" in argv else []
                if Path(log).name == "sim.log":   # merge_run's one pc_run for the sim rows: answer with pc_run's `row=` lines
                    head, lines, worst = git(cwd, "rev-parse", "HEAD"), [], 0
                    for n in many:
                        rows.calls.append((n, head, timeout))
                        rc, text = rows.fail(n, Path(cwd))
                        rl = Path(log).parent / "rows" / (n.replace(":", "_") + ".log")
                        rl.parent.mkdir(parents=True, exist_ok=True)
                        rl.write_text(text, encoding="utf-8")
                        lines.append(f"[pc_run] row={n} rc={rc} secs=1 log={rl}")
                        worst = worst or rc
                    Path(log).write_text("\n".join(lines) + "\n", encoding="utf-8")
                    assert env.get("MC2_BOX_MERGE") == "1" and "--no-build" in argv
                    return worst, False
                n = rows.name(argv)
                rows.calls.append((n, git(cwd, "rev-parse", "HEAD"), timeout))
                rc, text = rows.fail(n, Path(cwd))
                Path(log).parent.mkdir(parents=True, exist_ok=True)
                Path(log).write_text(text, encoding="utf-8")
                if n == "gate" and rc == 0 and rows.verdict:
                    d = Path(argv[argv.index("--proofs-dir") + 1])
                    d.mkdir(parents=True, exist_ok=True)
                    (d / "gate-verdict.json").write_text("{}", encoding="utf-8")
                assert env.get("MC2_BOX_MERGE") == "1"
                return rc, False
        return J()


def make(world, rows, **kw):
    tools, pushed, detached = [], [], []

    def sh(argv, cwd=None, timeout=300):
        s = " ".join(str(a) for a in argv)
        if argv[0] == "git":
            if "mc2-maintools" in s or str(world["tmp"] / "mt") in s:
                return 0, ""
            return mr.sh(argv, cwd, timeout)
        tools.append(s)
        if "main_red_alarm.py" in s and " push" in s:
            if "--dry-run" not in s:
                rc, out = mr.sh(["git", "-C", str(world["slot"]), "push", "-q", "origin", "HEAD:main"])
                assert rc == 0, out
                pushed.append(git(world["slot"], "rev-parse", "HEAD"))
            return 0, "pushed"
        return 0, "ok"

    cfg = mr.Cfg(kw.pop("window", "merge-1216-160000"), str(world["slot"]), str(world["tmp"] / "inst" / "merge-standing"), str(world["ops"]),
                 proofs=str(world["tmp"] / "proofs"), maintools=str(world["tmp"] / "mt"), base_tree=str(world["tmp"] / "basetree"), sh=sh, launch=rows,
                 detach=lambda argv, cwd: detached.append(argv) or 4321, **kw)
    m = mr.Merge(cfg)
    return m, tools, pushed, detached


def queue(world):
    return {e.item: (e.state, e.detail) for e in merge_queue.entries(world["ops"])}


def w135(world):
    p = world["ops"] / "W135-queue.txt"
    return p.read_text(encoding="utf-8") if p.exists() else ""


@pytest.fixture(autouse=True)
def _no_standing_prepare(monkeypatch):
    monkeypatch.setattr(mr.merge_install, "prepare", lambda *a, **k: ("REUSE", Path(".")))


def test_green_stack_is_pushed_with_its_verdict_and_every_step_timed(world):
    a = world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    b = world["tip"]("02-b", {"code/b.cpp": "b\n"})
    t = world["tip"]("03-tool", {"tools/t.py": "x=2\n"})
    rows = Rows()
    m, tools, pushed, detached = make(world, rows)
    assert m.run() == 0
    head = git(world["origin"], "rev-parse", "main")
    assert pushed == [head] and git(world["origin"], "show", "main:code/a.cpp") == "a2" and git(world["origin"], "show", "main:tools/t.py") == "x=2"
    names = [c[0] for c in rows.calls]
    assert set(names) == {"lint", "contracts", "build", *mr.SIM_CHAIN, "unit", "gate"} and len(names) == len(set(names))   # every row once
    assert names.index("build") < min(names.index(n) for n in ("gate", "unit", *mr.SIM_CHAIN))      # build first, then phase B
    sim = [n for n in names if n in mr.SIM_CHAIN]
    assert sim == list(mr.SIM_CHAIN)                                                       # one pc_run, rows in order
    assert all(c[1] == head for c in rows.calls)                                                      # every row on the pushed tree
    assert {c[0]: c[2] for c in rows.calls}["gate"] == mr.ROW_TIMEOUT["gate"]                        # per-row caps
    push = next(x for x in tools if "main_red_alarm.py" in x and " push" in x)
    assert "--verdict" in push and "gate-verdict.json" in push and "--tooling-only" not in push
    assert any("merge_latency.py" in x and " finish" in x and f"01-a:{a}" in x for x in tools)
    assert any(" accept --verdict" in x for x in tools) and any(" guard --gated " + head in x for x in tools)
    assert sum("--phase post" in x for x in tools) == 3 and sum("--phase pre" in x for x in tools) == 3
    pp = detached[0]
    assert str(pp[1]).endswith("post_push.py") and pp[pp.index("--window") + 1] == "merge-1216-160000" and pp[pp.index("--tree") + 1] == str(world["slot"])
    log = w135(world)
    assert f"MERGE_RUN merge-1216-160000 PUSHED {head[:12]}" in log and "prepare=" in log and "gate1=" in log and "rows[" in log
    assert not (world["ops"] / "state" / "hb" / "merge-1216-160000").exists() and not (world["ops"] / "state" / mr.FALLBACK_FILE).exists()
    assert b and t


def test_tooling_only_stack_skips_build_and_game_rows_and_pushes_tooling_only(world):
    world["tip"]("01-tool", {"tools/t.py": "x=3\n", "scripts/tests/test_new.py": "def test_x(): pass\n"})
    rows = Rows()
    m, tools, pushed, _ = make(world, rows)
    assert m.run() == 0 and len(pushed) == 1
    assert sorted(c[0] for c in rows.calls) == ["contracts", "lint", "pytest"]
    assert any("--tooling-only" in x and " push" in x for x in tools)


def rebase_briefs(world):
    d = world["ops"] / "queue" / "ready"
    return {f.name: f.read_text(encoding="utf-8") for f in sorted(d.glob("*.md"))} if d.is_dir() else {}


def test_conflicting_tip_is_handed_back_to_its_lane_with_a_rebase_brief_and_the_rest_lands(world):
    """12-17: a conflicting tip went TO-AGENT, the agent merge ran 45 min and was killed unpushed, the tip looped. Now: HANDBACK + REBASE brief."""
    world["tip"]("01-a", {"code/shared.cpp": "s1\n"})
    c = world["tip"]("02-c", {"code/shared.cpp": "s2\n"})
    m, tools, pushed, _ = make(world, Rows())
    assert m.run() == 0 and len(pushed) == 1 and git(world["origin"], "show", "main:code/shared.cpp") == "s1"
    st = queue(world)
    assert st["02-c"][0] == "HANDBACK" and "rebase-conflict" in st["02-c"][1] and "code/shared.cpp" in st["02-c"][1]
    assert not (world["ops"] / "state" / mr.FALLBACK_FILE).exists()   # never the LLM merge for a conflict
    (name, text), = rebase_briefs(world).items()
    assert "rebase" in name and "02-c" in name and c[:9] in name
    head = text.split("\n\n")[0]
    assert "status: READY" in head and "branch: claude/02-c" in head and "model: sonnet" in head and "class: urgent" in head
    assert "code/shared.cpp" in text and "origin/main" in text and "merge_queue.py ready" in text
    assert "HANDBACK 02-c" in w135(world) and "TO-AGENT" not in w135(world)
    m2, _, _, _ = make(world, Rows(), window="merge-1216-170000")   # a second window never writes the same brief twice
    m2.run()
    assert len(rebase_briefs(world)) == 1


def test_tests_appended_on_both_sides_are_union_resolved_and_gated(world):
    """Both tips append a TEST_CASE / a test registration at the same spot: keep both (union), the gate judges the result."""
    _on_main(world, {"tests/unit/test_env.cpp": "// head\nTEST_CASE(\"a\") {}\n", "tests/unit/CMakeLists.txt": "add(a)\n"})
    world["tip"]("01-b", {"tests/unit/test_env.cpp": "// head\nTEST_CASE(\"a\") {}\nTEST_CASE(\"b\") {}\n", "tests/unit/CMakeLists.txt": "add(a)\nadd(b)\n",
                          "code/b.cpp": "b\n"})
    world["tip"]("02-c", {"tests/unit/test_env.cpp": "// head\nTEST_CASE(\"a\") {}\nTEST_CASE(\"c\") {}\n", "tests/unit/CMakeLists.txt": "add(a)\nadd(c)\n",
                          "code/c.cpp": "c\n"})
    m, _, pushed, _ = make(world, Rows())
    assert m.run() == 0 and len(pushed) == 1
    body = git(world["origin"], "show", "main:tests/unit/test_env.cpp")
    assert 'TEST_CASE("b")' in body and 'TEST_CASE("c")' in body and "<<<<" not in body
    cm = git(world["origin"], "show", "main:tests/unit/CMakeLists.txt")
    assert "add(b)" in cm and "add(c)" in cm and "<<<<" not in cm
    assert git(world["origin"], "show", "main:code/c.cpp") == "c"
    st = queue(world)
    assert st["01-b"][0] != "HANDBACK" and st["02-c"][0] != "HANDBACK" and rebase_briefs(world) == {}
    assert "UNION 02-c" in w135(world)


def test_a_test_file_conflict_on_the_same_lines_is_handed_back_not_unioned(world):
    _on_main(world, {"tests/unit/test_env.cpp": "CHECK(1);\n"})
    world["tip"]("01-b", {"tests/unit/test_env.cpp": "CHECK(2);\n"})
    world["tip"]("02-c", {"tests/unit/test_env.cpp": "CHECK(3);\n"})
    m, _, pushed, _ = make(world, Rows())
    assert m.run() == 0 and len(pushed) == 1 and git(world["origin"], "show", "main:tests/unit/test_env.cpp") == "CHECK(2);"
    assert queue(world)["02-c"][0] == "HANDBACK" and len(rebase_briefs(world)) == 1 and "UNION" not in w135(world)


def test_a_conflict_in_code_next_to_a_test_list_is_handed_back_whole(world):
    _on_main(world, {"tests/unit/CMakeLists.txt": "add(a)\n"})
    world["tip"]("01-b", {"tests/unit/CMakeLists.txt": "add(a)\nadd(b)\n", "code/shared.cpp": "s1\n"})
    world["tip"]("02-c", {"tests/unit/CMakeLists.txt": "add(a)\nadd(c)\n", "code/shared.cpp": "s2\n"})
    m, _, pushed, _ = make(world, Rows())
    assert m.run() == 0 and len(pushed) == 1 and "add(c)" not in git(world["origin"], "show", "main:tests/unit/CMakeLists.txt")
    st = queue(world)
    assert st["02-c"][0] == "HANDBACK" and "code/shared.cpp" in next(iter(rebase_briefs(world).values()))
    assert git(world["slot"], "status", "--porcelain", "--untracked-files=no") == ""   # never left mid-cherry-pick


def test_failing_row_naming_a_tip_hands_that_tip_back_and_regates_the_rest_once(world):
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-bad", {"code/broken_thing.cpp": "x\n"})
    fail = lambda n, slot: (1, "error C2065 in code/broken_thing.cpp(3)") if n == "unit" and (slot / "code/broken_thing.cpp").exists() else (0, "ok")
    rows = Rows(fail)
    m, tools, pushed, _ = make(world, rows)
    assert m.run() == 0 and len(pushed) == 1
    st = queue(world)
    assert st["02-bad"][0] == "HANDBACK" and st["01-a"] == ("CLAIMED", "merge-1216-160000")   # merge_latency (faked) flips DONE
    assert git(world["origin"], "show", "main:code/a.cpp") == "a2"
    assert [c[0] for c in rows.calls].count("gate") == 2   # gated, then the survivors re-gated once
    assert "gate1 FAILED rows: unit" in w135(world)


def test_unattributable_red_is_bisected_by_drop_one_probes(world):
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-b", {"code/b.cpp": "b\n"})
    world["tip"]("03-c", {"code/c.cpp": "c\n"})
    fail = lambda n, slot: (1, "desync at frame 4410") if n == "determinism:mc2_10" and (slot / "code/b.cpp").exists() else (0, "ok")
    rows = Rows(fail)
    m, tools, pushed, _ = make(world, rows)
    assert m.run() == 0 and len(pushed) == 1
    assert queue(world)["02-b"][0] == "HANDBACK"
    assert git(world["origin"], "show", "main:code/c.cpp") == "c"
    probes = [c for c in rows.calls if c[0] == "determinism:mc2_10"]
    assert len(probes) == 5   # gate1, flake rerun (still red), probe without 03-c (still red), probe without 02-b (green), re-gate


def test_red_again_after_the_regate_hands_back_the_single_survivor_after_a_rerun_never_the_agent(world):
    """brief 191 item 3: ONE runtime tip red after the same-tree rerun is handed back (attribution is unique), exit 10, no fallback."""
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-b", {"code/broken_b.cpp": "b\n"})
    fail = lambda n, slot: (1, "code/broken_b.cpp: error") if n == "unit" and (slot / "code/broken_b.cpp").exists() else (1, "flaky") if n == "gate" and m.gate_n >= 2 else (0, "ok")
    rows = Rows(lambda n, s: fail(n, s))
    m, tools, pushed, _ = make(world, rows)
    assert m.run() == 10 and pushed == []
    st = queue(world)
    assert st["01-a"][0] == "HANDBACK" and st["02-b"][0] == "HANDBACK"
    assert [c[0] for c in rows.calls].count("gate") == 3   # gate1, the survivor's re-gate (red), its same-tree rerun (red)
    _no_agent(world)
    assert not (world["ops"] / "state" / merge_queue.SHRINK_FILE).exists()
    assert "FALLBACK(" not in w135(world) and "HANDBACK 01-a" in w135(world)


def _no_agent(world):
    assert not (world["ops"] / "state" / mr.FALLBACK_FILE).exists()


def _shrink(world):
    return json.loads((world["ops"] / "state" / merge_queue.SHRINK_FILE).read_text())


def test_ambiguous_red_on_four_tips_shrinks_to_two_and_three_windows_end_pushed(world):
    """brief 191: an unattributable red the drop-one probes cannot pin shrinks the stack (ceil(4/2)=2); the next window claims exactly the
    oldest two, never the LLM merge. Three consecutive windows on a 4-tip stack end PUSHED."""
    for i, n in enumerate(("01-a", "02-b", "03-c", "04-d")):
        world["tip"](n, {f"code/{n}.cpp": f"{i}\n"})
    # red whenever 3+ of them are stacked (no file named: an interaction nobody can pin)
    fail = lambda n, s: (1, "FATAL ERROR: timeout") if n == "unit" and len(git(s, "diff", "--name-only", "origin/main", "HEAD").split()) >= 3 else (0, "ok")
    m, _, pushed, _ = make(world, Rows(fail), window="merge-w1")
    assert m.run() == 11 and pushed == []
    _no_agent(world)
    rec = _shrink(world)
    assert rec["next_n"] == 2 and [s.split(":")[0] for s in rec["specs"]] == ["01-a", "02-b", "03-c", "04-d"] and rec["resume"] is False
    assert "MERGE_RUN merge-w1 SHRINK 4 -> 2 (" in w135(world) and "LLM merge" not in w135(world)
    assert {v[0] for v in queue(world).values()} == {"READY"}
    m2, _, pushed2, _ = make(world, Rows(fail), window="merge-w2")
    assert m2.run() == 0 and len(pushed2) == 1
    st = queue(world)
    assert st["01-a"] == st["02-b"] == ("CLAIMED", "merge-w2") and st["03-c"][0] == st["04-d"][0] == "READY"   # exactly the oldest 2
    assert not (world["ops"] / "state" / merge_queue.SHRINK_FILE).exists()   # consumed at claim
    merge_queue.done(world["ops"], pushed2[0], ["01-a", "02-b"])
    m3, _, pushed3, _ = make(world, Rows(fail), window="merge-w3")
    assert m3.run() == 0 and len(pushed3) == 1 and git(world["origin"], "show", "main:code/04-d.cpp") == "3"
    _no_agent(world)


def test_budget_only_fallback_resumes_the_frozen_stack_same_size_once_then_halves(world):
    """Red rows with no budget left to rerun or probe: the next window resumes the SAME frozen sha (passing rows reuse receipts), never an
    agent merge; a second budget-only fallback on that resumed stack halves it (bounded)."""
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-b", {"code/b.cpp": "b\n"})
    red = {"on": True}
    fail = lambda n, s: (1, "tier1 FAIL (no file)") if n == "gate" and red["on"] else (0, "ok")
    m, _, pushed, _ = make(world, Rows(fail), window="merge-b1", budget_s=0)
    assert m.run() == 11 and pushed == []
    _no_agent(world)
    rec = _shrink(world)
    frozen = m.head
    assert rec["next_n"] == 2 and rec["resume"] is True and rec["stack_head"] == frozen and "SHRINK 2 -> 2" in w135(world)
    rows2 = Rows(fail)
    m2, _, pushed2, _ = make(world, rows2, window="merge-b2", budget_s=0)
    assert m2.run() == 11 and m2.head == frozen and rows2.calls and all(c[1] == frozen for c in rows2.calls)   # the frozen sha, not a rebuild
    rec2 = _shrink(world)
    assert rec2["next_n"] == 1 and rec2["resume"] is False
    red["on"] = False
    m3, _, pushed3, _ = make(world, Rows(fail), window="merge-b3")
    assert m3.run() == 0 and len(pushed3) == 1 and queue(world)["01-a"] == ("CLAIMED", "merge-b3") and queue(world)["02-b"][0] == "READY"


def test_a_shrink_record_naming_a_tip_no_longer_ready_is_ignored_and_removed(world):
    a = world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-b", {"code/b.cpp": "b\n"})
    merge_queue.write_shrink(world["ops"], "merge-old", "x", [f"01-a:{a}", "02-gone:deadbeef"], 1)
    m, _, pushed, _ = make(world, Rows(), window="merge-s1")
    assert m.run() == 0 and queue(world)["02-b"] == ("CLAIMED", "merge-s1")   # the full stack
    assert not (world["ops"] / "state" / merge_queue.SHRINK_FILE).exists()


def test_contracts_red_then_green_on_the_rerun_runs_the_full_gate_it_skipped(world):
    """merge-1217-091606: contracts red (no tip named) skipped the full gate; the rerun healed contracts but never ran the gate, so no
    gate-verdict.json existed and the window fell back to the agent. The rerun runs the gate it skipped."""
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-b", {"code/b.cpp": "b\n"})
    seen = []

    def fail(n, s):
        if n == "contracts":
            seen.append(n)
            if len(seen) == 1:
                return 1, "FAIL vfx_indexed.vert.slang"
        return 0, "ok"
    rows = Rows(fail)
    m, _, pushed, _ = make(world, rows)
    assert m.run() == 0 and len(pushed) == 1
    names = [c[0] for c in rows.calls]
    assert names.count("contracts") == 2 and names.count("gate") == 1 and names.index("gate") > len(names) - 1 - names[::-1].index("contracts")
    assert "FLAKE" in w135(world) and "no gate-verdict" not in w135(world)
    _no_agent(world)


def test_look_pending_tip_is_handed_back_unmerged(world):
    world["tip"]("01-look", {"code/a.cpp": "a3\n"})
    world["tip"]("02-b", {"code/b.cpp": "b\n"})
    d = world["ops"] / "queue" / "ready"
    d.mkdir(parents=True)
    (d / "01-look.md").write_text("status: READY\nlook: pending owner A/B\n\nbody\n", encoding="utf-8")
    m, tools, pushed, _ = make(world, Rows())
    assert m.run() == 0 and len(pushed) == 1
    assert queue(world)["01-look"][0] == "HANDBACK" and git(world["origin"], "show", "main:code/a.cpp") == "a"


def test_origin_main_moving_under_the_gate_never_pushes(world):
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    def fail(n, slot):
        if n == "gate":   # someone pushes to main mid-gate
            commit(world["dev"], {"x.txt": "1"}, "other")
            git(world["dev"], "push", "-q", "origin", "HEAD:main")
        return 0, "ok"
    git(world["dev"], "checkout", "-q", "-B", "other", "origin/main")
    m, _, pushed, _ = make(world, Rows(fail))
    assert m.run() == 11 and pushed == [] and queue(world)["01-a"][0] == "READY"


def _main_moves_mid_gate(world, *commits):
    """Rows whose gate pushes `commits` (one {file: text} each) to origin/main once, as a tooling push landing during the gate (12-17)."""
    done = []

    def fail(n, slot):
        if n == "gate" and not done:
            done.append(1)
            git(world["dev"], "fetch", "-q", "origin")
            git(world["dev"], "checkout", "-q", "-B", "main", "origin/main")
            for i, files in enumerate(commits):
                commit(world["dev"], files, f"tooling {i}")
            git(world["dev"], "push", "-q", "origin", "HEAD:main")
        return 0, "ok"
    return Rows(fail)


def test_origin_main_moving_by_tooling_only_commits_replays_the_gated_stack_and_pushes_it(world):
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    m, tools, pushed, detached = make(world, _main_moves_mid_gate(world, {"tools/m.py": "1\n"}, {"docs/n.md": "x\n", "scripts/tests/test_m.py": "x=1\n"}))
    assert m.run() == 0 and len(pushed) == 1
    head = git(world["origin"], "rev-parse", "main")
    assert pushed == [head] and git(world["origin"], "show", "main:code/a.cpp") == "a2" and git(world["origin"], "show", "main:tools/m.py") == "1"
    gated = detached[0][detached[0].index("--head") + 1]
    assert gated != head and git(world["slot"], "rev-parse", "HEAD") == gated   # the deploy reads the gated tree, the one the verdict names
    assert git(world["slot"], "diff", "--name-only", gated, head).split() == ["docs/n.md", "scripts/tests/test_m.py", "tools/m.py"]
    push = next(x for x in tools if "main_red_alarm.py" in x and " push" in x)
    assert "--verdict" in push and "gate-verdict.json" in push
    assert any(" guard --gated " + head in x for x in tools) and any(" accept --verdict" in x for x in tools)
    assert len([r for r in m.rows if r.name == "gate"]) == 1                       # no re-gate
    assert "MERGE_RUN merge-1216-160000 REBASED over 2 tooling-only commit(s) " in w135(world)


@pytest.mark.parametrize("files", [
    {"scripts/smoke_lib/playpath_checks.py": "x=1\n"},   # the gate's game rows consume it: the verdict never judged it
    {"tools/pc_run.py": "x=1\n"},                        # the gate's row runner
    {"code/b.cpp": "b\n"},
    {"tools/t.py": "x=9\n"},                             # tooling, but the stack touches it too: the pushed file would be a merge nobody gated
])
def test_origin_main_moving_by_anything_but_disjoint_tooling_still_falls_back(world, files):
    world["tip"]("01-a", {"code/a.cpp": "a2\n", "tools/t.py": "x=2\n"})
    m, _, pushed, _ = make(world, _main_moves_mid_gate(world, files))
    assert m.run() == 11 and pushed == [] and queue(world)["01-a"][0] == "READY"
    assert "REBASED" not in w135(world)


def test_no_push_measures_without_touching_the_queue(world):
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    before = (world["ops"] / "merge-queue.txt").read_text()
    m, tools, pushed, detached = make(world, Rows(), no_push=True)
    assert m.run() == 0 and pushed == [] and detached == []
    assert (world["ops"] / "merge-queue.txt").read_text() == before and "DRYRUN-GREEN" in w135(world)
    assert any("--dry-run" in x for x in tools)


def test_nothing_ready_is_a_clean_exit(world):
    m, _, pushed, _ = make(world, Rows())
    assert m.run() == 0 and pushed == [] and "NOTHING-TO-MERGE" in w135(world)


def test_attribute_scores_named_files_then_the_only_runtime_tip():
    a, b, t = mr.Tip("a", "", "1", {"code/alpha_render.cpp"}), mr.Tip("b", "", "2", {"code/beta.cpp"}), mr.Tip("t", "", "3", {"tools/x.py"})
    assert mr.attribute("unit", "fail in C:\\src\\code\\alpha_render.cpp(12)", [a, b, t]) == [a]
    assert mr.attribute("unit", "no names here", [a, b, t]) == []
    assert mr.attribute("determinism:mc2_10", "crash", [a, t]) == [a]          # one runtime tip: a runtime-only row can only be it
    assert mr.attribute("lint", "nothing", [a, t]) == []


def test_look_flag():
    assert mr.look_flag("status: READY\nlook: none\n\nbody") == ""
    assert mr.look_flag("status: READY\nlook: owner A/B\n") == "owner a/b"
    assert mr.look_flag("status: READY\n\nlook: later in the body\n") == ""


def test_job_timeout_kills_the_child_tree_fast(tmp_path):
    t = time.monotonic()
    j = mr.Job([sys.executable, "-c", "import time; time.sleep(60)"], str(tmp_path), None, tmp_path / "x.log", 2)
    rc, to = j.wait()
    assert (rc, to) == (124, True) and time.monotonic() - t < 30 and "TIMEOUT" in (tmp_path / "x.log").read_text()
    rc, to = mr.Job([sys.executable, "-c", "print('hi')"], str(tmp_path), None, tmp_path / "y.log", 30).wait()
    assert (rc, to) == (0, False) and "hi" in (tmp_path / "y.log").read_text()


def test_tip_with_a_merge_commit_is_handed_back_for_a_rebase_not_cherry_picked(world):
    dev = world["dev"]
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    git(dev, "checkout", "-q", "-B", "side", "origin/main")
    commit(dev, {"code/m1.cpp": "1\n"}, "side")
    git(dev, "checkout", "-q", "-B", "claude/02-m", "origin/main")
    commit(dev, {"code/m2.cpp": "2\n"}, "m2")
    git(dev, "merge", "-q", "--no-ff", "-m", "merge side", "side")
    sha = git(dev, "rev-parse", "HEAD")
    git(dev, "push", "-q", "origin", "claude/02-m")
    with (world["ops"] / "merge-queue.txt").open("a", encoding="utf-8") as f:
        f.write(f"READY 12-16 02-m claude/02-m {sha} (t)\n")
    m, _, pushed, _ = make(world, Rows())
    assert m.run() == 0 and len(pushed) == 1 and queue(world)["02-m"][0] == "HANDBACK"
    assert not (world["ops"] / "state" / mr.FALLBACK_FILE).exists()
    (name, text), = rebase_briefs(world).items()
    assert "02-m" in name and "merge commits" in text


def test_frozen_stack_is_reused_only_when_exactly_its_tips_survive(world):
    a = world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    b = world["tip"]("02-b", {"code/b.cpp": "b\n"})
    # an earlier window froze a stack of both tips; its sha contains 02-b
    git(world["slot"], "fetch", "-q", "origin")
    git(world["slot"], "checkout", "-q", "-B", "old", "origin/main")
    git(world["slot"], "cherry-pick", a, b)
    old = git(world["slot"], "rev-parse", "HEAD")
    merge_queue.freeze(world["ops"], "merge-old", "claude/merge-old", old, "", [f"01-a:{a}", f"02-b:{b}"])
    assert merge_queue.orphan_frozen(world["ops"], "merge-old", requeued=2)   # that window died: its stack is resumable
    d = world["ops"] / "queue" / "ready"
    d.mkdir(parents=True)
    (d / "02-b.md").write_text("status: READY\nlook: pending\n\n", encoding="utf-8")   # 02-b drops out at claim time
    m, _, pushed, _ = make(world, Rows())
    assert m.run() == 0 and len(pushed) == 1
    assert git(world["origin"], "ls-tree", "--name-only", "-r", "main").count("code/b.cpp") == 0   # the old frozen sha was NOT pushed


def test_post_push_hold_is_written_by_the_parent_before_it_exits(world):
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    m, _, pushed, detached = make(world, Rows())
    assert m.run() == 0
    hold = json.loads((world["ops"] / "state" / "post-push" / "merge-1216-160000.json").read_text())
    assert hold["pid"] == 4321


def test_lines_flipped_done_even_when_merge_latency_fails(world, monkeypatch):
    a = world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    m, tools, pushed, _ = make(world, Rows())
    inner = m.c.sh
    m.c.sh = lambda argv, cwd=None, timeout=300: (1, "boom") if any("merge_latency.py" in str(x) for x in argv) else inner(argv, cwd, timeout)
    assert m.run() == 0 and queue(world)["01-a"][0] == "DONE"


def test_unattributable_red_that_is_green_on_a_rerun_is_a_flake_and_every_tip_lands(world):
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-b", {"code/b.cpp": "b\n"})
    seen = []
    def fail(n, slot):
        if n == "unit":
            seen.append(n)
            if len(seen) == 1:
                return 1, "test_net_session.cpp(121): FATAL ERROR: REQUIRE( host.connected() )"
        return 0, "ok"
    rows = Rows(fail)
    m, _, pushed, _ = make(world, rows)
    assert m.run() == 0 and len(pushed) == 1
    assert queue(world)["01-a"][0] == queue(world)["02-b"][0] == "CLAIMED"   # neither handed back (merge_latency faked)
    assert "FLAKE rows red then green" in w135(world) and len(seen) == 2
    assert [c[0] for c in rows.calls].count("gate") == 1   # only the red row reran


def test_build_infra_rc3_falls_back_without_blaming_a_tip(world):
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    m, _, pushed, _ = make(world, Rows(lambda n, s: (3, "pack_assets: Python 3.14 or newer is required") if n == "build" else (0, "ok")))
    assert m.run() == 13 and pushed == [] and queue(world)["01-a"][0] == "READY"
    assert "infra failure rc=3" in w135(world) and "MERGE_RUN merge-1216-160000 ENV " in w135(world)
    _no_agent(world)
    assert not (world["ops"] / "state" / merge_queue.SHRINK_FILE).exists()   # the environment, not the stack: no shrink


def test_rows_get_git_coreutils_on_path(tmp_path):
    d = tmp_path / "usrbin"
    d.mkdir()
    env = mr.with_git_tools({"Path": "C:/Windows"}, dirs=(str(d), str(tmp_path / "missing")))
    assert env["Path"].split(";")[-1] == str(d) and "missing" not in env["Path"]
    assert mr.with_git_tools(dict(env), dirs=(str(d),))["Path"] == env["Path"]   # idempotent


def test_environment_failure_falls_back_without_rerun_or_handback(world):
    """An environment red is rerun once in place (owner 12-17 14:38); still red, the window ends ENV: no probe, no handback, no shrink."""
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-b", {"code/b.cpp": "b\n"})
    rows = Rows(lambda n, s: (1, "scripts/check-contracts.sh: line 56: dirname: command not found\n| contracts | FAIL (127) |") if n == "gate" else (0, "ok"))
    m, _, pushed, _ = make(world, rows)
    assert m.run() == 13 and pushed == []
    assert [c[0] for c in rows.calls].count("gate") == 2 and {queue(world)["01-a"][0], queue(world)["02-b"][0]} == {"READY"}
    assert "ENV-RETRY gate" in w135(world)
    assert "failed on the environment (command not found)" in w135(world)


def test_sim_rows_run_as_one_pc_run_on_the_standing_install_and_a_missing_row_line_is_red(world, tmp_path):
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    rows = Rows()
    m, *_ = make(world, rows)
    m.head = "0" * 40
    log = tmp_path / "g9" / "sim.log"

    class J:
        def __init__(self, argv, cwd, env, lg, timeout):
            assert argv[argv.index("--install") + 1] == m.c.install and "--no-build" in argv and argv[-3:] == ["smoke-lite", "determinism:mc2_10", "saveload:mc2_10"]
            Path(lg).parent.mkdir(parents=True, exist_ok=True)
            Path(lg).write_text("[pc_run] row=determinism:mc2_10 rc=0 secs=33 log=nowhere.log\n[pc_run] row=smoke-lite reused PASS receipt (same tree abc) saved=99s log=x.log\n",
                                encoding="utf-8")

        def wait(self):
            return 1, False
    m.c.launch = J
    m.pdir = tmp_path
    names = ["smoke-lite", "determinism:mc2_10", "saveload:mc2_10"]
    out = m.run_rows(names, m.pc(names), "g9")
    assert out["smoke-lite"].ok
    assert out["determinism:mc2_10"].ok and out["determinism:mc2_10"].secs == 33 and out["determinism:mc2_10"].log == str(log)
    assert out["saveload:mc2_10"].rc == 1 and not out["saveload:mc2_10"].ok


def test_contracts_run_beside_the_build_and_a_red_one_skips_the_full_gate(world):
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-b", {"code/b.cpp": "b\n"})
    rows = Rows(lambda n, s: (2, "PARTIAL") if n == "contracts" else (0, "ok"))   # merge_gate: PARTIAL = every selected stage green
    m, _, pushed, _ = make(world, rows)
    assert m.run() == 0 and len(pushed) == 1
    names = [c[0] for c in rows.calls]
    assert names.index("contracts") < names.index("gate")
    assert [c for c in rows.argvs if "--stages" in c][0][-2] == "contracts,harnesses"   # harnesses leave the full gate's serial pre-gate
    bad = Rows(lambda n, s: (1, "contract FAIL in code/b.cpp") if n == "contracts" and (s / "code/b.cpp").exists() else (0, "ok"))
    world["tip"]("03-c", {"code/c.cpp": "c\n"})
    world["tip"]("04-d", {"code/b.cpp": "b2\n"})
    m, _, pushed, _ = make(world, bad, window="merge-1216-170000")
    m.run()
    g1 = [c for c in bad.calls if c[0] in ("contracts", "gate")]
    assert g1[0][0] == "contracts" and ("gate", g1[0][1]) not in {(c[0], c[1]) for c in bad.calls}   # no full gate on the red stack


def test_a_pc_run_row_is_attributed_from_its_detail_log_not_the_wrapper(world):
    """merge-1217-001055: the unit row's own log is pc_run's 10-line wrapper; the failing doctest cases (test_texture_decode.cpp, touched by one
    tip) sit in the `row=unit ... log=<detail>` file. Attribution must read that file: the tip is handed back with no rerun and no probe."""
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-tga", {"tests/unit/test_texture_decode.cpp": "x\n"})
    detail = world["tmp"] / "pcrun" / "unit.log"
    detail.parent.mkdir(parents=True, exist_ok=True)
    detail.write_text("noise: A:\\Games\\mc2-slot01\\code\\a.cpp(12) logged in passing\n---- failing doctest cases (file:line, name) ----\nA:\\Games\\mc2-slot01\\tests\\unit\\test_texture_decode.cpp(405):  TEST CASE: x\n",
                      encoding="utf-8")

    def fail(n, slot):
        if n == "unit" and (slot / "tests/unit/test_texture_decode.cpp").exists():
            return 1, f"[pc_run] row=unit rc=1 secs=61 log={detail}\n[pc_run] verdict=FAIL rows=1 total=61s\n"
        return 0, "ok"
    rows = Rows(fail)
    m, _, pushed, _ = make(world, rows)
    assert m.run() == 0 and len(pushed) == 1
    assert queue(world)["02-tga"][0] == "HANDBACK"
    names = [c[0] for c in rows.calls]
    assert names.count("unit") == 2 and "FLAKE" not in w135(world) and "rerun" not in w135(world)   # gate1 + the survivors' re-gate, no rerun


def test_sim_chain_is_headless_so_the_gate_owns_the_one_gpu():
    """The PC has one XTX. smoke-lite (run_smoke --lite: mc2_01/mc2_10 boot) repeats merge_gate's tier1 (mc2_01 + mc2_10, validation on) and held
    the GPU lease 120 s while the gate's mission-load/tier1 waited (merge-1217-001055). The window's only GPU rows are the gate's."""
    assert "smoke-lite" not in mr.SIM_CHAIN and all(n.startswith(("determinism:", "saveload:")) for n in mr.SIM_CHAIN)


def test_a_contracts_rows_input_scope_line_never_pins_a_tip():
    """merge-1217-011201: scripts_tests failed on test_merge_speedups (passes alone, a board-load flake) and its `ROW INPUTS (native/baseline/
    allowlist): tests/unit/test_game_rules.cpp, ...` line - the files that merely SELECTED the row - pinned tips 144 then 139: two wrong
    handbacks and a fallback. That line names the stack's own files by construction; with nothing else named the red is unattributed (rerun)."""
    a = mr.Tip("144", "b", "s", files={"tests/unit/test_game_rules.cpp", "tests/unit/test_mission_environment.cpp"})
    b = mr.Tip("160", "b", "s", files={"tools/laptop_gate.py"})
    log = ("  --- scripts_tests ---\n    ROW INPUTS (native/baseline/allowlist): tests/unit/test_game_rules.cpp, tests/unit/test_mission_environment.cpp\n"
           "    FAILED scripts/tests/test_merge_speedups.py::test_unit_runner_engine_cache_layout_and_required_coverage[Ninja-]\n")
    assert mr.attribute("contracts", log, [a, b]) == []


# ---------------------------------------------------------------------------------------------------------------------- main red is not a tip's fault
MAIN_RED_LOG = ("  scripts_tests                              375.12s  FAIL  <---\n"
                "        why> FAIL: scripts/tests/test_laptop_host_env.py (rc=1) scripts/tests/test_laptop_host_env.py::test_ho...\n"
                "    ROW INPUTS (native/baseline/allowlist): code/a.cpp\n"
                "    FAIL: scripts/tests/test_laptop_host_env.py (rc=1) scripts/tests/test_laptop_host_env.py::test_host_default_and_env_override\n"
                "    FAILED scripts/tests/test_laptop_host_env.py::test_host_default_and_env_override\n"
                "| contracts | FAIL (1) | 465.9 |\n")
HOST_ENV_ID = "scripts/tests/test_laptop_host_env.py::test_host_default_and_env_override"


def test_failing_node_ids_are_read_from_merge_gate_and_pytest_lines_never_truncated_ones():
    ids = mr.failing_node_ids(MAIN_RED_LOG + "FAILED A:\\Games\\mc2-slot06\\tools\\ops\\test_x.py::test_y[Ninja-] - assert 0\n"
                              "FAILED tools/ops/test_x.py::test_v[Visual Studio 17 2022-]\n")
    assert ids == [HOST_ENV_ID, "tools/ops/test_x.py::test_y[Ninja-]", "tools/ops/test_x.py::test_v"]


def _base_pytest(m, red_ids, calls):
    """Wrap the merge's sh: pytest on the base tree answers rc=1 for `red_ids` (red on origin/main too), 0 otherwise."""
    inner = m.c.sh

    def sh(argv, cwd=None, timeout=300):
        if "pytest" in argv:
            calls.append((list(argv), cwd))
            node = argv[-1]
            return (1, f"FAILED {node}") if node in red_ids else (0, "1 passed")
        return inner(argv, cwd, timeout)
    m.c.sh = sh


def test_a_red_that_also_fails_on_origin_main_blocks_the_merge_and_hands_back_no_tip(world):
    """merge-1217-011201/-025038/-035903: contracts red on main (test_laptop_host_env, test_box_run_robust, ...) handed back slang-s5 each window.
    A failing node id that is red on origin/main too is nobody's tip: BLOCKED on main red, every tip READY, no rerun, no probe, no fallback."""
    _on_main(world, {"scripts/tests/test_laptop_host_env.py": "# red on main\n"})
    world["tip"]("01-slang", {"code/a.cpp": "a2\n"})
    world["tip"]("02-b", {"code/b.cpp": "b\n"})
    rows = Rows(lambda n, s: (1, MAIN_RED_LOG) if n == "contracts" else (0, "ok"))
    m, _, pushed, _ = make(world, rows)
    calls = []
    _base_pytest(m, {HOST_ENV_ID}, calls)
    assert m.run() == mr.RC_MAIN_RED and pushed == []
    st = queue(world)
    assert st["01-slang"][0] == "READY" and st["02-b"][0] == "READY"
    log = w135(world)
    assert "HANDBACK" not in log and "BLOCKED" in log and HOST_ENV_ID in log
    assert not (world["ops"] / "state" / mr.FALLBACK_FILE).exists()
    assert [c[0] for c in rows.calls].count("contracts") == 1                         # no rerun, no probe
    base = git(world["origin"], "rev-parse", "main")
    assert len(calls) == 1 and Path(calls[0][1]) == world["tmp"] / "basetree"
    assert git(world["tmp"] / "basetree", "rev-parse", "HEAD") == base                 # run on origin/main, not the stack
    cache = json.loads((world["ops"] / "state" / "main-red" / f"{base}.json").read_text())
    assert cache[HOST_ENV_ID]["red"] is True

    # the next window on the same main with the same READY tips stops in seconds: no claim, no rows, no base rerun (cached)
    rows2 = Rows()
    m2, _, pushed2, _ = make(world, rows2, window="merge-1216-170000")
    calls2 = []
    _base_pytest(m2, set(), calls2)
    assert m2.run() == mr.RC_MAIN_RED and rows2.calls == [] and calls2 == [] and pushed2 == []
    assert queue(world)["01-slang"][0] == "READY"

    # a new READY tip (maybe the fix) lifts the hold: the window runs
    world["tip"]("03-fix", {"tools/t.py": "x=9\n"})
    rows3 = Rows()
    m3, _, pushed3, _ = make(world, rows3, window="merge-1216-180000")
    assert m3.run() == 0 and len(pushed3) == 1


def test_a_red_that_passes_on_origin_main_is_still_attributed_to_the_tip(world):
    _on_main(world, {"scripts/tests/test_laptop_host_env.py": "# green on main\n"})
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-bad", {"scripts/tests/test_laptop_host_env.py": "# broke it\n"})

    def fail(n, s):
        f = s / "scripts/tests/test_laptop_host_env.py"
        return (1, MAIN_RED_LOG) if n == "contracts" and f.exists() and "broke" in f.read_text() else (0, "ok")
    m, _, pushed, _ = make(world, Rows(fail))
    calls = []
    _base_pytest(m, set(), calls)
    assert m.run() == 0 and len(pushed) == 1
    assert queue(world)["02-bad"][0] == "HANDBACK" and "BLOCKED" not in w135(world) and len(calls) == 1


def test_a_failing_test_the_stack_adds_is_not_main_red(world):
    """A node id whose file does not exist on origin/main cannot be red there: no pytest on base, normal attribution."""
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-new", {"scripts/tests/test_brand_new.py": "def test_z(): assert 0\n"})
    rows = Rows(lambda n, s: (1, "FAILED scripts/tests/test_brand_new.py::test_z") if n == "contracts" and (s / "scripts/tests/test_brand_new.py").exists() else (0, "ok"))
    m, _, pushed, _ = make(world, rows)
    calls = []
    _base_pytest(m, {"scripts/tests/test_brand_new.py::test_z"}, calls)
    assert m.run() == 0 and len(pushed) == 1 and queue(world)["02-new"][0] == "HANDBACK" and calls == []


def _on_main(world, files):
    dev = world["dev"]
    git(dev, "checkout", "-q", "-B", "main", "origin/main")
    commit(dev, files, "main change")
    git(dev, "push", "-q", "origin", "HEAD:main")


def test_contracts_row_cap_is_owner_20_minutes():
    """Owner 12-17 12:23: contracts gets a hard 20 min cap, never the 5x load factor (a slower contracts row is a hang)."""
    assert mr.ROW_TIMEOUT["contracts"] == 20 * 60


def test_a_main_red_deep_in_a_long_contracts_log_still_blocks(world):
    """merge-1217-130726: the board's FAILED lines sat 35 KB into a 395 KB contracts log; row_text kept the last 200 KB, so only the summary's
    first failing module (flaky, green on main) reached the main-red probe and a red main SHRANK the stack instead of BLOCKING. Every
    failing id in the log is probed: one red on origin/main blocks."""
    _on_main(world, {"scripts/tests/test_laptop_host_env.py": "# red on main\n", "scripts/tests/test_box_enforce.py": "# flaky\n"})
    world["tip"]("01-slang", {"code/a.cpp": "a2\n"})
    flaky = "scripts/tests/test_box_enforce.py::test_flaky_under_board_load"
    log = (f"FAIL: scripts/tests/test_box_enforce.py (rc=1) {flaky}\nFAILED {flaky}\n"
           f"FAIL: scripts/tests/test_laptop_host_env.py (rc=1) {HOST_ENV_ID}\nFAILED {HOST_ENV_ID}\n"
           + "lane_merge: pid=4242 running secs=30.0\n" * 7000
           + f"  scripts_tests                              437.00s  FAIL  <---\n        why> FAIL: scripts/tests/test_box_enforce.py (rc=1) {flaky}\n"
           "| contracts | FAIL (1) | 522.0 |\n")
    assert len(log) > 200000
    rows = Rows(lambda n, s: (1, log) if n == "contracts" else (0, "ok"))
    m, _, pushed, _ = make(world, rows)
    calls = []
    _base_pytest(m, {HOST_ENV_ID}, calls)
    assert m.run() == mr.RC_MAIN_RED and pushed == []
    assert sorted(c[0][-1] for c in calls) == sorted([flaky, HOST_ENV_ID])      # both ids probed, not just the summary's first
    assert "BLOCKED" in w135(world) and HOST_ENV_ID in w135(world)


def test_an_unreadable_gate_gpu_is_the_environment_not_a_shrink(world):
    """merge-1217-141235: tier1 failed 'host gate GPU could not be verified (adapter list unreadable)' (the WMI adapter read timed out under a
    loaded board) and the window SHRANK a stack whose contracts were green. It is an environment red: fallback 13, nothing shrunk, no handback."""
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-b", {"code/b.cpp": "b\n"})
    red = "[merge_gate] FAIL wall=276.6s | tier1: FAIL: host gate GPU could not be verified (adapter list unreadable)\n"
    rows = Rows(lambda n, s: (1, red) if n == "gate" else (0, "ok"))
    m, _, pushed, _ = make(world, rows)
    assert m.run() == 13 and pushed == []
    assert {queue(world)["01-a"][0], queue(world)["02-b"][0]} == {"READY"}
    assert "failed on the environment (host gate GPU could not be verified)" in w135(world)
    assert not (world["ops"] / "state" / merge_queue.SHRINK_FILE).exists()


def test_an_environment_red_is_rerun_in_place_and_the_window_pushes(world):
    """Owner 12-17 14:38 "Ok it should only have to redo the one check?": merge-1217-141235's tier1 hit an unreadable adapter list and the
    window ended, so the next one redid build, contracts and the gate. Now only the environment-red row reruns, once, inside the same window."""
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-b", {"code/b.cpp": "b\n"})
    seen = []

    def gate(n, s):
        if n == "gate":
            seen.append(n)
            if len(seen) == 1:
                return 1, "[merge_gate] FAIL wall=276.6s | tier1: FAIL: host gate GPU could not be verified (adapter list unreadable)\n"
        return 0, "ok"
    rows = Rows(gate)
    m, _, pushed, _ = make(world, rows)
    assert m.run() == 0 and len(pushed) == 1
    names = [c[0] for c in rows.calls]
    assert names.count("gate") == 2 and names.count("lint") == 1           # only the red row's chain reran (lint, sim, unit did not)
    assert "ENV-RETRY gate" in w135(world) and "ENV-RETRY green: gate" in w135(world)
    assert not (world["ops"] / "state" / merge_queue.SHRINK_FILE).exists()


def test_a_red_pass_runs_the_receipts_it_reused_fresh_on_the_retry(world):
    """merge-1217-153443: g1 reused a build receipt whose exe embedded another commit (a tooling-only base move) and went red on it (gate
    preflight: mc2.exe stale vs HEAD); g2, its same-tree rerun, reused the same receipt and repeated the red exactly. A red pass distrusts the
    receipts it rode: the retry runs those rows --fresh (the build relinks), so the rerun can heal."""
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    world["tip"]("02-b", {"code/b.cpp": "b\n"})
    seen = []
    reused = "[pc_run] row=build reused PASS receipt (same tree 8eafeecc763b) saved=0s log=E:/x/4c7597cb/build.log\n[pc_run] verdict=PASS rows=1\n"

    def fail(n, slot):
        if n == "build":
            return 0, reused
        if n == "gate":
            seen.append(n)
            if len(seen) == 1:
                return 1, "[merge_gate] preflight FAIL: A:/s/build64-ninja/mc2.exe stale or dirty vs HEAD c7eda5ba83 (embedded sha=4c7597cbe59c)\n"
        return 0, "ok"
    rows = Rows(fail)
    m, _, pushed, _ = make(world, rows)
    assert m.run() == 0 and len(pushed) == 1
    builds = [a for a in rows.argvs if Rows.name(a) == "build"]
    assert len(builds) == 2 and "--fresh" not in builds[0] and "--fresh" in builds[1]   # the retry did not ride the receipt again
    assert not any("--fresh" in a for a in rows.argvs if Rows.name(a) in ("lint", "unit"))   # rows that took no receipt keep their reuse
    assert "receipts it reused (build) are not reused again" in w135(world) and len(seen) == 2


def test_merge_run_publishes_the_post_push_hold_atomically(world, monkeypatch):
    """#134: merge_run wrote state/post-push/<window>.json in place too (partial JSON = no hold for the dispatcher)."""
    import os
    world["tip"]("01-a", {"code/a.cpp": "a2\n"})
    real, moved = os.replace, []
    monkeypatch.setattr(os, "replace", lambda s, d: moved.append(Path(d)) or real(s, d))
    m, _, pushed, _ = make(world, Rows())
    assert m.run() == 0
    hold = world["ops"] / "state" / "post-push" / "merge-1216-160000.json"
    assert hold in moved and json.loads(hold.read_text())["pid"] == 4321


def test_drop_one_probe_that_also_skipped_a_conflicting_tip_blames_nobody(world, monkeypatch):
    """#133: build_stack(rest, probe=True) silently skips a tip that conflicts without the dropped one; a green probe then blamed the dropped tip
    although the stack it tested lacked two tips. Only a probe that kept exactly `rest` is evidence."""
    m, _, _, _ = make(world, Rows())
    a, b, c = (mr.Tip(n, f"claude/{n}", "0" * 40) for n in ("01-a", "02-b", "03-c"))
    m.tips = [a, b, c]
    probed = []

    def build_stack(tips, probe=False):
        kept = [t for t in tips if not (t is b and a not in tips)]   # without 01-a, 02-b conflicts: the probe skips it
        probed.append([t.item for t in kept])
        return kept
    red = lambda: int("01-a" in probed[-1] or "02-b" in probed[-1])   # noqa: E731  both 01-a and 02-b break the row
    monkeypatch.setattr(m, "build_stack", build_stack)
    monkeypatch.setattr(m, "gate_stack", lambda only=None: ({"determinism:mc2_10": mr.Row("determinism:mc2_10", red(), 1.0)}, ""))
    monkeypatch.setattr(m, "left", lambda: 3600.0)
    monkeypatch.setattr(mr, "row_text", lambda log: "desync at frame 4410")
    assert m.culprits({"determinism:mc2_10": mr.Row("determinism:mc2_10", 1, 1.0)}) == []   # -01-a was green only because 02-b was skipped too
    assert probed == [["01-a", "02-b"], ["01-a", "03-c"], ["03-c"]] and m.tips == [a, b, c]
    assert "inconclusive" in w135(world)

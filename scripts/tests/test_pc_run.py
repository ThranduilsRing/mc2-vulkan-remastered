"""tools/pc_run.py and scripts/pc_profile.py: the PC-only replacement for the box rows. Pure planning, no process is started."""
import contextlib
import io
import os
import re
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))
import pc_profile  # noqa: E402
import pc_run  # noqa: E402
import console_child  # noqa: E402
from merge_gate import HEADLESS_SAVELOAD  # noqa: E402


def ctx(tmp_path):
    return pc_run.Ctx(tmp_path / "repo", tmp_path / "inst", tmp_path / "out", 4)


def flat(step):
    return [" ".join(map(str, (c["argv"] if isinstance(c, dict) and "argv" in c else c.get("shell") if isinstance(c, dict) else c))) for c in step.cmds]


def test_a_unit_row_has_a_temp_of_its_own(tmp_path):
    """12-22: main went red twice in an hour: unit tests with fixed names in the one TEMP of all lanes deleted each other's files."""
    seen = []
    for repo in ("wt-a", "wt-b"):
        ctx = pc_run.Ctx(tmp_path / repo, tmp_path / "inst", tmp_path / "out", 4)
        step = pc_run.Step("unit", "unit", "cpu", [["py", "x"]])
        with pc_run.own_temp(step, ctx) as (cmd,):
            env = pc_run.child_env(cmd["env"], ctx)
            assert cmd["argv"] == ["py", "x"] and env["TEMP"] == env["TMP"] and pc_run.Path(env["TEMP"]).is_dir()
            seen.append(env["TEMP"])
        assert step.cmds == [["py", "x"]]   # the receipt key does not see it
    assert len(set(seen)) == 2 and not any(pc_run.Path(d).exists() for d in seen)
    other = pc_run.Step("lint", "lint", "cpu", [["py", "y"]])
    with pc_run.own_temp(other, ctx) as cmds:
        assert cmds is other.cmds


def test_unit_rows_use_direct_builders_default_tree(tmp_path):
    for row in ("unit", "unit:test_vk_rt_scene"):
        cmd = pc_run.plan(row, ctx(tmp_path)).cmds[0]
        assert "--compile-cache" in cmd and "--build-root" not in cmd


def test_profile_8_and_16_cores():
    p8, p16 = pc_profile.profile(8), pc_profile.profile(16)
    assert (p8["jobs"], p8["build_pool"], p8["pytest_workers"]) == (4, 12, 3)
    assert (p16["jobs"], p16["build_pool"], p16["build_floor"], p16["pytest_workers"]) == (6, 24, 8, 6)   # 12-17 core budget
    assert p8["compile_mask"] == 0xFFF0 and p16["compile_mask"] == 0xFFFFFF00   # 16 cores: cores 0-3 (CPUs 0-7) games + harness
    assert (p8["merge_reserve"], p16["merge_reserve"]) == (0, 12)
    files = pc_profile.render_files(p16, "game0=0x3\ngame1=0xC\ncompile=0xFFFFFFF0\nlane=0xFFFFFFF0\n")
    assert files["BUILD_POOL"] == "24 8 12\n" and files["JOBS"] == "6\n" and "compile=0xFFFFFF00" in files["CPU_SPLIT"]
    assert pc_profile.render_files(p8)["BUILD_POOL"] == "12 3\n"   # no reserve: the old two-number file


def test_profile_env_beats_file(monkeypatch):
    monkeypatch.setenv("MC2_PC_CORES", "12")
    assert pc_profile.cores() == 12


def test_game_rows_ask_for_the_xtx(tmp_path):
    c = ctx(tmp_path)
    for row in ("smoke-lite", "smoke-tier1", "syncval", "capture:mc2_01:mc2_01_saved_205644", "seq:mc2_01:mc2_01_saved_205644:10",
                "screen:main_menu", "gpu-passes", "toy:day", "scene:s1", "toyfx:all"):
        s = pc_run.plan(row, c)
        assert s.kind == "game", row
        text = " ".join(flat(s)) + str([x.get("env") for x in s.cmds if isinstance(x, dict)])
        assert "--gpu 2070" not in text and "'MC2_VK_DEVICE': '2070'" not in text, row   # 12-16: the 2070 is gone
        if row not in ("syncval", "toy:day", "scene:s1", "toyfx:all"):   # syncval/toy launch directly under lane_gpu_slot
            assert "xtx" in text.lower() or "'AMD'" in text, row


def test_headless_rows_hold_no_gpu(tmp_path):
    c = ctx(tmp_path)
    for row in ("determinism:mc2_10", "saveload:mc2_16", "unit", "lint", "contracts", "pytest"):
        assert pc_run.plan(row, c).kind == "cpu", row
    assert "--headless-both" in flat(pc_run.plan("determinism:mc2_10", c))[0]
    assert "--headless" in flat(pc_run.plan("saveload:mc2_16", c))[0]


def test_pc_saveload_modes_match_merge_gate(tmp_path):
    """pc_run saveload rows run in the merge gate's mode: headless has no audio engine, so mc2_03's tutorial ABL diverges headless (728)."""
    missions = {p.stem for p in (ROOT / "tests/saveload/baselines").glob("mc2_*.json")}
    assert "mc2_03" in missions
    for mission in sorted(missions | set(HEADLESS_SAVELOAD)):
        s = pc_run.plan(f"saveload:{mission}", ctx(tmp_path))
        headless = mission in HEADLESS_SAVELOAD
        assert ("--headless" in s.cmds[0]["argv"]) == headless, mission
        assert s.kind == ("cpu" if headless else "game"), mission   # game: owner-game check, coherence gate, XTX
        if not headless:
            assert s.cmds[0]["env"]["MC2_HARNESS_GPU"] == pc_run.LANE_GPU, mission
    default = pc_run.plan("saveload", ctx(tmp_path))
    assert "--headless" not in default.cmds[0]["argv"] and default.kind == "game"


def test_determinism_mc2_24_ticks_and_audit(tmp_path):
    c = ctx(tmp_path)
    assert "--ticks 2600" in flat(pc_run.plan("determinism:mc2_24", c))[0]
    assert pc_run.plan("determinism:mc2_10:audit", c).cmds[0]["env"]["MC2_SIM_OVERLAP_AUDIT"] == "12"


def test_capture_resolution_and_env(tmp_path):
    s = pc_run.plan("capture:mc2_10:mc2_10_night:MC2_FOO=1+MC2_BAR=2@3840x2160", ctx(tmp_path))
    t = flat(s)[0]
    assert "MC2_WIDTH=3840" in t and "MC2_HEIGHT=2160" in t and "MC2_FOO=1" in t and "MC2_BAR=2" in t
    assert "mc2_10_night.json" in t


def test_capture_bookmark_file_with_drive_letter(tmp_path):
    mission, bm, cev, res = pc_run.split_capture("capture:mc2_01:G:/x/y/z.json:A=1@1920x1080")
    assert (mission, bm, cev, res) == ("mc2_01", "G:/x/y/z.json", "A=1", "1920x1080")


def test_build_width_follows_jobs(tmp_path):
    c = ctx(tmp_path)
    c.jobs = 8
    assert "-j8" in flat(pc_run.plan("unit", c))[0]


def test_unsupported_rows_say_why(tmp_path):
    for row in ("nvprof:mc2_01", "bogus"):
        s = pc_run.plan(row, ctx(tmp_path))
        assert s.kind == "unsupported" and s.note, row


def test_box_exit_rows_are_wired(tmp_path):
    san = pc_run.plan("unit-san:tsan", ctx(tmp_path))
    assert san.kind == "cpu" and not san.needs_build and "tools/unit_san.py" in san.cmds[0] and "tsan" in san.cmds[0]
    assert "tools/unit_san.py" in pc_run.plan("unit-san", ctx(tmp_path)).cmds[0]
    for arm in ("imgui", "resize"):
        s = pc_run.plan(f"syncval:{arm}", ctx(tmp_path))
        assert s.kind == "game" and "tools/local_syncval.py" in s.cmds[0]["argv"] and arm in s.cmds[0]["argv"], arm
    can = pc_run.plan("syncval:canary", ctx(tmp_path))
    assert can.kind == "game" and "tools/local_canary.py" in can.cmds[0]["argv"] and not can.needs_build


def test_toy_rows_need_toy_build(tmp_path):
    for row in ("toy:day", "scene:s1:low:day:a+b", "toyfx:all:day:1920x1080:0", "toybeam:laser"):
        assert pc_run.plan(row, ctx(tmp_path)).needs_toy, row
    s = pc_run.plan("scene:s1:low:day:--x+--y", ctx(tmp_path))
    assert "--x" in s.cmds[0]["argv"] and "--y" in s.cmds[0]["argv"]


def test_lint_row_needs_no_build(tmp_path):
    assert not pc_run.plan("lint", ctx(tmp_path)).needs_build
    assert pc_run.plan("smoke-lite", ctx(tmp_path)).needs_build


def test_no_baseline_maps_to_4():
    assert pc_run.verdict_code("determinism:mc2_10", 1, "x\nbaseline FAIL no baseline at foo") == 4
    assert pc_run.verdict_code("smoke-lite", 1, "baseline FAIL no baseline at foo") == 1


def test_2070_serialisation_is_the_host_lease_not_a_second_lock():
    assert not hasattr(pc_run, "GPU_LOCK") and not hasattr(pc_run, "gpu_launch_lock")


def test_the_gpu_slot_wrapper_pins_the_xtx_and_times_out(monkeypatch):
    calls = []
    monkeypatch.setenv("MC2_VK_DEVICE", "xtx")
    monkeypatch.setattr(pc_run.host_lease, "acquire", lambda label, timeout_s=None, **k: calls.append((label, timeout_s, pc_run.os.environ["MC2_VK_DEVICE"])))
    monkeypatch.setattr(pc_run.host_lease, "release", lambda: calls.append("release"))
    with pc_run.lane_gpu_slot("toy:day", 5) as got:
        assert got
    assert calls == [("toy:day", 5, "AMD"), "release"] and pc_run.os.environ["MC2_VK_DEVICE"] == "xtx"

    def busy(*a, **k):
        raise pc_run.host_lease.HostLeaseBusy("held by another lane")
    calls.clear()
    monkeypatch.setattr(pc_run.host_lease, "acquire", busy)
    with pc_run.lane_gpu_slot("toy:day", 1) as got:
        assert not got
    assert calls == []          # nothing acquired, nothing released


def test_bootstrap_uses_hardlinking_make_isolated_when_the_seed_is_verified(tmp_path):
    seed, inst = tmp_path / "seed", tmp_path / "inst"
    seed.mkdir()
    assert pc_run.bootstrap_cmds(inst, seed) == ([], ["--bootstrap-from", str(seed)])      # unverified seed: old full-copy path
    (seed / ".deployed_manifest.csv").write_text("x")
    pre, extra = pc_run.bootstrap_cmds(inst, seed)
    assert extra == [] and pre[0][1:] == ["scripts/make-isolated-deploy.py", "--from", str(seed), "--to", str(inst)]
    inst.mkdir()                                                                           # make-isolated refuses an existing dir
    assert pc_run.bootstrap_cmds(inst, seed) == ([], ["--bootstrap-from", str(seed)])
    (inst / "mc2.exe").write_text("x")                                                     # already installed: plain incremental deploy
    assert pc_run.bootstrap_cmds(inst, seed) == ([], [])
    assert pc_run.bootstrap_cmds(tmp_path / "other", tmp_path / "no-seed") == ([], [])


def test_detached_worktree_names_its_install_after_the_worktree_not_the_sha(tmp_path, monkeypatch, capsys):
    import subprocess
    repo = tmp_path / "wt-pool-03"
    repo.mkdir()
    for cmd in (["init", "-q"], ["-c", "user.name=t", "-c", "user.email=t@x", "commit", "-q", "--allow-empty", "-m", "a"], ["checkout", "-q", "--detach"]):
        console_child.run_console(subprocess.run, ["git", "-C", str(repo), *cmd], check=True, capture_output=True)  # background-launch: allow git init of a throwaway temp repo in a unit test, never the game
    monkeypatch.setattr(pc_run, "INSTALL_ROOT", tmp_path / "installs")
    monkeypatch.setattr(pc_run, "PROOFS", tmp_path / "proofs")
    assert pc_run.run_rows(["lint"], repo, dry_run=True) == 0
    out = capsys.readouterr().out
    assert f"install={tmp_path / 'installs' / 'wt-pool-03'}" in out and "detached-" not in out


def test_ab_cleanup_removes_the_before_install_and_nothing_else(tmp_path, monkeypatch):
    monkeypatch.setattr(pc_run, "INSTALL_ROOT", tmp_path / "installs")
    ainst = tmp_path / "installs" / "x-abbefore"
    ainst.mkdir(parents=True)
    (ainst / "mc2.exe").write_text("x")
    other = tmp_path / "installs" / "keep"
    other.mkdir()
    pc_run._ab_cleanup(io.BytesIO(), ainst)
    assert not ainst.exists() and other.exists()
    pc_run._ab_cleanup(io.BytesIO(), other)             # not an -abbefore install: kept
    assert other.exists()


def test_merge_build_width_and_cpu_row_overlap(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_IN_GATE", raising=False)
    monkeypatch.delenv("MC2_BOX_MERGE", raising=False)
    assert pc_run.merge_jobs() is None
    monkeypatch.setenv("MC2_IN_GATE", "1")
    assert pc_run.merge_jobs() >= 4
    c = ctx(tmp_path)
    side, main = pc_run.overlap_split([pc_run.plan(r, c) for r in ("build", "lint", "unit", "smoke-lite", "determinism:mc2_10")])
    assert [s.row for s in side] == ["lint", "unit"]
    assert [s.row for s in main] == ["build", "smoke-lite", "determinism:mc2_10"]


def test_merge_deploy_is_saved_as_the_gates_deployed_seed(tmp_path, monkeypatch):
    import gate_reuse
    saved = []
    monkeypatch.setattr(gate_reuse, "save_deployed", lambda *a: saved.append(a))
    monkeypatch.setattr(pc_run, "run_cmd", lambda *a, **k: 0)
    c = ctx(tmp_path)
    monkeypatch.delenv("MC2_IN_GATE", raising=False)
    monkeypatch.delenv("MC2_BOX_MERGE", raising=False)
    assert pc_run.ensure_built(c, False, False) == 0 and saved == []   # a lane build never snapshots
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    assert pc_run.ensure_built(c, False, False) == 0
    assert saved == [(c.install, c.repo, c.sha)]


def test_merge_sim_rows_share_one_install_clone(tmp_path, monkeypatch):
    """SSD-WEAR-1215: one ~8.8 GB clone for all sim rows (one per row wrote 532 GB on 12-15)."""
    c = ctx(tmp_path)
    steps = [pc_run.plan(r, c) for r in ("build", "lint", "smoke-lite", "determinism:mc2_10", "determinism:mc2_01", "saveload:mc2_16")]
    sim, rest = pc_run.sim_row_split(steps)
    assert [s.row for s in sim] == ["determinism:mc2_10", "determinism:mc2_01", "saveload:mc2_16"]
    assert [s.row for s in rest] == ["build", "lint", "smoke-lite"]
    ran = []
    monkeypatch.setattr(pc_run, "run_cmd", lambda cmd, *a, **k: ran.append(cmd) or 0)
    made = pc_run.clone_install_for(sim, c, None)
    assert made == tmp_path / "inst-sim" and len(ran) == 1 and "--snapshot" in ran[0]   # one clone, not one per row
    for s in sim:
        argv = s.cmds[0]["argv"]
        assert str(made) in argv and str(c.install) not in argv
    one = pc_run.plan("determinism:mc2_24", c)
    monkeypatch.setattr(pc_run, "run_cmd", lambda *a, **k: 1)
    assert pc_run.clone_install_for(one, c, None) is None and str(c.install) in one.cmds[0]["argv"]   # failed clone: stays on the install
    assert str(c.install) in sim[0].key_cmds[0]["argv"]                          # the receipt key still sees the source install
    assert not pc_run._SIM_OWNERS                                                 # the failed clone dropped its owner lock


def test_merge_sim_rows_run_serially_on_the_shared_clone_and_it_is_removed(tmp_path, monkeypatch):
    repo, calls = _reuse_repo(tmp_path, monkeypatch)
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    install = tmp_path / "installs" / "merge-x"
    clones = _sim_merge_env(monkeypatch)
    pc_run.run_rows(["smoke-lite", "determinism:mc2_10", "saveload:mc2_16"], repo, install=install, fresh=True)
    assert clones == [["determinism:mc2_10", "saveload:mc2_16"]]            # ONE clone for both sim rows
    assert any("sim_determinism.py" in c and "merge-x-sim" in c for c in calls) and any("saveload_roundtrip.py" in c for c in calls)
    assert not (tmp_path / "installs" / "merge-x-sim").exists()             # our scratch clone is removed


def _sim_merge_env(monkeypatch):
    """The real clone_install_for (owner lock + argv rewrite) with make-isolated-deploy faked by _reuse_repo's run_cmd; records each clone."""
    clones = []
    real = pc_run.clone_install_for

    def fake_clone(steps, cx, log):
        d = real(steps, cx, log)
        if d is not None:
            d.mkdir(parents=True, exist_ok=True)
            clones.append([s.row for s in steps])
        return d
    monkeypatch.setattr(pc_run, "clone_install_for", fake_clone)
    monkeypatch.setattr(pc_run, "ensure_built", lambda *a, **k: 0)
    monkeypatch.setattr(pc_run, "whose_mc2", lambda: None)
    monkeypatch.setattr(pc_run.deploy_coherence_gate, "enforce", lambda *a: None)
    monkeypatch.setattr(pc_run.seed_restamp, "restamp", lambda **k: None)
    monkeypatch.setattr(pc_run, "exe_sha", lambda *a: "x")
    return clones


def test_sim_receipts_key_on_the_source_install_and_reused_rows_make_no_clone(tmp_path, monkeypatch, capsys):
    """Astra SSD-WEAR-1215 #3: the clone rewrites argv to <install>-sim; the receipt key must not see that, so a same-tree rerun reuses the
    sim rows, and with every sim row reused no clone (~8.8 GB) is made at all."""
    repo, calls = _reuse_repo(tmp_path, monkeypatch)
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    install = tmp_path / "installs" / "merge-x"
    clones = _sim_merge_env(monkeypatch)
    rows = ["smoke-lite", "determinism:mc2_10", "saveload:mc2_16"]
    assert pc_run.run_rows(rows, repo, install=install) == 0
    assert len(clones) == 1
    capsys.readouterr()
    assert pc_run.run_rows(rows, repo, install=install) == 0
    out = capsys.readouterr().out
    assert "row=determinism:mc2_10 reused PASS" in out and "row=saveload:mc2_16 reused PASS" in out
    assert len(clones) == 1                                                  # lazy: no second clone for reused rows


def test_sim_clone_is_deleted_only_after_the_sim_worker_joins_even_on_an_exception(tmp_path, monkeypatch):
    """Astra SSD-WEAR-1215 #2: a main-thread exception must not delete the clone under a running sim row."""
    import threading
    repo, calls = _reuse_repo(tmp_path, monkeypatch)
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    install = tmp_path / "installs" / "merge-x"
    _sim_merge_env(monkeypatch)
    order = []
    started = threading.Event()
    gate = threading.Event()
    base = pc_run.run_cmd

    def slow_run_cmd(spec, cx, log, timeout):
        text = " ".join(map(str, spec["argv"])) if isinstance(spec, dict) and "argv" in spec else str(spec)
        if "sim_determinism.py" in text or "saveload_roundtrip.py" in text:
            started.set()
            gate.wait(10)          # held open until well after the main thread has died
            order.append("sim-row-done")
        return base(spec, cx, log, timeout)
    monkeypatch.setattr(pc_run, "run_cmd", slow_run_cmd)

    def boom():
        started.wait(10)
        threading.Timer(0.3, gate.set).start()
        raise RuntimeError("main thread died")
    monkeypatch.setattr(pc_run, "whose_mc2", boom)
    real_release = pc_run.release_sim_clone
    monkeypatch.setattr(pc_run, "release_sim_clone", lambda d: (order.append("release"), real_release(d)))
    with pytest.raises(RuntimeError):
        pc_run.run_rows(["smoke-lite", "determinism:mc2_10", "saveload:mc2_16"], repo, install=install, fresh=True)
    assert order == ["sim-row-done", "sim-row-done", "release"]
    assert not (tmp_path / "installs" / "merge-x-sim").exists()


def test_sim_clone_owner_lock_is_exclusive_and_a_held_clone_is_never_deleted(tmp_path):
    dest = tmp_path / "inst-sim"
    dest.mkdir()
    fh = pc_run.sim_clone_owner(dest)
    assert fh is not None
    assert pc_run.sim_clone_owner(dest) is None                              # a second run cannot take (or delete) the live clone
    pc_run.release_sim_clone(dest)                                           # not registered as ours: nothing deleted
    assert dest.exists()
    pc_run._SIM_OWNERS[str(dest)] = fh
    pc_run.release_sim_clone(dest)
    assert not dest.exists()
    again = pc_run.sim_clone_owner(dest)
    assert again is not None
    again.close()


def test_ensure_built_compile_failure_is_a_red_tree_and_deploy_failure_is_infra(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_BOX_MERGE", raising=False)
    c = ctx(tmp_path)
    monkeypatch.setattr(pc_run, "run_cmd", lambda cmd, *a, **k: 1 if "ninja_build.py" in cmd["argv"][1] else 0)
    assert pc_run.ensure_built(c, False, False) == 1                     # the tree does not compile: main_red_alarm records FAIL
    monkeypatch.setattr(pc_run, "run_cmd", lambda cmd, *a, **k: 1 if "deploy_payload.py" in cmd["argv"][1] else 0)
    assert pc_run.ensure_built(c, False, False) == pc_run.RC_INFRA == 3  # the deploy broke: infra, no verdict about the tree


def test_only_allowlisted_independent_rows_overlap_the_game_rows(tmp_path):
    c = ctx(tmp_path)
    rows = ("cpu:echo setup", "lint", "sh:make fixture", "pytest:scripts/tests/test_x.py", "contracts", "unit:test_paths_mod", "smoke-lite", "unit-san")
    side, main = pc_run.overlap_split([pc_run.plan(r, c) for r in rows])
    assert [s.row for s in side] == ["lint", "unit:test_paths_mod"]
    assert [s.row for s in main] == ["cpu:echo setup", "sh:make fixture", "pytest:scripts/tests/test_x.py", "contracts", "smoke-lite", "unit-san"]


def _reuse_repo(tmp_path, monkeypatch):
    import subprocess
    repo = tmp_path / "wt-reuse"
    repo.mkdir()
    for cmd in (["init", "-q"], ["-c", "user.name=t", "-c", "user.email=t@x", "commit", "-q", "--allow-empty", "-m", "a"]):
        console_child.run_console(subprocess.run, ["git", "-C", str(repo), *cmd], check=True, capture_output=True)  # background-launch: allow git init of a throwaway temp repo in a unit test, never the game
    monkeypatch.setattr(pc_run, "INSTALL_ROOT", tmp_path / "installs")
    monkeypatch.setattr(pc_run, "PROOFS", tmp_path / "proofs")
    calls = []

    def fake_run_cmd(spec, ctx, log, timeout):
        text = " ".join(map(str, spec["argv"])) if isinstance(spec, dict) and "argv" in spec else str(spec)
        calls.append(text)
        return 1 if "exit 1" in text else 0
    monkeypatch.setattr(pc_run, "run_cmd", fake_run_cmd)
    # these fixtures build no real exe: treat the install exe as HEAD's (test_a_game_receipt_is_not_reused_over_an_exe_stamped_with_another_commit
    # models the stamp itself)
    monkeypatch.setattr(pc_run, "exe_at_head", lambda exe, head: True)
    return repo, calls


def test_a_toy_that_lost_the_card_is_no_pass_and_leaves_no_receipt(tmp_path, monkeypatch, capsys):
    repo, calls = _reuse_repo(tmp_path, monkeypatch)
    lost = ["pid 4 (tier1) took it"]
    monkeypatch.setattr(pc_run, "ensure_built", lambda *a, **k: 0)
    monkeypatch.setattr(pc_run.OwnerGameWait, "clear", lambda self, row: "")
    monkeypatch.setattr(pc_run.host_lease, "acquire", lambda *a, **k: None)
    monkeypatch.setattr(pc_run.host_lease, "release", lambda: None)
    monkeypatch.setattr(pc_run.host_lease, "lost_lease", lambda: lost[0])
    assert pc_run.run_rows(["toy:day"], repo, install=tmp_path / "installs" / "x") != 0
    assert "row=toy:day rc=8" in capsys.readouterr().out
    log, = (tmp_path / "proofs").rglob("toy*.log")
    assert "[runner] VOID: toy:day lost the host game lease (pid 4 (tier1) took it)" in log.read_text(encoding="utf-8")
    lost[0], n = "", len(calls)
    assert pc_run.run_rows(["toy:day"], repo, install=tmp_path / "installs" / "x") == 0 and len(calls) > n      # it ran again: no receipt was kept


def test_same_tree_reuses_pass_rows_and_reruns_only_the_failed_row(tmp_path, monkeypatch, capsys):
    repo, calls = _reuse_repo(tmp_path, monkeypatch)
    rows = ["sh:echo ok", "sh:exit 1"]
    assert pc_run.run_rows(rows, repo) == 1
    first = len(calls)
    capsys.readouterr()
    assert pc_run.run_rows(rows, repo) == 1
    out = capsys.readouterr().out
    assert "row=sh:echo ok reused PASS receipt" in out
    assert "row=sh:exit 1 reused" not in out
    assert len(calls) == first + 1 and "exit 1" in calls[-1]   # only the failed row ran again


def test_fresh_reruns_every_row(tmp_path, monkeypatch, capsys):
    repo, calls = _reuse_repo(tmp_path, monkeypatch)
    assert pc_run.run_rows(["sh:echo ok"], repo) == 0
    assert pc_run.run_rows(["sh:echo ok"], repo, fresh=True) == 0
    assert len(calls) == 2
    assert "reused" not in capsys.readouterr().out


def test_merge_run_requires_explicit_repo_and_expected_head(tmp_path, monkeypatch):
    """merge-1216-012159: pc_run defaulted to the tool checkout and burned 29 min on the wrong HEAD."""
    assert pc_run.check_merge_binding(["lint"], str(tmp_path), None, merge=False) is None          # lane runs unchanged
    assert "--repo" in pc_run.check_merge_binding(["lint"], str(tmp_path), "abc", merge=True)
    assert "--expect-head" in pc_run.check_merge_binding(["--repo", str(tmp_path), "lint"], str(tmp_path), None, merge=True)
    monkeypatch.setattr(pc_run, "git", lambda repo, *a: "0123456789abcdef")
    assert pc_run.check_merge_binding(["--repo", "x", "lint"], "x", "0123456", merge=True) is None
    assert "expected deadbeef" in pc_run.check_merge_binding(["--repo", "x", "lint"], "x", "deadbeef", merge=True)
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    assert pc_run.main(["--dry-run", "lint"]) == 2                                                  # main refuses before building


# ---- touched-area contracts scope (review merge-and-lane-speed-1216 S11)

def _scope(paths, shared=lambda rel: False, merge_base="a" * 40, fail=False):
    def gitf(*a):
        if fail:
            raise subprocess.CalledProcessError(1, "git")
        if a[0] == "merge-base":
            return merge_base
        if a[0] == "diff":
            return "\0".join(paths)
        return ""
    return pc_run.contracts_scope(Path("."), gitf=gitf, shared=shared)


def test_contracts_scope_runs_only_the_touched_rows_for_a_leaf_change():
    base, why = _scope(["GameOS/gameos/gos_mech_batcher.cpp", "tests/unit/test_mech_flush_buckets.cpp", "GameOS/gameos/mech_flush_buckets.h"])
    assert base == "a" * 40 and "3 file(s)" in why


def test_contracts_scope_safety_floor_is_the_full_board():
    for p in ("scripts/check-contracts.sh", "scripts/contracts-cache-inputs.txt", "scripts/run_tools_tests.py", "CMakeLists.txt", "cmake/x.cmake",
              "conftest.py", "tests/unit/CMakeLists.txt"):
        assert _scope([p, "code/a.cpp"])[0] is None, p
    # gate/merge tooling is scoped (12-17): rows that import it run by their own code triggers, tests by their imports
    for p in ("tools/pc_run.py", "tools/ops/dispatch.py", "scripts/merge_gate.py", "tools/lane_slot.py", "scripts/deploy_payload.py"):
        assert _scope([p, "code/a.cpp"])[0] == "a" * 40, p
    assert _scope(["mclib/camera.h"], shared=lambda rel: True)[0] is None            # shared header
    assert _scope(["mclib/camera.cpp"], shared=lambda rel: True)[0] == "a" * 40      # only HEADERS are checked for sharing
    assert _scope([f"code/f{i}.cpp" for i in range(pc_run.MAX_SCOPED_FILES + 1)])[0] is None   # refactor-sized diff
    assert _scope(["code/a.cpp"], fail=True)[0] is None                              # mapping unknown (no origin/main): full


def test_contracts_row_carries_the_scoped_base_and_the_full_board_has_no_base(monkeypatch, tmp_path):
    ctx = pc_run.Ctx(tmp_path, tmp_path / "i", tmp_path / "o", 4)
    monkeypatch.setattr(pc_run, "contracts_scope", lambda repo: ("b" * 40, "scoped"))
    monkeypatch.delenv("MC2_CONTRACTS_FULL", raising=False)
    step = pc_run.plan("contracts", ctx)
    assert step.cmds[0]["env"]["MC2_GATE_BASE"] == "b" * 40 and "scoped" in step.note
    monkeypatch.setenv("MC2_CONTRACTS_FULL", "1")
    assert "MC2_GATE_BASE" not in pc_run.plan("contracts", ctx).cmds[0]["env"]
    monkeypatch.delenv("MC2_CONTRACTS_FULL")
    monkeypatch.setattr(pc_run, "contracts_scope", lambda repo: (None, "full"))
    assert "MC2_GATE_BASE" not in pc_run.plan("contracts", ctx).cmds[0]["env"]


def test_the_contracts_row_of_a_lane_behind_main_does_not_fail_on_the_retired_box(tmp_path):
    """994699e3 (12-22 11:20): test_box_queue red in slot04 because the checkout was 26 commits behind main."""
    assert pc_run.plan("contracts", ctx(tmp_path)).cmds[0]["env"]["MC2_BOX_ALLOW_STALE"] == "1"


def test_main_run_proof_accepts_only_a_clean_detached_run_of_that_sha(tmp_path):
    import json
    def run(**meta):
        d = tmp_path / str(len(list(tmp_path.iterdir())))
        d.mkdir()
        if meta:
            (d / "run.json").write_text(json.dumps(meta))
        return d
    sha = "adc65b303f" + "0" * 30
    assert pc_run.main_run_proof(run(repo="G:/wt", branch="HEAD", sha=sha, dirty=False), "adc65b30")[0]
    ok, why = pc_run.main_run_proof(run(repo="A:/Games/mc2-slot05", branch="claude/skin-rig-lane", sha=sha, dirty=False), "adc65b30")
    assert not ok and "lane tree" in why                                   # the 12-16 mistake: a lane slot run cited as main
    assert not pc_run.main_run_proof(run(repo="x", branch="HEAD", sha=sha, dirty=True), "adc65b30")[0]
    assert not pc_run.main_run_proof(run(repo="x", branch="HEAD", sha="bbbbbbbb" + "0" * 32, dirty=False), "adc65b30")[0]
    assert not pc_run.main_run_proof(run(), "adc65b30")[0]                 # old run without provenance


def test_the_build_rows_log_keeps_the_ninja_and_deploy_output(tmp_path, monkeypatch, capsys):
    """merge-1217-011201: ensure_built appends ninja + deploy_payload output to <reports>/build.log, then the build row's own step log opened
    the same path with "wb" and truncated it to 0 bytes, so a red build row's `log=` named an empty file (no compile error to attribute)."""
    import re
    repo, _ = _reuse_repo(tmp_path, monkeypatch)
    monkeypatch.setattr(pc_run, "whose_mc2", lambda: None)
    monkeypatch.setattr(pc_run.deploy_coherence_gate, "enforce", lambda *a: None)
    monkeypatch.setattr(pc_run.seed_restamp, "restamp", lambda **k: None)
    monkeypatch.setattr(pc_run, "exe_sha", lambda *a: "x")

    def fake_built(cx, need_toy, dry):
        cx.out.mkdir(parents=True, exist_ok=True)
        with open(cx.out / "build.log", "ab") as f:
            f.write(b"code/foo.cpp(3): error C2065: 'x': undeclared identifier\n")
        return 0
    monkeypatch.setattr(pc_run, "ensure_built", fake_built)
    pc_run.run_rows(["build"], repo, install=tmp_path / "installs" / "merge-x", fresh=True)
    log = re.search(r"\[pc_run\] row=build rc=\S+ secs=\S+ log=(.+)", capsys.readouterr().out)[1].strip()
    assert "error C2065" in Path(log).read_text(encoding="utf-8")


def test_installs_follow_the_lean_seed_onto_its_volume(tmp_path):
    """12-17 02:02: _lean-seed moved to A:/mc2-seed (F: under its floor) behind a link at D:/mc2-installs/_lean-seed; make-isolated-deploy
    refuses a cross-volume hardlink projection, so every new pc_run install on F: failed DEPLOY (main verify NO_VERDICT, merges blocked)."""
    same = tmp_path / "installs"
    (same / "_lean-seed").mkdir(parents=True)
    assert pc_run.lane_install_root(same) == same
    assert pc_run.lane_install_root(Path("D:/mc2-installs"), real_seed=Path("A:/mc2-seed/_lean-seed")) == Path("A:/mc2-seed")
    assert pc_run.lane_install_root(Path("D:/mc2-installs"), real_seed=Path("D:/mc2-installs/_lean-seed")) == Path("D:/mc2-installs")


def _commit_file(repo, rel, text):
    import subprocess
    p = repo / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(text, encoding="utf-8")
    for cmd in (["add", rel], ["-c", "user.name=t", "-c", "user.email=t@x", "commit", "-q", "-m", rel]):
        console_child.run_console(subprocess.run, ["git", "-C", str(repo), *cmd], check=True, capture_output=True)  # background-launch: allow git in a throwaway temp repo


def test_game_rows_keep_their_receipts_across_a_tooling_only_base_move(tmp_path, monkeypatch, capsys):
    """Owner 12-17 14:38 "it should only have to redo the one check?": merge-1217-143145 reran build, sim, unit and the gate after main moved
    by two tools/ops + scripts/tests pushes. A row on the built game is keyed on the game inputs (runtime_tree_key) and the exe sha, so a
    tooling/docs-only move reuses it, while a whole-tree row (contracts, lint) and any engine change rerun."""
    repo, calls = _reuse_repo(tmp_path, monkeypatch)
    _commit_file(repo, "code/a.cpp", "int a;\n")
    real_plan = pc_run.plan

    def plan(row, ctx):   # a game-shaped row (needs the built exe) that runs a plain command here
        s = real_plan(row, ctx)
        return pc_run.Step(s.row, s.name, s.kind, s.cmds, s.timeout, needs_build=True) if row == "sh:echo game" else s
    monkeypatch.setattr(pc_run, "plan", plan)
    rows = ["sh:echo game", "sh:echo whole-tree"]
    assert pc_run.run_rows(rows, repo) == 0
    k1, t1 = pc_run.runtime_tree_key(repo), pc_run.tree_key(repo)
    _commit_file(repo, "tools/ops/merge_run.py", "X = 1\n")
    _commit_file(repo, "scripts/tests/test_y.py", "def test_y():\n    pass\n")
    _commit_file(repo, "docs/n.md", "note\n")
    assert pc_run.runtime_tree_key(repo) == k1 and pc_run.tree_key(repo) != t1     # game inputs unchanged; the tree moved
    capsys.readouterr()
    n = len(calls)
    assert pc_run.run_rows(rows, repo) == 0
    out = capsys.readouterr().out
    assert "row=sh:echo game reused PASS receipt" in out and "row=sh:echo whole-tree reused" not in out
    assert sum("echo game" in c for c in calls[n:]) == 0 and sum("echo whole-tree" in c for c in calls[n:]) == 1
    _commit_file(repo, "code/a.cpp", "int a2;\n")                                  # an engine change: the game row runs again
    assert pc_run.runtime_tree_key(repo) != k1
    _commit_file(repo, "scripts/smoke_lib/x.py", "Y = 1\n")                       # game-proof tooling counts as a game input
    k2 = pc_run.runtime_tree_key(repo)
    _commit_file(repo, "scripts/smoke_lib/x.py", "Y = 2\n")
    assert pc_run.runtime_tree_key(repo) != k2
    n = len(calls)
    assert pc_run.run_rows(rows, repo) == 0
    assert sum("echo game" in c for c in calls[n:]) == 1


def test_a_game_receipt_is_not_reused_over_an_exe_stamped_with_another_commit(tmp_path, monkeypatch, capsys):
    """merge-1217-153443: the stack was re-made on b8eea133a7 (a tooling-only main move), so runtime_tree_key and the install exe were unchanged
    and pc_run reused the build + game receipts of the previous window's head 4c7597cb. Nothing relinked: merge_gate's preflight failed
    (mc2.exe embedded 4c7597cbe59c vs HEAD c7eda5ba83) and every determinism/saveload row HARD FAILed DEPLOY_FINGERPRINT. A game row (the build
    row included) is reused only while the install exe embeds HEAD; otherwise the build relinks + deploys first and the rows run on that exe."""
    repo, calls = _reuse_repo(tmp_path, monkeypatch)
    _commit_file(repo, "code/a.cpp", "int a;\n")
    install = tmp_path / "inst"
    install.mkdir()
    exe = install / "mc2.exe"
    head = lambda: pc_run.git(repo, "rev-parse", "HEAD")  # noqa: E731
    base = pc_run.run_cmd

    def run_cmd(spec, ctx, log, timeout):   # ninja_build "relinks": the exe now embeds HEAD (and its bytes change, like a real relink)
        rc = base(spec, ctx, log, timeout)
        if isinstance(spec, dict) and any("ninja_build.py" in str(a) for a in spec.get("argv", [])):
            exe.write_text(head(), encoding="utf-8")
        return rc
    monkeypatch.setattr(pc_run, "run_cmd", run_cmd)
    monkeypatch.setattr(pc_run, "exe_at_head", lambda path, sha: Path(path).is_file() and Path(path).read_text(encoding="utf-8") == sha)
    monkeypatch.setattr(pc_run, "bootstrap_cmds", lambda inst: ([], []))
    real_plan = pc_run.plan

    def plan(row, ctx):
        s = real_plan(row, ctx)
        return pc_run.Step(s.row, s.name, s.kind, s.cmds, s.timeout, needs_build=True) if row == "sh:echo game" else s
    monkeypatch.setattr(pc_run, "plan", plan)
    rows = ["sh:echo game"]
    assert pc_run.run_rows(rows, repo, install=install) == 0
    assert exe.read_text(encoding="utf-8") == head()
    k1 = pc_run.runtime_tree_key(repo)
    assert pc_run.run_rows(rows, repo, install=install) == 0                    # same HEAD, exe embeds it: reused, no build
    _commit_file(repo, "tools/ops/merge_run.py", "X = 1\n")                     # tooling-only move: same game inputs, exe stamped with the old HEAD
    assert pc_run.runtime_tree_key(repo) == k1 and exe.read_text(encoding="utf-8") != head()
    capsys.readouterr()
    n = len(calls)
    assert pc_run.run_rows(rows, repo, install=install) == 0
    out = capsys.readouterr().out
    assert "row=sh:echo game PASS receipt not reused: install exe does not embed HEAD" in out
    assert sum("ninja_build.py" in c for c in calls[n:]) == 1 and sum("echo game" in c for c in calls[n:]) == 1   # relinked, then the row ran
    assert exe.read_text(encoding="utf-8") == head()


def test_toybeam_renders_fire_and_no_fire_pairs_then_measures_them(tmp_path):
    s = pc_run.plan("toybeam:laser,pulse:day,night:1920x1080,4096x2160:game;close", ctx(tmp_path))
    assert s.kind == "game" and s.needs_toy and len(s.cmds) == 4
    sheet, measure = s.cmds[0]["argv"], s.cmds[1]["argv"]
    assert sheet[sheet.index("--fx") + 1] == "laser" and sheet[sheet.index("--cameras") + 1] == "game;close"
    assert sheet[sheet.index("--res") + 1] == "1920x1080,4096x2160" and sheet[-3:] == ["--ab", "fire=", "bg=--fx none"]
    assert measure[1:3] == ["tools/toy_scene/beam_readability.py", "batch"] and measure[3] == sheet[sheet.index("--out") + 1]
    c = pc_run.plan("toybeam:all", ctx(tmp_path)).cmds
    d = c[0]["argv"]
    assert [x["argv"][x["argv"].index("--fx") + 1] for x in c[::2]] == ["laser", "mlaser", "pulse", "mpulse"] and d[d.index("--presets") + 1] == "day"


def test_provenance_dirty_counts_untracked_files(tmp_path):
    """An untracked failing test in a detached main checkout must not be recorded as clean (#139)."""
    repo = tmp_path / "r"
    repo.mkdir()
    for args in (["init", "-q"], ["-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "--allow-empty", "-m", "x"]):
        console_child.run_console(subprocess.run, ["git", "-C", str(repo), *args], check=True, capture_output=True)
    assert not pc_run.tree_dirty(repo)
    (repo / "test_untracked.py").write_text("def test_x():\n    assert False\n")
    assert pc_run.tree_dirty(repo)


def test_prep_valsum_fails_when_a_capture_exits_nonzero(tmp_path, monkeypatch):
    """A capture that logged layer_enabled and then crashed or timed out must not pass (#140)."""
    out = tmp_path / "out"
    c = pc_run.Ctx(tmp_path / "repo", tmp_path / "inst", out, 4)
    rc = {"v": 1}
    def fake_run_cmd(spec, ctx, log, timeout, row=""):
        d = Path(spec["argv"][spec["argv"].index("--out") + 1])
        d.mkdir(parents=True, exist_ok=True)
        (d / "log.txt").write_text("VK_VALIDATION v1 id=layer_enabled\n")
        return rc["v"]
    monkeypatch.setattr(pc_run, "run_cmd", fake_run_cmd)
    class Log:
        def write(self, b):
            pass
    assert pc_run.prep_valsum(c, Log()) == 1
    rc["v"] = 0
    assert pc_run.prep_valsum(c, Log()) == 0


# ---- a lane's checks side by side, and its games as one group (12-22)

def test_a_lanes_unit_row_runs_beside_its_contracts_row(tmp_path, monkeypatch):
    """12-22 10:32: lint 21, contracts 27, unit 20 min one after the other, 12 of unit's 20 in the line for compile places."""
    import threading
    repo, _ = _reuse_repo(tmp_path, monkeypatch)
    monkeypatch.setattr(pc_run, "contracts_scope", lambda repo: (None, "full"))
    unit_runs = threading.Event()

    def fake(spec, ctx, log, timeout):
        text = str(spec)
        if "build_contract_harnesses" in text:
            unit_runs.set()
        return 0 if "check-contracts" not in text or unit_runs.wait(20) else 1   # contracts ends green only while unit is under way
    monkeypatch.setattr(pc_run, "run_cmd", fake)
    assert pc_run.run_rows(["lint", "contracts", "unit"], repo) == 0
    rows, = (tmp_path / "proofs").rglob("rows.tsv")
    assert rows.read_text() == "lint\t0\ncontracts\t0\nunit\t0\n"          # the rows keep their order in the hand-in


@pytest.fixture
def games(tmp_path, monkeypatch):
    """run_rows() with a card that only writes down what happens to it: events = hold / release / check / <harness>[@tag]."""
    import types
    repo, _ = _reuse_repo(tmp_path, monkeypatch)
    monkeypatch.setattr(pc_run, "unknown_name", lambda row, ctx, real=pc_run.unknown_name: real(row, pc_run.Ctx(pc_run.ROOT, ctx.install, ctx.out, 4)))   # the real lists
    for k in ("MC2_IN_GATE", "MC2_BOX_MERGE"):
        monkeypatch.delenv(k, raising=False)
    g = types.SimpleNamespace(events=[], last=[], held=None, age=0.0, owner=[], check_rc=0, busy=False, options="a", enforced=0,
                              run=lambda *rows, **kw: pc_run.run_rows(list(rows), repo, install=tmp_path / "installs" / "x", **kw))

    def hold(tag, **kw):
        if g.busy:
            raise pc_run.host_lease.HostLeaseBusy("held by pid 7")
        g.events.append("hold")
        g.held = tag

    def release(tag):
        g.events.append("release")
        g.held = None

    def fake(spec, ctx, log, timeout):
        if "--check-only" in spec["argv"]:
            g.events.append("check")
            return g.check_rc
        env = spec.get("env") or {}
        assert env.get(pc_run.host_lease.BATCH_ENV) == g.held              # a game knows the hold it runs under, and no other
        g.last.append(env.get(pc_run.host_lease.LAST_GAME_ENV) == g.held if g.held else None)
        g.events.append(Path(spec["argv"][1]).stem + ("@card" if g.held else ""))
        return 0

    def enforce(*a):
        g.enforced += 1
    monkeypatch.setattr(pc_run, "run_cmd", fake)
    monkeypatch.setattr(pc_run, "ensure_built", lambda *a, **k: 0)
    monkeypatch.setattr(pc_run, "owner_game_reason", lambda: g.owner.pop(0) if g.owner else "")
    monkeypatch.setattr(pc_run, "OWNER_POLL_S", 0.01)
    monkeypatch.setattr(pc_run.deploy_coherence_gate, "enforce", enforce)
    monkeypatch.setattr(pc_run.host_lease, "hold", hold)
    monkeypatch.setattr(pc_run.host_lease, "release_batch", release)
    monkeypatch.setattr(pc_run.host_lease, "_records", lambda: [("p", {"batch": g.held, "since": __import__("time").time() - g.age})] if g.held else [])
    monkeypatch.setattr(pc_run.install_seal, "take", lambda *a: {"marker": None, "hashes": {"options.cfg": g.options}, "files": {}})
    return g


def test_games_that_follow_each_other_ask_for_the_card_once_and_after_the_install_checks(games):
    assert games.run("smoke-lite", "screen:mainmenu", "mission-load:mc2_01", "determinism:mc2_10") == 0
    assert games.events == ["check", "hold", "run_smoke@card", "screen_shot@card", "run_smoke@card", "release", "sim_determinism"]
    assert games.enforced == 1                                              # the same install is not read again while the card stands still
    assert games.last == [False, False, True, None]                         # only the last game's tool gives the card back when the game has ended


def test_a_card_that_the_last_games_tool_gave_back_is_no_surprise(games, monkeypatch, capsys):
    real = pc_run.run_cmd

    def gives_back(spec, *a):
        rc = real(spec, *a)
        if (spec.get("env") or {}).get(pc_run.host_lease.LAST_GAME_ENV):
            games.held = None
        return rc
    monkeypatch.setattr(pc_run, "run_cmd", gives_back)
    assert games.run("smoke-lite", "screen:options") == 0
    assert games.events == ["check", "hold", "run_smoke@card", "screen_shot@card", "release"]
    assert "already given back" in capsys.readouterr().out


def test_one_game_alone_and_a_merges_games_take_no_group(games, monkeypatch):
    assert games.run("smoke-lite", "determinism:mc2_10") == 0
    assert games.events == ["run_smoke", "sim_determinism"]
    games.events.clear()
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    assert games.run("smoke-lite", "screen:mainmenu", fresh=True) == 0
    assert games.events == ["run_smoke", "screen_shot"]


def test_a_group_goes_back_into_the_line_after_two_minutes(games):
    games.age = pc_run.GROUP_START_S + 1
    assert games.run("smoke-lite", "screen:options", "screen:load") == 0
    assert games.events == ["check", "hold", "run_smoke@card", "release", "check", "hold", "screen_shot@card", "release", "screen_shot"]


def test_the_owners_game_gets_the_card_at_once(games):
    games.owner = ["", "owner game running", ""]
    assert games.run("smoke-lite", "screen:options", "screen:load") == 0
    assert games.events[:4] == ["check", "hold", "run_smoke@card", "release"] and games.events.count("hold") == 2 and games.held is None


def test_a_hold_that_ended_by_itself_is_asked_for_again(games, monkeypatch):
    real = pc_run.run_cmd

    def loses_it(spec, *a):
        rc = real(spec, *a)
        if spec["argv"][-1] != "--check-only" and len(games.events) == 3:
            games.held = None                                               # idle limit, or killed
        return rc
    monkeypatch.setattr(pc_run, "run_cmd", loses_it)
    assert games.run("smoke-lite", "screen:options", "screen:load") == 0
    assert games.events == ["check", "hold", "run_smoke@card", "check", "hold", "screen_shot@card", "screen_shot@card", "release"]


def test_a_refused_install_never_gets_the_card_and_each_row_says_so_itself(games):
    games.check_rc = 2
    assert games.run("smoke-lite", "screen:options") == 0
    assert games.events == ["check", "run_smoke", "screen_shot"]


def test_a_card_that_was_not_to_be_had_is_a_lock_timeout_and_no_game_runs(games):
    games.busy = True
    assert games.run("smoke-lite", "screen:options", lock_wait=1) == pc_run.RC_LOCK_TIMEOUT
    assert "run_smoke" not in games.events                                  # the last row asks for itself, as a single game does


def test_a_list_that_must_fail_is_refused_before_the_build(games, tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(pc_run, "ensure_built", lambda *a, **k: pytest.fail("built"))
    mark = tmp_path / "mark.json"
    mark.write_text("{}")
    assert games.run("smoke-lite", "nonsense", "capture:mc2_01:gone", f"capture:mc2_01:{mark}:MC2_NO_SUCH_SETTING=0",
                     "perf:battle-day+one:MC2_X=0", "perf:battle-day+a:MC2_X=0+b:MC2_NO_SUCH_ARM=1") == pc_run.RC_UNSUPPORTED
    out = capsys.readouterr().out
    assert "row nonsense" in out and "no bookmark file" in out and "gone.json" in out and "reads the setting MC2_NO_SUCH_SETTING" in out
    assert "exactly two arms" in out and "reads the setting MC2_NO_SUCH_ARM" in out
    assert games.events == []


def test_a_green_game_is_reused_only_on_the_same_install_and_a_timing_never(games, capsys):
    rows = ("smoke-lite", "perf:battle-day")
    assert games.run(*rows) == 0 and games.run(*rows) == 0
    assert games.events == ["run_smoke", "profile_4k", "profile_4k"]
    assert "row=smoke-lite reused PASS receipt" in capsys.readouterr().out
    games.options = "b"                                                     # same commit, same exe, other settings
    assert games.run("smoke-lite") == 0 and games.events[-1] == "run_smoke"
    argv = pc_run.plan("perf:battle-day+off:MC2_X=0+on:MC2_X=1", pc_run.Ctx(Path("r"), Path("i"), Path("o"), 4)).cmds[0]["argv"]
    assert argv[argv.index("--scenes") + 1] == "battle-day" and argv[argv.index("--arm") + 1] == "off:MC2_X=0"


def test_a_job_runs_the_same_rows_detached_and_prints_the_verdict(tmp_path, monkeypatch, capsys):
    import detached_job
    log = tmp_path / "j.log"
    log.write_text("[pc_run] repo=old\n[pc_run] verdict=FAIL rows=9\n[pc_run] repo=r sha=1\nnoise\n[pc_run] row=unit rc=0 secs=9\n[pc_run] verdict=PASS rows=1\n")
    seen, jobs, head = [], {}, ["a" * 40]

    def start(cmd, name=None):   # as detached_job.start: the job that runs under the name, else a new one
        if name not in jobs:
            seen.append((cmd, name))
            jobs[name] = {"cmd": list(cmd), "state": "running", "started": 1.0, "log": str(log)}
        return jobs[name]

    def wait(name):
        return dict(jobs[name], state="done", rc=0, ended=10.0)
    monkeypatch.setattr(detached_job, "start", start)
    monkeypatch.setattr(detached_job, "wait", wait)
    monkeypatch.setattr(pc_run, "git", lambda *a: head[0])
    assert pc_run.main(["--job", "s05-games", "--fresh", "--", "unit"]) == 0
    assert seen[0][1] == "s05-games" and seen[0][0][2:] == ["--expect-head", head[0], "--fresh", "--", "unit"]
    out = capsys.readouterr().out
    assert "verdict=PASS" in out and "row=unit rc=0" in out and "verdict=FAIL" not in out and "noise" not in out
    assert pc_run.main(["--job", "s05-games", "--fresh", "--", "unit"]) == 0 and len(seen) == 1   # asked again: the same job
    assert pc_run.main(["--job", "s05-games", "--", "lint"]) == 2                                 # the name is taken by other rows: their result is not ours
    head[0] = "b" * 40
    assert pc_run.main(["--job", "s05-games", "--fresh", "--", "unit"]) == 2 and len(seen) == 1   # nor is the result of the commit before
    assert "another commit" in capsys.readouterr().out


def test_two_arms_of_one_comparison_never_share_a_folder(tmp_path):
    """mc2-slot04 a97bcfa4, 12-22: four captures with a bookmark file by its full path ended in one folder and one log, all rc 0."""
    ctx = pc_run.Ctx(tmp_path, tmp_path / "i", tmp_path / "o", 4)
    mark = "E:/mc2-live/proofs/909-terrain-cliff-displacement/bookmarks/cliff_wall_day_close.json"
    names = [pc_run.plan(f"capture:mc2_10:{mark}:MC2_TERRAIN_CLIFF_DISPLACE_AMP={n}", ctx).name for n in (12, 30, 60, 120)]
    assert len(set(names)) == 4 and max(map(len, names)) == 80
    assert pc_run.row_name("capture:mc2_01:x:MC2_X=0") == "capture_mc2_01_x_MC2_X_0"      # a short name stays as it was


def test_a_list_with_two_rows_for_one_folder_is_refused(games, capsys):
    assert games.run("screen:load@1", "screen:load_1") == pc_run.RC_UNSUPPORTED             # `@` and `_` become the same name
    assert "same log and folder (screen_load_1)" in capsys.readouterr().out and games.events == []


def test_names_that_do_not_exist_are_refused_before_the_build(games, monkeypatch, capsys):
    monkeypatch.setattr(pc_run, "ensure_built", lambda *a, **k: pytest.fail("built"))
    rows = ("perf:no-such-scene", "screen:no_such_screen", "mission-load:mc2_01,no_such_a", "determinism:no_such_b:audit", "saveload:no_such_c", "capture:no_such_d:x")
    assert games.run(*rows, "perf:battle-day,mc2_01@p12", "mission-load:mc2_03", "saveload", "screen:mainmenu@60") == pc_run.RC_UNSUPPORTED
    out = capsys.readouterr().out
    assert "no timing scene no-such-scene" in out and "unknown screen id 'no_such_screen'" in out
    assert all(f"no mission no_such_{x} in" in out for x in "abcd")
    assert "row perf:battle-day" not in out and "row mission-load:mc2_03" not in out and "row saveload:" not in out.replace("row saveload:no_such_c", "") \
        and "row screen:mainmenu" not in out


def test_a_mission_of_the_install_or_of_a_mod_is_known(tmp_path):
    ctx = pc_run.Ctx(pc_run.ROOT, tmp_path, tmp_path / "o", 4)
    assert "no mission my_map" in pc_run.unknown_name("capture:my_map:x", ctx)
    (tmp_path / "mods" / "m" / "data" / "missions").mkdir(parents=True)
    (tmp_path / "mods" / "m" / "data" / "missions" / "my_map.fit").write_text("")
    assert pc_run.unknown_name("capture:my_map:x", ctx) == ""


def test_what_a_group_hands_to_its_games_is_the_harnesses_own(tmp_path):
    """A name that mc2_env_pin does not know is called an ignored test setting in every run of a group, and --strict-env refuses the run."""
    import mc2_env_pin
    group = pc_run.CardGroup(pc_run.Ctx(tmp_path, tmp_path, tmp_path, 4), 1, True)
    group.tag = "lane-x-1"
    assert [k for k in group.env(last=True) if k not in mc2_env_pin.HARNESS_ONLY_NAMES] == []


def test_a_lane_row_waits_as_long_for_the_card_as_it_says_and_a_merge_does_not(tmp_path, monkeypatch):
    """12-22: 951, 980, 909 and 1020 stopped unfinished: the owner's game had the card for more than 10 min, and --lock-wait never reached the harness."""
    got = {}
    monkeypatch.setattr(pc_run, "run_rows", lambda rows, repo, **k: got.update(k) or 0)
    for name in ("MC2_IN_GATE", "MC2_BOX_MERGE"):
        monkeypatch.delenv(name, raising=False)
    run = ["--dry-run", "--repo", str(tmp_path), "--", "lint"]
    pc_run.main(run)
    assert got["lock_wait"] is None   # run_rows decides, for box_run too
    pc_run.main(["--lock-wait", "30", *run])
    assert got["lock_wait"] == 30
    row = pc_run.plan("mission-load:mc2_01", ctx(tmp_path))
    assert row.kind == "game" and not any("--wait-timeout" in c["argv"] for c in row.cmds)
    monkeypatch.setenv("MC2_IN_GATE", "1")
    assert any("--wait-timeout" in c["argv"] for c in pc_run.plan("mission-load:mc2_01", ctx(tmp_path)).cmds)


def test_scripted_moves_row_puts_its_exe_into_the_install_play_mission_drives(tmp_path):
    cmds = [c if isinstance(c, list) else c["argv"] for c in pc_run.plan("scripted-moves", ctx(tmp_path)).cmds]
    build, copy, play = (next(i for i, c in enumerate(cmds) if any(marker in str(x) for x in c)) for marker in ("mc2_scripted_moves", "shutil.copy2", "--batch"))
    assert build < copy < play, "the exe must be built, then copied into the install, before play_mission starts it"
    assert cmds[copy][-2].endswith("mc2_scripted_moves.exe") and cmds[copy][-1] == str(ctx(tmp_path).install / "mc2_scripted_moves.exe")


#: One row of every kind plan() knows, and the arms of `syncval`. A kind that is missing here fails the test below.
ROW_OF_EACH_KIND = {
    "build": "build", "lint": "lint", "contracts": "contracts", "pytest": "pytest", "pytest:": "pytest:x", "unit": "unit", "unit:": "unit:x", "unit-san": "unit-san",
    "unit-san:": "unit-san:tsan", "cpu:": "cpu:x", "sh:": "sh:x", "gpu:": "gpu:x", "bm:": "bm:x", "smoke-lite": "smoke-lite", "smoke-tier1": "smoke-tier1",
    "syncval": "syncval", "syncval:": "syncval:imgui", "valsum": "valsum", "capture:": "capture:mc2_01:x", "seq:": "seq:mc2_01:x", "screen:": "screen:mainmenu",
    "determinism:": "determinism:mc2_01", "saveload": "saveload", "saveload:": "saveload:mc2_10", "mission-load:": "mission-load:mc2_01,mc2_02",
    "scripted-moves": "scripted-moves", "perf:": "perf:battle-day", "gpu-passes": "gpu-passes", "toy:": "toy:day", "scene:": "scene:x", "toyfx:": "toyfx:all",
    "toybeam:": "toybeam:laser", "ab:": "ab:HEAD", "nvprof:": "nvprof:x"}


def test_every_command_of_every_game_row_waits_as_long_as_the_run(tmp_path, monkeypatch):
    """12-22: 5400 s reached the planned commands only; `valsum` and `ab:` make theirs later and still gave up after 600 s."""
    import inspect
    known = set()
    for eq, starts in re.findall(r"""\br == ("[^"]+")|\br\.startswith\((\([^)]*\)|"[^"]+")\)""", inspect.getsource(pc_run.plan)):
        known |= set(re.findall(r'"([^"]+)"', eq or starts))
    assert known == set(ROW_OF_EACH_KIND)
    for name in ("MC2_IN_GATE", "MC2_BOX_MERGE"):
        monkeypatch.delenv(name, raising=False)
    monkeypatch.setenv("MC2_HOST_LEASE_TIMEOUT", "1")   # what the shell says is not what the run says
    started, now = {}, []

    class Child:
        def __init__(self, argv, env=None, **kw):
            started.setdefault(now[0], []).append(env.get("MC2_HOST_LEASE_TIMEOUT"))
    monkeypatch.setattr(pc_run.subprocess, "Popen", Child)
    monkeypatch.setattr(pc_run.row_watchdog, "watch", lambda *a, **k: (0, ""))
    monkeypatch.setattr(pc_run, "AB_TREE", str(tmp_path / "before"))
    monkeypatch.setattr(pc_run, "PROOFS", tmp_path / "proofs")
    monkeypatch.setattr(pc_run, "git", lambda *a: "abc")
    monkeypatch.setattr(pc_run, "tree_dirty", lambda *a: "")
    monkeypatch.setattr(pc_run, "tree_key", lambda *a: "t")
    monkeypatch.setattr(pc_run, "runtime_tree_key", lambda *a: "t")
    monkeypatch.setattr(pc_run, "exe_sha", lambda *a: "e")
    monkeypatch.setattr(pc_run, "ensure_built", lambda *a, **k: 0)
    monkeypatch.setattr(pc_run, "owner_game_reason", lambda: "")
    monkeypatch.setattr(pc_run, "_ab_cleanup", lambda *a, **k: None)
    monkeypatch.setattr(pc_run, "bootstrap_cmds", lambda inst: ([], []))
    monkeypatch.setattr(pc_run.deploy_coherence_gate, "enforce", lambda *a: None)
    monkeypatch.setattr(pc_run, "lane_gpu_slot", lambda *a: contextlib.nullcontext(True))
    monkeypatch.setattr(pc_run.host_lease, "lost_lease", lambda: "")
    monkeypatch.setattr(pc_run.install_seal, "take", lambda *a: None)
    rows = [*ROW_OF_EACH_KIND.values(), *(f"syncval:{a}" for a in pc_run.SYNCVAL_ARMS)]
    games = [r for r in rows if pc_run.plan(r, ctx(tmp_path)).kind == "game"]
    for wait in (5400, 30):
        started.clear()
        for row in rows:
            now[:] = [row]
            pc_run.run_rows([row], tmp_path, install=tmp_path / "i", jobs=1, fresh=True, **({} if wait == 5400 else {"lock_wait": wait}))
        assert {"valsum", "ab:HEAD", "gpu:x", "toy:day", "saveload"} <= set(games) <= set(started)
        assert {r: set(v) for r, v in started.items() if r in games} == {r: {str(wait)} for r in games}
        assert not [r for r, v in started.items() if r not in games and str(wait) in v]
    monkeypatch.setenv("MC2_BOX_MERGE", "1")   # a merge keeps its own
    started.clear()
    now[:] = ["valsum"]
    pc_run.run_rows(["valsum"], tmp_path, install=tmp_path / "i", jobs=1, fresh=True)
    assert set(started["valsum"]) == {"1"}


def test_the_watchdogs_pause_covers_the_wait_and_ends_with_the_run(tmp_path, monkeypatch):
    seen = []
    monkeypatch.setattr(pc_run.row_watchdog, "LEASE_PAUSE_MAX_S", 1800.0)
    monkeypatch.setattr(pc_run, "preflight", lambda steps, c: seen.append(pc_run.row_watchdog.LEASE_PAUSE_MAX_S) or ["stop here"])
    for name in ("MC2_IN_GATE", "MC2_BOX_MERGE"):
        monkeypatch.delenv(name, raising=False)
    monkeypatch.setattr(pc_run, "PROOFS", tmp_path)
    monkeypatch.setattr(pc_run, "git", lambda *a: "abc")
    assert pc_run.run_rows(["lint", "mission-load:mc2_01"], tmp_path, install=tmp_path / "i", jobs=1) == pc_run.RC_UNSUPPORTED   # as box_run calls it
    assert seen == [16200] and pc_run.row_watchdog.LEASE_PAUSE_MAX_S == 1800


def test_stock_files_unlike_the_seed_are_named_and_never_written(tmp_path, monkeypatch):
    """12-22: a partisan.ini of 342 bytes in the seed (stock: 338) stopped 218 and 970 at their last rows, hours after the install was made. An edit that a
    deploy kept looks the same as a stray file, so nothing is put back."""
    import gate_proc
    seed, inst = tmp_path / "seed", tmp_path / "inst"
    for root, files in ((seed, {"partisan.ini": "stock", "removed.ini": "x", "same.ini": "s", "a.tga": "xx"}), (inst, {"partisan.ini": "kept edit", "own.ini": "y", "same.ini": "s", "a.tga": "x"})):
        (root / "data" / "tgl").mkdir(parents=True)
        for name, text in files.items():
            (root / "data" / "tgl" / name).write_text(text)
        (root / "data" / "objects").mkdir()
        (root / "data" / "objects" / "b.tga").write_text("x" if root == seed else "xx")      # the fingerprint leaves pictures out in data/tgl only
    before, said, asked = {p: p.read_text() for p in inst.rglob("*") if p.is_file()}, [], []
    monkeypatch.setattr(gate_proc, "data_fingerprint_check", lambda root, **k: asked.append(root) or ("FAIL", "the declared data changed"))
    pc_run.name_stray_stock(tmp_path / "lane", inst, said.append, seed)
    assert {p: p.read_text() for p in inst.rglob("*") if p.is_file()} == before and asked == [str(tmp_path / "lane")]   # the baselines of the tree under test
    assert len(said) == 1 and "the declared data changed" in said[0] and f"delete {inst} and run the same rows again" in said[0]
    assert "data/tgl/own.ini, data/tgl/partisan.ini, data/tgl/removed.ini, data/objects/b.tga." in said[0]
    monkeypatch.setattr(gate_proc, "data_fingerprint_check", lambda *a, **k: ("OK", ""))
    pc_run.name_stray_stock(tmp_path / "lane", inst, said.append, seed)
    assert len(said) == 1


@pytest.fixture
def two_commits(tmp_path, monkeypatch):
    """The lane's repo with two commits, and AB_TREE at the newer one with what its deploy cooked: a file git ignores, a new file, a link into shared data."""
    def git(*a):
        return console_child.run_console(subprocess.run, ["git", "-C", str(tmp_path), "-c", "user.name=t", "-c", "user.email=t@t", *a],
                                         capture_output=True, text=True, check=True).stdout.strip()
    git("init", "-q")
    (tmp_path / ".gitignore").write_text("*.ktx2\nbuild64-ninja/\n/tree/\n/i/\n/o/\n/shared/\n")
    for n in ("old", "new"):
        (tmp_path / "a.txt").write_text(n)
        git("add", ".gitignore", "a.txt")
        git("commit", "-qm", n)
    tree, shared = tmp_path / "tree", tmp_path / "shared"
    git("worktree", "add", "-q", "--detach", str(tree))
    for f in (tree / "data" / "cooked.ktx2", tree / "data" / "stray.txt", tree / "build64-ninja" / "a.obj", shared / "pak"):
        f.parent.mkdir(exist_ok=True)
        f.write_text("of the newer commit")
    if sys.platform == "win32":
        import _winapi
        _winapi.CreateJunction(str(shared), str(tree / "link"))
    monkeypatch.setattr(pc_run, "AB_TREE", str(tree))
    return tree


def _ab(monkeypatch, tmp_path, run_cmd, wait=0, ref="HEAD~1"):
    monkeypatch.setenv("MC2_PC_AB_TREE", str(tmp_path / "at-another-commit"))   # older orders set it: such a tree was built at whatever commit it had
    monkeypatch.setattr(pc_run, "bootstrap_cmds", lambda inst: ([], []))
    monkeypatch.setattr(pc_run, "run_cmd", run_cmd)
    monkeypatch.setattr(pc_run, "INSTALL_ROOT", tmp_path / "i")
    c = pc_run.Ctx(tmp_path, tmp_path / "i" / "x", tmp_path / "o", 4, lock_wait=wait)
    log = io.BytesIO()
    return pc_run.prep_ab(pc_run.plan(f"ab:{ref}", c), c, log), log.getvalue().decode()


def test_the_before_side_is_the_before_commit_and_nothing_of_another(tmp_path, monkeypatch, two_commits):
    """A deploy ships cooked files that git ignores; a checkout leaves those of the last turn where they are."""
    seen = []

    def run_cmd(cmd, *a):
        if isinstance(cmd, list) and cmd[0] == "git":
            return console_child.run_console(subprocess.run, ["git", *cmd[1:]], capture_output=True).returncode
        if isinstance(cmd, dict) and "scripts/ninja_build.py" in cmd["argv"]:
            assert cmd["cwd"] == str(two_commits)
            seen.append(sorted(p.relative_to(two_commits).as_posix() for p in two_commits.rglob("*") if p.is_file()))
        return 0
    assert _ab(monkeypatch, tmp_path, run_cmd)[0] == 0
    assert seen == [[".git", ".gitignore", "a.txt", "build64-ninja/a.obj"]] and (two_commits / "a.txt").read_text() == "old"
    assert (tmp_path / "shared" / "pak").read_text() == "of the newer commit"
    (two_commits / "a.txt").write_text("somebody's work")
    assert _ab(monkeypatch, tmp_path, run_cmd)[0] == pc_run.RC_INFRA and (two_commits / "a.txt").read_text() == "somebody's work" and len(seen) == 1


def test_the_before_side_of_an_ab_row_builds_where_the_compile_cache_reaches(monkeypatch):
    """12-22 23:30, lane 1091: the before tree was <scratch>/pc-ab-<sha>, and configure_ninja refused it. This asks that very refusal."""
    import configure_ninja as cn
    monkeypatch.delenv("MC2_ALLOW_COLD", raising=False)
    monkeypatch.setattr(cn.subprocess, "run", lambda *a, **k: subprocess.CompletedProcess(a, 0, "base directories " + ",".join(cn.SCCACHE_FIXED_ROOTS).lower() + "\n"
                                                                                      + cn.compile_cache_env(".")["SCCACHE_DIR"].replace("\\", "/").lower(), ""))
    cn.ensure_cache_server(pc_run.AB_TREE, cn.compile_cache_env(pc_run.AB_TREE))   # sys.exit when it refuses
    with pytest.raises(SystemExit, match="outside the cache-covered roots"):
        cn.ensure_cache_server(f"{pc_run.SCRATCH_ROOT}/pc-ab-12345678", cn.compile_cache_env("."))


def test_one_ab_row_at_a_time_and_a_waiting_one_deletes_nothing(tmp_path, monkeypatch, two_commits):
    """Two runs of one lane have the same before install: the one that gave up deleted it under the other."""
    before = tmp_path / "i" / "x-abbefore"
    for folder in (before, two_commits):
        with pc_run.ab_turn(folder, 1), pytest.raises(TimeoutError), pc_run.ab_turn(folder, 0):
            pass
    (before / "mc2.exe").parent.mkdir()
    (before / "mc2.exe").write_text("the other run's")
    real, asked, ran = pc_run.ab_turn, [], []

    def taken(folder, wait_s):
        asked.append((Path(folder), wait_s))
        raise TimeoutError("still held")
    monkeypatch.setattr(pc_run, "ab_turn", taken)
    assert _ab(monkeypatch, tmp_path, lambda *a: ran.append(a) or 0, 7)[0] == pc_run.RC_LOCK_TIMEOUT
    assert asked == [(before, 7)] and not ran and (before / "mc2.exe").exists()

    held = []

    @contextlib.contextmanager
    def turn(folder, wait_s):
        with real(folder, wait_s):
            held.append(Path(folder))
            yield
            held.remove(Path(folder))
    monkeypatch.setattr(pc_run, "ab_turn", turn)
    monkeypatch.setattr(pc_run, "_ab_before", lambda *a, **k: ran.append(list(held)) or 0)
    monkeypatch.setattr(pc_run, "_ab_compare", lambda *a: ran.append(list(held)) or 0)
    monkeypatch.setattr(pc_run, "_ab_cleanup", lambda *a: ran.append(list(held)))
    assert _ab(monkeypatch, tmp_path, None)[0] == 0 and ran == [[before, two_commits], [before], [before]] and not held


def test_what_git_or_the_disk_refuses_ends_the_ab_row_and_not_the_run(tmp_path, monkeypatch, two_commits):
    rc, log = _ab(monkeypatch, tmp_path, lambda *a: 0, ref="nosuchref")
    assert rc == pc_run.RC_INFRA and "nosuchref" in log
    with monkeypatch.context() as m:
        m.setattr(pc_run.console_child, "drop_links", lambda wt: (_ for _ in ()).throw(PermissionError("a link in use")))
        rc, log = _ab(m, tmp_path, lambda *a: 0)
    assert rc == pc_run.RC_INFRA and "a link in use" in log
    (two_commits / ".git").unlink()   # hidden on Windows: it cannot be overwritten
    (two_commits / ".git").write_text("gitdir: nowhere")
    rc, log = _ab(monkeypatch, tmp_path, lambda *a: 0)
    assert rc == pc_run.RC_INFRA and "nowhere" in log


def test_a_perf_row_takes_a_night_pose_and_arms(tmp_path):
    ctx = pc_run.Ctx(pc_run.ROOT, tmp_path, tmp_path / "o", 4)
    argv = pc_run.plan("perf:mc2_22@p12+night,mc2_01+off:MC2_X=0+on:MC2_X=1", ctx).cmds[0]["argv"]
    assert argv[argv.index("--scenes") + 1] == "mc2_22@p12+night,mc2_01" and argv[-4:] == ["--arm", "off:MC2_X=0", "--arm", "on:MC2_X=1"]


def test_every_stock_mission_can_be_timed_and_no_other(tmp_path):
    ctx = pc_run.Ctx(pc_run.ROOT, tmp_path, tmp_path / "o", 4)
    assert "+nite" in pc_run.unknown_name("perf:mc2_22@p12+nite", ctx)
    assert pc_run.unknown_name("perf:mc2_18,mc2_05-sweep,mc2_22@p12+night", ctx) == "" and pc_run.unknown_name("perf:battle-day", ctx) == ""
    assert "no timing scene mc2_25" in pc_run.unknown_name("perf:mc2_25", ctx) and "mc2_18@p99" in pc_run.unknown_name("perf:mc2_18@p99", ctx)

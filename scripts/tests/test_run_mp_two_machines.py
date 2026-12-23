"""run_mp_two_machines.py: the one-page log names the first failure (step, side, exact line) or the equal steps."""
from __future__ import annotations

import hashlib
import json
import os
import shutil
import sys
import zipfile
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import run_mp_two_machines as tm  # noqa: E402

# Recorded rows (E:/mc2-live/proofs/242-mp-watch-numbers/green_point2/session/host/session.trace, 12-22).
HEAD = ["IDENTITY executable=1db2c74eacc93b6b53d3d38195a0fd9efb031c41049483802947ff1d94b11b8d "
        "content=c490203f62333d7bef91fc962a06cdd6b841d1c518cffe4a39d5c3652622e101 mission=mc2_01 seed=12345",
        "LISTENING", "SIM_DATA verified=c490203f62333d7bef91fc962a06cdd6b841d1c518cffe4a39d5c3652622e101",
        "LOADED both peers; rendezvous_ms=15433", "NETWORK rtt_ms=12 jitter_ms=7 input_delay=3 measured_rtt_ms=5 measured_jitter_ms=1"]
STEPS = ["H 1 f4835acd731239e4 56bf8368e2fa4ed0 5bca8ef45770bbf0 48a2850abc53e78d d013cd5ada4992b3",
         "H 2 f4835acd731239e4 56bf8368e2fa4ed0 5bca8ef45770bbf0 c95853e2cd1015f1 d013cd5ada4992b3",
         "H 3 f4835acd731239e4 56bf8368e2fa4ed0 5bca8ef45770bbf0 f1ab3ee183c9550f d013cd5ada4992b3",
         "H 4 2ed8090a36bdedba 56bf8368e2fa4ed0 5bca8ef45770bbf0 7ed69b43363d8e36 d013f25a767162f1"]


def peers(tmp_path, host_lines, client_lines, host_err="", client_err=""):
    dirs = []
    for name, lines, err in (("host", host_lines, host_err), ("client", client_lines, client_err)):
        peer = tmp_path / name
        peer.mkdir()
        if lines is not None:
            (peer / "session.trace").write_text("\n".join(lines) + "\n", encoding="utf-8")
        (peer / "stderr.log").write_text(err, encoding="utf-8")
        dirs.append(peer)
    return dirs


def test_equal_steps_and_clean_exits_are_no_failure(tmp_path):
    assert tm.first_failure(*peers(tmp_path, HEAD + STEPS, HEAD[:1] + HEAD[2:] + STEPS), 4, {"host": 0, "client": 0}) is None


def test_a_differing_checksum_names_its_step(tmp_path):
    bad = STEPS[:2] + [STEPS[2].replace("f1ab3ee183c9550f", "0000000000000000"), STEPS[3]]
    failure = tm.first_failure(*peers(tmp_path, HEAD + STEPS, HEAD + bad), 4, {"host": 0, "client": 0})
    assert failure.startswith("step 3, both, checksums differ") and "0000000000000000" in failure


def test_the_11_15_handshake_timeout_is_step_1_on_the_side_that_stopped(tmp_path):
    host = HEAD[:2] + ["STOP MP handshake timeout"]
    client = HEAD[:1] + ["STOP MP peer disconnected"]
    failure = tm.first_failure(*peers(tmp_path, host, client), 9000, {"host": 3, "client": 3})
    assert failure == "step 1, client, STOP MP peer disconnected"


def test_a_stop_after_equal_steps_names_the_next_step(tmp_path):
    failure = tm.first_failure(*peers(tmp_path, HEAD + STEPS, HEAD + STEPS[:2] + ["STOP MP peer stalled"]), 9000, {"host": 0, "client": 3})
    assert failure == "step 3, client, STOP MP peer stalled"


def test_no_listening_host_and_missing_trace(tmp_path):
    assert tm.first_failure(*peers(tmp_path, HEAD[:1], HEAD), 4, {}).startswith("listen, host, never LISTENING")
    other = tmp_path / "second"
    other.mkdir()
    failure = tm.first_failure(*peers(other, HEAD + STEPS, None, client_err="boot\n[MP] matching local model and animation assets required\n"), 4, {})
    assert failure == "start, client, no session.trace; last stderr line: [MP] matching local model and animation assets required"


def test_a_short_trace_or_bad_exit_code_is_a_failure(tmp_path):
    assert tm.first_failure(*peers(tmp_path, HEAD + STEPS, HEAD + STEPS[:3]), 4, {}).startswith("step 4, client, trace ends at step 3")
    other = tmp_path / "second"
    other.mkdir()
    assert tm.first_failure(*peers(other, HEAD + STEPS, HEAD + STEPS, host_err="x\nlast\n"), 4, {"host": 1, "client": 0}) == "exit, host, rc=1; last stderr line: last"


def test_options_values_read_the_cfg_rows():
    text = "FITini\n[Options]\nl Difficulty = 1\nb UnlimitedAmmo = TRUE\n"
    assert tm.options_values(text) == {"Difficulty": "1", "UnlimitedAmmo": "TRUE"}
    assert tm.options_values("") == {"Difficulty": "missing", "UnlimitedAmmo": "missing"}


@pytest.mark.parametrize("failure, last", [(None, "9000 equal steps"), ("step 3, client, STOP MP peer stalled", "FIRST FAILURE: step 3, client, STOP MP peer stalled")])
def test_the_log_carries_the_machine_facts_and_one_verdict(failure, last):
    facts = dict(run=2, exe_pc="ab" * 32, exe_laptop="ab" * 32, cpu_pc="AMD Ryzen 9 5900XT", cpu_laptop="Intel(R) Core(TM) i7-7700HQ CPU @ 2.80GHz",
                 options_pc={"Difficulty": "1", "UnlimitedAmmo": "TRUE"}, options_laptop={"Difficulty": "2", "UnlimitedAmmo": "FALSE"},
                 rc_host=0, rc_client=0, compare="PASS")
    text = tm.render_log(facts, failure, 9000)
    assert "exe SHA laptop " + "ab" * 32 in text and "i7-7700HQ" in text
    assert "options.cfg laptop Difficulty=2 UnlimitedAmmo=FALSE" in text and "exit codes host=0 client=0" in text
    assert [line for line in text.splitlines() if "equal steps" in line or line.startswith("FIRST FAILURE")] == [last]


def test_the_job_runs_the_lane_driver_as_host_with_the_private_lease_env():
    job = tm.job_spec("192.168.68.81:23460", 9000, 2400, True)
    assert job["argv"][1:4] == ["{ROOT}/mp-proof/scripts/run_mp_two_machines.py", "--laptop-host", "{ROOT}"]
    assert job["argv"][4:8] == ["--", "--install", "{ROOT}", "--role"] and job["argv"][8] == "host"
    assert "--wall-clock" in job["argv"] and job["env"]["MC2_HOST_LEASE_PATH"].startswith("C:/mc2farm")


def test_the_delta_carries_the_gate_table_and_lazy_imports(tmp_path):
    """Without Gates/gate_table.json the env scrub kept the farm's MC2_* names and the strict engine exited 78 (12-22)."""
    delta = tm.build_delta(tmp_path, tmp_path, dict(replace=[], remove=[]))
    for rel in ("mp-proof/Gates/gate_table.json", "mp-proof/scripts/build_tokens.py", "mp-proof/scripts/smoke_lib/runner.py",
                "mp-proof/tools/repo_intel/lane_model.py"):
        assert (delta / rel).is_file(), rel


def install_with(root, loose: dict, pak: dict):
    for key, data in loose.items():
        (root / key).parent.mkdir(parents=True, exist_ok=True)
        (root / key).write_bytes(data)
    (root / "paks").mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(root / "paks" / "loose.mc2pak", "w") as archive:
        for key, data in pak.items():
            archive.writestr(key, data)
    return root


def test_the_join_checked_set_takes_loose_over_pak_and_only_synced_rows(tmp_path):
    root = install_with(tmp_path, {"data/tgl/a.ini": b"disk", "data/tgl/x.tga": b"cosmetic", "data/anim_overrides/c.json": b"c"},
                        {"data/tgl/a.ini": b"pak", "data/tgl/b.glb": b"model", "data/missions/m.fit": b"sent by the host"})
    found = tm.sim_set(root)
    assert sorted(found) == ["data/anim_overrides/c.json", "data/tgl/a.ini", "data/tgl/b.glb"]
    assert found["data/tgl/a.ini"] == hashlib.sha256(b"disk").hexdigest()
    assert tm.read_member(root, "data/tgl/b.glb") == b"model" and tm.read_member(root, "data/tgl/a.ini") == b"disk"


def test_the_plan_sends_differing_and_missing_files_and_removes_laptop_only_ones():
    """12-22: the laptop's 12-02 data had data/tgl/1024/cook.json (and 9 more) that this PC lacks; the join refused."""
    pc = {"data/tgl/a.ini": "1", "data/tgl/b.glb": "2", "data/tgl/new.json": "3"}
    laptop = {"data/tgl/a.ini": "1", "data/tgl/b.glb": "old", "data/tgl/1024/cook.json": "4"}
    assert tm.sync_plan(pc, laptop) == dict(replace=["data/tgl/b.glb", "data/tgl/new.json"], remove=["data/tgl/1024/cook.json"], expected=pc)
    assert tm.sync_plan(pc, dict(pc)) == dict(replace=[], remove=[], expected=pc)


@pytest.mark.skipif(sys.platform != "win32", reason="the farm job tree junctions data/ on Windows")
def test_the_laptop_copy_is_rebuilt_from_hardlinks_and_the_seed_is_untouched(tmp_path):
    import _winapi
    seed = install_with(tmp_path / "install", {"data/tgl/a.ini": b"same", "data/tgl/b.glb": b"old", "data/tgl/1024/cook.json": b"stale",
                                               "data/missions/m.fit": b"mission"}, {})
    job = tmp_path / "work" / "0123"
    (job / "mp-proof" / "sim-files" / "data" / "tgl").mkdir(parents=True)
    _winapi.CreateJunction(str(seed / "data"), str(job / "data"))
    (job / tm.SYNC_FILE).write_text(json.dumps(dict(replace=["data/tgl/b.glb", "data/tgl/new.json"], remove=["data/tgl/1024/cook.json"])), encoding="utf-8")
    (job / tm.SYNC_FILES / "data/tgl/b.glb").write_bytes(b"new")
    (job / tm.SYNC_FILES / "data/tgl/new.json").write_bytes(b"added")
    lines = tm.apply_sim_sync(job, tmp_path / "work")
    assert lines == ["sim sync: removed data/tgl/1024/cook.json", "sim sync: replaced data/tgl/b.glb", "sim sync: replaced data/tgl/new.json"]
    assert not (job / "data").is_junction() and not (job / "data/tgl/1024/cook.json").exists()
    assert (job / "data/tgl/b.glb").read_bytes() == b"new" and (job / "data/tgl/new.json").read_bytes() == b"added"
    assert (job / "data/missions/m.fit").read_bytes() == b"mission" and os.stat(job / "data/tgl/a.ini").st_nlink == 2
    assert (seed / "data/tgl/1024/cook.json").read_bytes() == b"stale" and (seed / "data/tgl/b.glb").read_bytes() == b"old"
    shutil.rmtree(job)  # what the farm cleanup does: the seed keeps every file
    assert (seed / "data/tgl/a.ini").read_bytes() == b"same" and (seed / "data/tgl/1024/cook.json").exists()


def test_the_sync_refuses_a_tree_outside_the_farm_work_dir_and_unsafe_keys(tmp_path):
    job = tmp_path / "elsewhere"
    (job / "mp-proof").mkdir(parents=True)
    (job / tm.SYNC_FILE).write_text(json.dumps(dict(replace=[], remove=["data/tgl/a.ini"])), encoding="utf-8")
    with pytest.raises(SystemExit, match="not a farm job tree"):
        tm.apply_sim_sync(job, tmp_path / "work")
    for key in ("data/tgl/../../options.cfg", "data/missions/m.fit", "data/tgl//a.ini", "data/tgl/c:x"):
        assert not tm.safe_sync_key(key), key
    assert tm.safe_sync_key("data/tgl/1024/cook.json")


def test_the_normal_clock_end_is_no_failure_but_an_early_disconnect_is(tmp_path):
    """12-22 normal-clock run: host ended at 9239 (rc 0), client at 9240 with STOP MP peer disconnected (rc 3)."""
    host, client = HEAD + STEPS[:3], HEAD + STEPS + ["STOP MP peer disconnected"]
    rcs = {"host": 0, "client": 3}
    assert tm.first_failure(*peers(tmp_path, host, client), 3, rcs, wall_clock=True) is None
    fixed = tmp_path / "fixed"
    fixed.mkdir()
    assert tm.first_failure(*peers(fixed, host, client), 3, rcs) == "step 5, client, STOP MP peer disconnected"
    early = tmp_path / "early"
    early.mkdir()
    assert tm.first_failure(*peers(early, host, client), 9000, rcs, wall_clock=True) == "step 5, client, STOP MP peer disconnected"


def test_the_first_mounted_pack_part_wins_as_in_the_engine(tmp_path):
    """mclib/vfs_index.cpp mountParts: extras, extras-2, ..., loose, loose-2, ...; an earlier part wins within the loose rung."""
    (tmp_path / "paks").mkdir()
    for name, data in (("loose.mc2pak", b"loose"), ("loose-2.mc2pak", b"loose-2"), ("extras.mc2pak", b"extras"), ("extras-2.mc2pak", b"extras-2")):
        with zipfile.ZipFile(tmp_path / "paks" / name, "w") as archive:
            archive.writestr("data/tgl/a.ini", data)
            archive.writestr(f"data/tgl/{name}.ini", data)
    found = tm.sim_set(tmp_path)
    assert found["data/tgl/a.ini"] == hashlib.sha256(b"extras").hexdigest()
    assert tm.read_member(tmp_path, "data/tgl/a.ini") == b"extras"
    assert [p.name for p in tm.pak_parts(tmp_path)] == ["extras.mc2pak", "extras-2.mc2pak", "loose.mc2pak", "loose-2.mc2pak"]


@pytest.mark.skipif(sys.platform != "win32", reason="the farm job tree junctions data/ on Windows")
def test_a_laptop_key_held_in_a_pak_stops_the_job_instead_of_claiming_a_removal(tmp_path):
    import _winapi
    seed = install_with(tmp_path / "install", {"data/tgl/a.ini": b"same"}, {"data/tgl/gone.glb": b"deleted on main"})
    job = tmp_path / "work" / "0123"
    (job / "mp-proof").mkdir(parents=True)
    _winapi.CreateJunction(str(seed / "data"), str(job / "data"))
    (job / "paks").mkdir()
    os.link(seed / "paks" / "loose.mc2pak", job / "paks" / "loose.mc2pak")
    pc = {"data/tgl/a.ini": hashlib.sha256(b"same").hexdigest()}
    plan = tm.sync_plan(pc, tm.sim_set(seed))
    assert plan["remove"] == ["data/tgl/gone.glb"]
    (job / tm.SYNC_FILE).write_text(json.dumps(plan), encoding="utf-8")
    with pytest.raises(SystemExit, match="still differ .*needs host.py reseed.*data/tgl/gone.glb"):
        tm.apply_sim_sync(job, tmp_path / "work")


@pytest.mark.parametrize("network, public", [("Wi-Fi=Public", True), ("Wi-Fi=Private", False), ("Wi-Fi=Private,vEthernet (WSL)=Public", False),
                                             ("no interface owns the endpoint address", False), ("", False)])
def test_only_the_endpoint_interface_profile_counts(network, public):
    assert tm.network_is_public(network) is public


def test_the_laptop_hash_code_runs_on_its_own(tmp_path, capsys):
    """12-22 16:54: the snippet sent to the laptop held sim_set but not pak_parts, and the remote Python failed."""
    install_with(tmp_path, {"data/tgl/a.ini": b"disk"}, {"data/tgl/b.glb": b"model"})
    exec(compile(tm.sim_set_code(str(tmp_path)), "remote", "exec"), {"__name__": "remote"})
    assert json.loads(capsys.readouterr().out.splitlines()[-1]) == tm.sim_set(tmp_path)


@pytest.mark.parametrize("rcs, results, want", [
    ((0, 0), ("PASS", "PASS"), None),
    ((1, 0), ("FAIL", "PASS"), "role, client, PC launcher rc=1"),
    ((0, 1), ("PASS", "FAIL"), "role, host, farm job rc=1"),
    ((0, None), ("PASS", "PASS"), "role, host, farm job rc=None"),
    ((0, 0), ("PASS", "FAIL"), "role, host, engine shutdown incomplete"),
    ((0, 0), ("PASS", None), "role, host, no role verdict")])
def test_equal_traces_need_both_role_verdicts_too(tmp_path, rcs, results, want):
    """12-22 tip review: a role that failed its own checks ('engine shutdown incomplete', exit 1) still read PASS."""
    paths = [tmp_path / side / "result.json" for side in ("pc", "laptop")]
    for path, result in zip(paths, results):
        if result:
            path.parent.mkdir(parents=True)
            run = dict(result=result, **({} if result == "PASS" else {"error": "engine shutdown incomplete"}))
            path.write_text(json.dumps(dict(result=result, runs=[run])), encoding="utf-8")
    failure = tm.role_failure(*rcs, *paths)
    assert failure is None if want is None else failure.startswith(want)


def test_the_pace_ignores_the_teardown_after_the_last_step():
    """12-22 tip review: 30 Hz for 300 s then 21 s of shutdown read 28.03 steps/s and FAIL."""
    progress = []
    for second in range(1, 301):
        tm.note_progress(progress, second * 30, float(second))
    for second in range(301, 322):
        tm.note_progress(progress, 9000, float(second))
    tm.note_progress(progress, 0, 400.0)
    assert tm.pace(progress) == dict(rate=30.0, trace_seconds=299.0)
    assert tm.pace([(30, 1.0)]) == {}

"""saveload_roundtrip: the analysis that compares the simulation after a quickload with the one after the quicksave."""
import json
import hashlib
import os
import sys
from pathlib import Path

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import saveload_roundtrip as rt  # noqa: E402


def test_archived_legacy_fixture_bytes_match_manifest():
    from pathlib import Path
    folder = Path(rt.ROOT) / "tests/fixtures/saves"
    manifest = json.loads((folder / "manifest.json").read_text())
    assert manifest["$schema"] == "save-fixture-manifest-v1"
    for entry in manifest["fixtures"]:
        data = (folder / entry["file"]).read_bytes()
        assert len(data) == entry["bytes"]
        assert hashlib.sha256(data).hexdigest() == entry["sha256"]


def test_selftest_passes():
    assert rt.selftest() == 0


def test_brn1_resave_identity_requires_both_sections_and_equal_payload(tmp_path):
    tag = int.from_bytes(b"BRN1", "little")

    def save(name, payload):
        sections = [] if payload is None else [(tag, 1, 0, payload)]
        path = str(tmp_path / name)
        rt.si.scs.write(path, [(4, rt.si.encode_sections(sections))], False)
        return path

    first = save("first.ims", b"tick,vars,runtime,queue")
    assert rt.brain_resave_verdict(first, save("same.ims", b"tick,vars,runtime,queue"))[0]
    assert not rt.brain_resave_verdict(first, save("changed.ims", b"tick,vars,runtime,OTHER"))[0]
    assert not rt.brain_resave_verdict(first, save("missing.ims", None))[0]
    assert not rt.brain_resave_verdict(first, first, rc=3)[0]


def test_restore_ignores_cosmetic_rng_and_detects_animation_rng_drift():
    pre = [f"[SIMID v1] simframe={i} t={i / 30:.3f} n=1 graded=a visual=b strict=c nobj=1 objects=d nabl=0 abl=e rng={i}/2/3 animrng={i}"
           for i in range(50)]
    post = [f"[SIMID v1] simframe={50 + i} t={(20 + i) / 30:.3f} n=1 graded=a visual=b strict=c nobj=1 objects=d nabl=0 abl=e rng={20+i}/200/300 animrng={20+i}"
            for i in range(20)]
    assert rt.analyze(pre + post, frames_needed=10)[0]
    post[0] = post[0].replace("animrng=20", "animrng=21")
    assert not rt.analyze(pre + post, frames_needed=10)[0]


def test_mover_detail_is_reported_for_the_first_divergent_frame():
    pre = [f"[SIMID v1] simframe={i} t={i / 30:.3f} n=1 graded=a{i} visual=v strict=5 nobj=1 objects=d nabl=0 abl=e rng=1/2/3 animrng=0" for i in range(50)]
    pre.insert(21, "[SIMID v1 mover] simframe=20 id=7 gesture=1 pstep=0/3")  # detail follows its frame line and is keyed by frame index
    post = [f"[SIMID v1] simframe={50 + i} t={(20 + i) / 30:.3f} n=1 graded={'a%d' % (20 + i) if i else 'BAD'} visual=v strict=5 nobj=1 objects=d nabl=0 abl=e rng=1/2/3 animrng=0" for i in range(20)]
    post.insert(1, "[SIMID v1 mover] simframe=50 id=7 gesture=0 pstep=0/3")
    ok, rep = rt.analyze(pre + post, frames_needed=10)
    text = "\n".join(rep)
    assert not ok and "DIVERGE 0 frame" in text and "id 7" in text and "gesture=0" in text


def test_a_save_that_differs_names_its_packet_and_offset(tmp_path):
    pk = [(0, b"ver\0"), (4, b"a" * 64), (4, b"b" * 64)]
    other = [(0, b"ver\0"), (4, b"a" * 64), (4, b"b" * 10 + b"X" + b"b" * 53)]
    for name, p in (("a.ims", pk), ("b.ims", other)):
        rt.si.scs.write(str(tmp_path / name), p, False)
    ok, rep = rt.resave_verdict(str(tmp_path / "a.ims"), str(tmp_path / "b.ims"))
    assert not ok and "packet 2" in " ".join(rep) and "offset 10" in " ".join(rep)


def test_planted_save_is_judged_against_the_noise_mask_across_builds(tmp_path):
    """resave --plant --mask: a planted save comes from another exe, so run and build ranges both apply; a byte outside them fails."""
    mask = str(tmp_path / "mask.json")
    (tmp_path / "mask.json").write_text('{"classes":{"MechWarriorData":{"run":[[10100,10100]],"build":[[2200,2200]]}}}')
    size = 19864                                                  # MechWarriorData

    def save(name, offset=None):
        record = bytearray(size)
        if offset is not None:
            record[offset] = 1
        path = str(tmp_path / name)
        rt.si.scs.write(path, [(0, b"ver\0"), (4, bytes(record))], False)
        return path

    base = save("base.ims")
    ok, _ = rt.masked_resave_verdict(base, save("same.ims"), mask)
    assert ok
    ok, _ = rt.masked_resave_verdict(base, save("run.ims", 10100), mask)                  # a MovePath step-list byte: run-to-run noise
    assert ok
    ok, _ = rt.masked_resave_verdict(base, save("build.ims", 2200), mask)                 # inside a TacticalOrder block: cross-build noise
    assert ok
    ok, rep = rt.masked_resave_verdict(base, save("text.ims", 5), mask)                   # a pilot string byte is never masked
    assert not ok and "outside the mask" in " ".join(rep)


def test_first_save_only_records_a_masked_baseline_although_the_resave_leaves_the_mask(tmp_path, monkeypatch, capsys):
    """The quickload is lossy, so a re-save never stays inside the mask; --first-save-only keeps the masked first-save digest recordable and checkable."""
    mask = str(tmp_path / "mask.json")
    (tmp_path / "mask.json").write_text('{"classes":{"MechWarriorData":{"run":[[10100,10100]],"build":[]}}}')

    def save(name, offset=None):
        record = bytearray(19864)                                     # MechWarriorData
        if offset is not None:
            record[offset] = 1
        path = str(tmp_path / name)
        rt.si.scs.write(path, [(0, b"ver\0"), (4, bytes(record))], False)
        return path

    first, noisy_first, resave = save("a.ims"), save("b.ims", 10100), save("c.ims", 5)    # 10100 is masked run noise; 5 is a pilot string byte, never masked
    monkeypatch.setattr(rt, "BASELINE_DIR", str(tmp_path / "baselines"))
    monkeypatch.setattr(rt, "ROOT", str(tmp_path))                  # the tool prints the baseline path relative to the repo root
    # This synthetic save fixture has no real install; never read the owner's default install.
    monkeypatch.setattr(rt.sd, "data_fingerprint", lambda *a, **k: {"digest": "fixture", "problems": []})
    monkeypatch.setattr(rt, "run_fixture", lambda *a, **k: (str(tmp_path), first, resave, {"sha": "x", "dirty": 0}, 0))

    def main(*extra):
        return rt.main(["baseline", "--mission", "m", "--mask", mask, *extra])

    assert main() == 1                                                # the re-save gate: refused
    assert main("--first-save-only") == 0                             # recorded
    assert json.load(open(rt.baseline_path("m")))["judged"] == "first-save-only"   # permits recording the known loss
    monkeypatch.setattr(rt, "run_fixture", lambda *a, **k: (str(tmp_path), noisy_first, resave, {"sha": "x", "dirty": 0}, 0))
    assert rt.main(["check", "--mission", "m", "--mask", mask, "--first-save-only"]) == 0     # run-to-run noise in a masked byte does not fail the check
    assert "re-save judged:" in capsys.readouterr().out                  # the recorded reload loss is checked too
    monkeypatch.setattr(rt, "run_fixture", lambda *a, **k: (str(tmp_path), save("d.ims", 5), resave, {"sha": "x", "dirty": 0}, 0))
    assert rt.main(["check", "--mission", "m", "--mask", mask, "--first-save-only"]) == 1     # a changed pilot string byte does
    capsys.readouterr()


def test_check_refuses_a_run_taken_at_other_frames_than_the_baseline(tmp_path):
    """A check run at the CLI default frames against a baseline recorded at other frames fails loudly instead of comparing two scenario moments."""
    path = str(tmp_path / "a.ims")
    rt.si.scs.write(path, [(0, b"ver\0"), (4, bytes(64))], False)
    fp = {"sha": "x", "dirty": 0}
    ok, lines = rt.check_baseline_record(rt.baseline_record("m", 1300, 1400, path, path, fp), rt.baseline_record("m", 1000, 1100, path, path, fp))
    assert not ok and "--save-at 1300 --load-at 1400" in lines[0]
    assert rt.check_baseline_record(rt.baseline_record("m", 1300, 1400, path, path, fp), rt.baseline_record("m", 1300, 1400, path, path, fp))[0]


def test_a_baseline_without_frames_is_refused_by_name():
    """A baseline that lacks its frames names the missing key and asks for a re-record, instead of quoting 'None' as a frame."""
    args = type("Args", (), {"save_at": None, "load_at": None})()
    refusal = rt.frames_from_baseline(args, {"load_at": 1100})
    assert refusal and "no save_at" in refusal and "--baseline" in refusal


def _save(path, size=64):
    rt.si.scs.write(str(path), [(0, b"ver\0"), (4, bytes(size))], False)
    return str(path)


def test_plant_with_a_quicksave_frame_is_refused_before_the_run(monkeypatch, capsys):
    """WHY: the quickload fixture only fires after the quicksave unless --save-at 0, so a plant with a later --save-at was never loaded and the
    tool reported the run's own stale save as the planted one. The refusal must name the fix and must not spend a run."""
    def no_run(*a, **k):
        raise AssertionError("no run may start")
    monkeypatch.setattr(rt, "run_fixture", no_run)
    for frames in (["--save-at", "1000000"], []):                   # an explicit late frame and the default quicksave frame
        assert rt.main(["resave", "--mission", "m", "--plant", "planted.ims", *frames]) == 1
        out = capsys.readouterr().out
        assert "--save-at 0" in out and "--load-at" in out
        assert out.strip().splitlines()[1:2] and len(out.strip().splitlines()) == 2      # the FAIL header plus one refusal line


def test_a_missing_resave_is_a_fail(tmp_path, monkeypatch, capsys):
    """WHY: the quickload crashed and wrote no re-save, so the tool compared nothing and still printed PASS."""
    first = _save(tmp_path / "a.ims")
    monkeypatch.setattr(rt, "run_fixture", lambda *a, **k: (str(tmp_path), first, None, {"sha": "x", "dirty": 0}, 0))
    assert rt.main(["resave", "--mission", "m"]) == 1
    out = capsys.readouterr().out
    assert "resave: FAIL" in out and "no re-save was written" in out


def test_an_empty_resave_is_a_fail(tmp_path, monkeypatch, capsys):
    first = _save(tmp_path / "a.ims")
    empty = str(tmp_path / "empty.ims")
    open(empty, "wb").close()
    monkeypatch.setattr(rt, "run_fixture", lambda *a, **k: (str(tmp_path), first, empty, {"sha": "x", "dirty": 0}, 0))
    assert rt.main(["resave", "--mission", "m"]) == 1
    out = capsys.readouterr().out
    assert "resave: FAIL" in out and "empty" in out


def test_a_crashed_child_is_a_fail_even_with_two_saves(tmp_path, monkeypatch, capsys):
    """WHY: a non-zero run_smoke exit means the quickload did not complete; identical files cannot make that a pass."""
    first, second = _save(tmp_path / "a.ims"), _save(tmp_path / "b.ims")
    monkeypatch.setattr(rt, "run_fixture", lambda *a, **k: (str(tmp_path), first, second, {"sha": "x", "dirty": 0}, 3))
    assert rt.main(["resave", "--mission", "m"]) == 1
    out = capsys.readouterr().out
    assert "resave: FAIL" in out and "exited 3" in out


def test_a_positive_round_trip_passes(tmp_path, monkeypatch, capsys):
    first, second = _save(tmp_path / "a.ims"), _save(tmp_path / "b.ims")
    monkeypatch.setattr(rt, "run_fixture", lambda *a, **k: (str(tmp_path), first, second, {"sha": "x", "dirty": 0}, 0))
    assert rt.main(["resave", "--mission", "m"]) == 0
    assert "resave: PASS" in capsys.readouterr().out


def test_nightly_proposes_only_identical_successful_saves(tmp_path, monkeypatch, capsys):
    monkeypatch.setenv("MC2_GATE_NIGHTLY", "1")
    monkeypatch.setattr(rt, "ROOT", str(tmp_path))
    monkeypatch.setattr(rt, "BASELINE_DIR", str(tmp_path))
    first, second = _save(tmp_path / "a.ims"), _save(tmp_path / "b.ims")
    fp = {"sha": "x", "dirty": 0}
    record = rt.baseline_record("m", 10, 20, first, second, fp)
    record["overall"] = "stale"
    path = tmp_path / "m.json"
    path.write_text(json.dumps(record))
    monkeypatch.setattr(rt.sd, "data_fingerprint", lambda *a, **k: {"digest": "fixture", "problems": []})
    monkeypatch.setattr(rt, "run_fixture", lambda *a, **k: (str(tmp_path), first, second, fp, 3))
    assert rt.main(["check", "--mission", "m"]) == 1
    assert json.loads(path.read_text())["overall"] == "stale"
    monkeypatch.setattr(rt, "run_fixture", lambda *a, **k: (str(tmp_path), first, second, fp, 0))
    assert rt.main(["check", "--mission", "m"]) == 1
    assert json.loads(path.read_text())["overall"] == "stale"
    assert json.loads((tmp_path / "proposed-pins/m.json").read_text())["overall"] != "stale"
    assert "REPIN_PROPOSED" in capsys.readouterr().out


def test_check_fails_when_the_run_has_no_resave_even_under_first_save_only(tmp_path, monkeypatch, capsys):
    """WHY: --first-save-only waives the lossy re-save's content, never its existence: with no re-save the check compared nothing."""
    first, resave = _save(tmp_path / "a.ims"), _save(tmp_path / "b.ims")
    monkeypatch.setattr(rt, "BASELINE_DIR", str(tmp_path / "baselines"))
    monkeypatch.setattr(rt, "ROOT", str(tmp_path))
    monkeypatch.setattr(rt.sd, "data_fingerprint", lambda *a, **k: {"digest": "fixture", "problems": []})
    monkeypatch.setattr(rt, "run_fixture", lambda *a, **k: (str(tmp_path), first, resave, {"sha": "x", "dirty": 0}, 0))
    assert rt.main(["baseline", "--mission", "m", "--first-save-only"]) == 0
    monkeypatch.setattr(rt, "run_fixture", lambda *a, **k: (str(tmp_path), first, None, {"sha": "x", "dirty": 0}, 0))
    assert rt.main(["check", "--mission", "m", "--first-save-only"]) == 1
    out = capsys.readouterr().out
    assert "check: FAIL" in out and "no re-save" in out


def test_a_baseline_without_runs_cannot_pass_a_check(tmp_path):
    """A baseline or run with no packets must not compare equal by zip() over nothing."""
    path = _save(tmp_path / "a.ims")
    fp = {"sha": "x", "dirty": 0}
    rec = rt.baseline_record("m", 10, 20, path, path, fp)
    ok, lines = rt.check_baseline_record(dict(rec, runs=[], overall="x"), rec)
    assert not ok and "no packets" in " ".join(lines)
    ok, lines = rt.check_baseline_record(rec, dict(rec, runs=[], packets=0))
    assert not ok and "no packets" in " ".join(lines)


def test_default_run_has_at_least_300_frames_between_save_and_load():
    assert int(rt.LOAD_AT) - int(rt.SAVE_AT) >= 300


def test_run_retains_failed_smoke_evidence_and_limits_liveness_fixture(tmp_path, monkeypatch):
    import subprocess
    artifact = tmp_path / "tests/smoke/artifacts/2026-fixture"
    artifact.mkdir(parents=True)
    (artifact / "mc2_01.log").write_text("fixture did not load")
    monkeypatch.setattr(rt, "ROOT", str(tmp_path))
    save_dir = tmp_path / "savegame"
    save_dir.mkdir()
    observed = []
    commands = []
    def smoke(*args, **kwargs):
        observed.append(kwargs["env"])
        commands.append(args[0])
        # A newer foreign run must never replace this invocation's evidence.
        other = artifact.with_name("2099-foreign")
        other.mkdir(exist_ok=True)
        (other / "mc2_01.log").write_text("foreign green run")
        return subprocess.CompletedProcess(args, 1, f"[runner] artifacts: {artifact}\nfailed gate")
    monkeypatch.setattr(rt, "run_streaming", smoke)
    for duration in (20, 120):
        dest = tmp_path / f"out-{duration}"
        ok, report = rt.run("mc2_01", 60, False, str(dest), "lane3", save_dir=str(save_dir),
                            headless=True, duration=duration)
        assert not ok and "failed gate" in report and any("no load found" in line for line in report)
        assert "MC2_FIXTURE_ORDER_LIVENESS" not in observed[-1]
        # A save deferred to tick 1449 needs load 1849 + a 60-tick observation.
        # More startup allowance must not buy extra post-load simulation ticks.
        assert int(commands[-1][commands[-1].index("--ticks") + 1]) == 2000
        assert (dest / "run/mc2_01.log").read_text() == "fixture did not load"


@pytest.mark.parametrize("line", ["[runner] VOID: the install changed while mc2_01 ran (mc2.exe); this run has no verdict, run it again",
                                  "REFUSED: not enough space on the disk: A:/ has 1.0 GB free, a game run needs 2 GB"])
def test_a_smoke_run_without_a_verdict_is_named_so_a_merge_blames_nobody(tmp_path, monkeypatch, capsys, line):
    import subprocess
    monkeypatch.syspath_prepend(os.path.join(os.path.dirname(os.path.abspath(rt.__file__)), "..", "scripts"))
    import merge_gate
    artifact = tmp_path / "art"
    artifact.mkdir()
    (artifact / "mc2_01.log").write_text("log")
    monkeypatch.setattr(rt, "run_streaming", lambda *a, **k: subprocess.CompletedProcess(a, 8, f"[runner] artifacts: {artifact}\n{line}\n"))
    *_, rc = rt.run_fixture("mc2_01", 10, 20, False, str(tmp_path / "out"), headless=True)
    ok, report = rt.resave_verdict("a.ims", "b.ims", rc)
    assert rc == 8 and not ok
    assert merge_gate.infra_status(1, capsys.readouterr().out + "\n".join(report))


def test_run_fixture_without_save_dir_uses_a_private_dir_under_out(tmp_path, monkeypatch):
    """No --save-dir: the engine still gets MC2_SAVE_DIR=<out>/savegame and the harness reads/deletes saves only there (never the owner's folder)."""
    import subprocess
    from pathlib import Path
    artifact = tmp_path / "art"
    artifact.mkdir()
    (artifact / "m.log").write_text("log")
    seen = {}
    def smoke(*args, **kwargs):
        seen["dir"] = kwargs["env"]["MC2_SAVE_DIR"]
        (Path(seen["dir"]) / "testgame.ims").write_bytes(b"save")
        return subprocess.CompletedProcess(args, 0, f"[runner] artifacts: {artifact}\n")
    monkeypatch.setattr(rt, "run_streaming", smoke)
    out = tmp_path / "out"
    _, first, _, _, _ = rt.run_fixture("m", 10, 20, False, str(out), headless=True)
    assert seen["dir"] == str(out / "savegame") and Path(first).read_bytes() == b"save"
    assert seen["dir"] != os.path.join(os.path.expanduser("~"), ".mechcommander2", "savegame")


def test_run_streaming_forwards_the_real_lease_wait_line_before_the_child_exits(tmp_path, capsys):
    """The real countdown format ([wait] host game lease: ...) reaches our stdout while the child still runs, and stays in the captured output."""
    import threading
    import time
    sys.path.insert(0, os.path.join(os.path.dirname(HERE), "scripts"))
    from smoke_lib import bounded_wait
    line = bounded_wait.countdown_line("host game lease", "the host game lease is held by x", 590, 600)
    flag = tmp_path / "go"
    child = ("import time,pathlib\n"
             f"print({line!r}, flush=True)\n"
             f"p=pathlib.Path({str(flag)!r})\n"
             "t=time.time()\n"
             "while not p.exists() and time.time()-t<20: time.sleep(0.05)\n"
             "print('done')\n")
    result = {}
    worker = threading.Thread(target=lambda: result.setdefault("r", rt.run_streaming([sys.executable, "-c", child], timeout=30)))
    worker.start()
    got, end = "", time.time() + 15
    while time.time() < end and line not in got:
        got += capsys.readouterr().out
        time.sleep(0.05)
    assert line in got and worker.is_alive()
    flag.write_text("x")
    worker.join(20)
    assert line in result["r"].stdout and "done" in result["r"].stdout


def test_camera_pose_runs_saved_then_moved_and_compares_the_save_bytes(tmp_path, monkeypatch, capsys):
    """The camera-pose option: one run with nothing parked (the saved camera), one with MC2_CAMERA_PARK; identical save bytes are IDENTICAL."""
    envs, saves = [], {}

    def fake(mission, save_at, load_at, deploy, out, *a, **k):
        envs.append(k.get("extra_env"))
        saves[len(envs)] = _save(tmp_path / f"s{len(envs)}.ims")
        return out, saves[len(envs)], None, None, 0
    monkeypatch.setattr(rt, "run_fixture", fake)
    assert rt.main(["camera-pose", "--mission", "m", "--moved-pose", "1,2,3,4,5@300", "--out", str(tmp_path / "o")]) == 0
    assert envs == [{}, {"MC2_CAMERA_PARK": "1,2,3,4,5@300"}]
    assert "IDENTICAL" in capsys.readouterr().out


def test_camera_pose_reports_different_saves_and_failed_runs(tmp_path, monkeypatch, capsys):
    first, moved = _save(tmp_path / "x.ims", 64), _save(tmp_path / "y.ims", 96)
    ok, lines = rt.camera_pose_verdict(first, moved)
    assert not ok and lines
    assert not rt.camera_pose_verdict(first, None)[0]           # a missing save is never "identical"
    monkeypatch.setattr(rt, "run_fixture", lambda *a, **k: (str(tmp_path), first, None, None, 3))
    assert rt.main(["camera-pose", "--mission", "m", "--out", str(tmp_path / "o2")]) == 2


def test_unjudged_lossy_reload_fails_with_record_command():
    base = json.loads((Path(rt.BASELINE_DIR) / 'mc2_03.json').read_text())
    base.update(resave_matches_policy=False, resave_identical=False)
    base.pop('resave_runs', None)
    base.pop('resave_overall', None)
    ok, lines = rt.check_baseline_record(base, dict(base))
    assert not ok
    report = '\n'.join(lines)
    assert '--baseline --mission mc2_03' in report
    assert '--install <install>' in report and '--mask tools/save_noise_mask.json' in report


@pytest.mark.parametrize('exact', [False, True])
def test_recorded_reload_is_judged_and_repaired_loss_passes(exact):
    base = json.loads((Path(rt.BASELINE_DIR) / 'mc2_03.json').read_text())
    base.update(resave_matches_policy=False, resave_identical=False,
                resave_runs=base['runs'], resave_overall='known-loss')
    cur = dict(base)
    if exact:
        cur.update(resave_matches_policy=True, resave_identical=True, resave_overall=base['overall'])
    ok, lines = rt.check_baseline_record(base, cur)
    assert ok, lines
    report = '\n'.join(lines)
    assert report.count('re-save judged:') == 1
    assert 'not part of the verdict' not in report
    assert 'new load loss' not in report
    if exact:
        assert '--baseline --mission mc2_03' in report


def test_policy_matching_reload_reports_a_judged_verdict(tmp_path):
    first = _save(tmp_path / 'first.ims')
    base = rt.baseline_record('m', 10, 20, first, first, {'sha': 'fixture'})
    ok, lines = rt.check_baseline_record(base, dict(base))
    assert ok
    assert lines.count("re-save judged: matches the save's comparison policy") == 1
    assert 'not part of the verdict' not in '\n'.join(lines)


@pytest.mark.parametrize('platform,launcher,headless', [
    ('win32', 'py -3', False), ('linux', 'python3', True),
])
def test_unjudged_reload_record_command_matches_platform(tmp_path, monkeypatch, platform, launcher, headless):
    first = _save(tmp_path / 'first.ims')
    base = rt.baseline_record('mc2_03', 10, 20, first, first, {'sha': 'fixture'})
    base.update(resave_matches_policy=False, resave_identical=False)
    base.pop('resave_runs')
    base.pop('resave_overall')
    monkeypatch.setattr(rt.sys, 'platform', platform)
    ok, lines = rt.check_baseline_record(base, dict(base))
    assert not ok
    report = '\n'.join(lines)
    assert f'{launcher} tools/saveload_roundtrip.py --baseline --mission mc2_03 --install <install>' in report
    assert '--mask tools/save_noise_mask.json --first-save-only' in report
    assert ('--headless' in report) == headless


@pytest.mark.parametrize('baseline_reload', ['unjudged', 'lossy', 'exact'])
@pytest.mark.parametrize('drift', ['text', 'binary'])
def test_reload_failure_diffs_quicksave_against_resave(tmp_path, monkeypatch, capsys, baseline_reload, drift):
    def save(name, angle, binary=b'\x00\x01' * 32):
        path = str(tmp_path / name)
        rt.si.scs.write(path, [(0, b'ver\0'), (4, f'[Camera]\nProjectionAngle = {angle}\n'.encode()),
                               (4, binary)], False)
        return path

    mask = tmp_path / 'mask.json'
    mask.write_text('{"classes":{}}')
    first = save('first.ims', 35)
    pinned_resave = first if baseline_reload == 'exact' else save('pinned-resave.ims', 30)
    second = save('second.ims', 20) if drift == 'text' else save('second.ims', 35, b'\x00\x02' * 32)
    base = rt.baseline_record('m', 10, 20, first, pinned_resave, {'sha': 'fixture'}, str(mask), True)
    if baseline_reload == 'unjudged':
        base.pop('resave_runs')
        base.pop('resave_overall')
    monkeypatch.setattr(rt, 'ROOT', str(tmp_path))
    monkeypatch.setattr(rt, 'baseline_dir', lambda: str(tmp_path))
    Path(rt.baseline_path('m')).write_text(json.dumps(base))
    # Reload diagnostics use this run's saves, even when the text reference is absent.
    if baseline_reload == 'lossy':
        Path(rt.text_ref_path('m')).write_text(rt.decoded_text(first))
    monkeypatch.setattr(rt.sd, 'data_fingerprint', lambda *a, **k: {'digest': 'fixture', 'problems': []})
    monkeypatch.setattr(rt, 'run_fixture', lambda *a, **k: (str(tmp_path), first, second, {'sha': 'fixture'}, 0))
    monkeypatch.delenv('MC2_GATE_NIGHTLY', raising=False)
    assert rt.main(['check', '--mission', 'm', '--mask', str(mask), '--first-save-only']) == 1
    report = capsys.readouterr().out
    assert 'FIT text diff from quicksave to re-save:' in report
    assert 'stored reference' not in report and 'no stored text reference' not in report
    if drift == 'text':
        assert '--- quicksave\n+++ re-save' in report
        assert '-ProjectionAngle = 35' in report and '+ProjectionAngle = 20' in report
        assert 'drift is in binary packets' not in report
    else:
        assert 'decoded FIT text identical between quicksave and re-save (drift is in binary packets)' in report


@pytest.mark.parametrize('overall_only', [False, True])
def test_first_save_failure_still_diffs_stored_reference(tmp_path, monkeypatch, capsys, overall_only):
    def save(name, angle):
        path = str(tmp_path / name)
        rt.si.scs.write(path, [(0, b'ver\0'), (4, f'[Camera]\nProjectionAngle = {angle}\n'.encode())], False)
        return path

    pinned, first, second = save('pinned.ims', 35), save('first.ims', 40), save('second.ims', 20)
    base = rt.baseline_record('m', 10, 20, first if overall_only else pinned, pinned, {'sha': 'fixture'})
    if overall_only:
        base['overall'] = 'stale'
    monkeypatch.setattr(rt, 'ROOT', str(tmp_path))
    monkeypatch.setattr(rt, 'baseline_dir', lambda: str(tmp_path))
    Path(rt.baseline_path('m')).write_text(json.dumps(base))
    Path(rt.text_ref_path('m')).write_text(rt.decoded_text(pinned))
    monkeypatch.setattr(rt.sd, 'data_fingerprint', lambda *a, **k: {'digest': 'fixture', 'problems': []})
    monkeypatch.setattr(rt, 'run_fixture', lambda *a, **k: (str(tmp_path), first, second, {'sha': 'fixture'}, 0))
    monkeypatch.delenv('MC2_GATE_NIGHTLY', raising=False)
    assert rt.main(['check', '--mission', 'm']) == 1
    report = capsys.readouterr().out
    assert 'FIT text diff against the stored reference:' in report
    assert '--- pinned\n+++ this run' in report
    assert '-ProjectionAngle = 35' in report and '+ProjectionAngle = 40' in report
    assert 'FIT text diff from quicksave to re-save:' not in report


HANG = "main-thread hang watchdog: frame counter stalled > 12 s outside loading"


@pytest.mark.parametrize("change,want", [
    ({}, 0), ({"digest": 9}, 1), ({"reason": "EXCEPTION_ACCESS_VIOLATION"}, 1), ({"extra": "EXCEPTION_ACCESS_VIOLATION"}, 1), ({"exit_code": 3}, 1),
    ({"exit_code": None}, 1), ({"summary": ""}, 1), ({"buckets": ["crash_bundle", "timeout"]}, 1), ({"run_failures": ["x"]}, 1), ({"rc": 3}, 1),
    ({"resave": False}, 1), ({"cmd": "baseline"}, 1), ({"cmd": "resave"}, 1)], ids=str)
def test_a_slow_game_that_ran_on_is_judged_by_its_saves_and_nothing_else_is_excused(tmp_path, monkeypatch, capsys, change, want):
    """merge-1223-121700: the hang watchdog dumped a slow game; its saves were those of the rerun, but nobody compared them."""
    monkeypatch.syspath_prepend(os.path.join(rt.ROOT, "scripts"))
    import merge_gate
    first, second = _save(tmp_path / "a.ims"), _save(tmp_path / "b.ims")
    fp = {"sha": "x", "dirty": 0}
    monkeypatch.setattr(rt, "BASELINE_DIR", str(tmp_path))
    monkeypatch.setattr(rt.sd, "data_fingerprint", lambda *a, **k: {"digest": "fixture", "problems": []})
    record = rt.baseline_record("m", 10, 20, first, second, fp)
    if "digest" in change:
        record["overall"] = "another"
    path = Path(rt.baseline_path("m"))
    path.parent.mkdir(exist_ok=True)
    path.write_text(json.dumps(record))
    bundles = []
    for i, reason in enumerate([change.get("reason", HANG)] + ([change["extra"]] if "extra" in change else [])):
        bundle = tmp_path / "crashes" / f"crash_{i}"
        bundle.mkdir(parents=True)
        (bundle / "crash.txt").write_text(f"Reason: {reason}\n")
        (bundle / "minidump.dmp").touch()
        bundles.append((str(bundle), reason))
    run = tmp_path / "run"
    run.mkdir()
    (run / "m.log").write_text(change.get("summary", "[SMOKE v1] event=summary result=pass duration_actual_ms=1 frames=2"))
    row = {"stem": "m", "buckets": change.get("buckets", ["crash_bundle"] * len(bundles)), "exit_code": change.get("exit_code", 0),
           "details": ["[advisory] 3 gpu_spike marker line(s)"] + [f"{b} ({r})" for b, r in bundles]}
    (run / "report.json").write_text(json.dumps({"run_failures": change.get("run_failures", []), "fingerprint": {"hard_fail": False}, "rows": [row]}))
    monkeypatch.setattr(rt, "run_fixture", lambda *a, **k: (str(tmp_path), first, second if change.get("resave", True) else None, fp, change.get("rc", 1)))
    before = path.read_text()
    assert rt.main([change.get("cmd", "check"), "--mission", "m"]) == want
    out = capsys.readouterr().out
    status, left = merge_gate.load_timing_status("saveload-m", "FAIL (1)" if want else "PASS", out, bundles)
    assert merge_gate.stage_passed(status) is (not want) and ("load-timing WARN" in status) is (not want) and bool(left) is bool(want)
    assert path.read_text() == before

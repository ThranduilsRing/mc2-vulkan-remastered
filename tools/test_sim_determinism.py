"""sim_determinism: the comparator that proves two runs (or two commits) agree on the simulation."""
import os
from io import StringIO
from pathlib import Path
import shutil
import sys
import tempfile
from types import SimpleNamespace
import uuid

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import sim_determinism as sd  # noqa: E402


@pytest.fixture(autouse=True)
def _no_owner_root(monkeypatch):
    """These CLI tests stub the runner and use owner-style install paths; the owner-install refusal has its own tests."""
    monkeypatch.setattr(sd, "OWNER_INSTALL_ROOT", "Z:/no-owner-root/")
    for key in list(os.environ):
        if key.upper().startswith("MC2_"):
            monkeypatch.delenv(key)


def test_selftest_passes():
    assert sd.selftest() == 0


@pytest.mark.parametrize("name", ["mc2_01_ai.fit", "mc2_01_specials.fit", "mc2_01_specials_eject.fit"])
def test_overlay_pin_refuses_brain_fixtures_in_base_install(tmp_path, monkeypatch, name):
    missions = tmp_path / "data/missions"
    missions.mkdir(parents=True)
    (missions / name).write_text("fixture")
    manifest = tmp_path / "overlay.json"
    manifest.write_text("previous pin")
    monkeypatch.setattr(sd, "OVERLAY_MANIFEST", str(manifest))
    assert sd.main(["write-overlay", "--install", str(tmp_path)]) == 1
    assert manifest.read_text() == "previous pin"


def test_baseline_is_shared_across_hosts(monkeypatch):
    monkeypatch.setattr(sd.sys, "platform", "win32")
    windows = sd.baseline_path("mc2_10")
    monkeypatch.setattr(sd.sys, "platform", "linux")
    assert sd.baseline_path("mc2_10") == windows
    assert windows == os.path.join(sd.BASELINE_DIR, "mc2_10.json")


def test_logparse_and_the_tool_agree_on_the_chain():
    sys.path.insert(0, os.path.join(HERE, ".."))
    from scripts.smoke_lib.logparse import parse_log
    lines = [f"{sd.PREFIX}{i} t=0.0 n=1 graded=a visual=b strict=c rng=1/2/3" for i in range(50)]
    s = parse_log("\n".join(["noise"] + lines + ["[HEARTBEAT] frames=1"]) + "\n")
    assert s.simid_frames == 50 and s.simid_chain == sd.full_chain(lines)
    assert s.simid_chain != sd.chain(lines)


def test_a_log_without_simid_has_no_chain():
    sys.path.insert(0, os.path.join(HERE, ".."))
    from scripts.smoke_lib.logparse import parse_log
    s = parse_log("[HEARTBEAT] frames=1\n")
    assert s.simid_frames == 0 and s.simid_chain is None


def test_nightly_drift_proposes_pin_without_accepting_it(tmp_path, monkeypatch, capsys):
    monkeypatch.setenv("MC2_GATE_NIGHTLY", "1")
    pin = tmp_path / "m.json"
    pin.write_text('{"frames": 1}')
    monkeypatch.setattr(sd, "baseline_path", lambda mission: str(pin))
    monkeypatch.setattr(sd, "_load_env", lambda path: {})
    monkeypatch.setattr(sd, "run_mission", lambda *a, **k: ["a", "b"])
    monkeypatch.setattr(sd, "load_simid", lambda log: [sd.PREFIX + "1 n=1 graded=a visual=b strict=c nobj=1 objects=d nabl=1 abl=e rng=1/2/3"])
    monkeypatch.setattr(sd, "_seed", lambda log: "seed")
    monkeypatch.setattr(sd, "_build_sha", lambda log: "sha")
    monkeypatch.setattr(sd, "data_fingerprint", lambda path: {"digest": "fixture", "problems": []})
    monkeypatch.setattr(sd, "check_baseline", lambda *a: (False, "drift"))
    assert sd.main(["check", "m", "--out", str(tmp_path / "run"), "--min-frames", "1"]) == 1
    assert pin.read_text() == '{"frames": 1}'
    assert (tmp_path / "run/proposed-pins/m.json").is_file()
    assert "REPIN_PROPOSED" in capsys.readouterr().out


def test_glued_simid_records_are_not_dropped(monkeypatch):
    from scripts.smoke_lib.logparse import parse_log
    import saveload_roundtrip as rt

    frames = [f"{sd.PREFIX}{i} t=0.0 n=1 graded=a visual=b strict=c animrng=1" for i in range(2)]
    detail = "[SIMID v1 mover] simframe=1 id=7 gesture=1 pstep=0/3"
    clean = frames + [detail]
    glued = "PAUSEtxmmgr: Bad texture handle!" + "".join(clean) + "\n"
    monkeypatch.setattr(sd, "open", lambda *a, **k: StringIO(glued), raising=False)
    assert sd.load_simid("unused.log") == frames
    summary = parse_log(glued)
    assert summary.simid_frames == len(frames) and summary.simid_chain == sd.chain(frames)
    assert rt.parse([glued]) == rt.parse(clean)


@pytest.mark.parametrize("command", ["check", "run", "pairs-until-fail"])
@pytest.mark.parametrize("install", [None, "lane3", "A:/Games/mc2-opengl/mc2-win64-lane3", "custom-install"])
def test_cli_selects_install_for_runner_and_fingerprint(monkeypatch, tmp_path, command, install):
    expected = sd.resolve_install(install) if install else sd.INSTALL_DIR
    launched, fingerprints, baselines, deployed = [], [], [], []
    monkeypatch.setattr(sd, "run_mission", lambda *args, **kwargs: launched.append(kwargs["install"]) or ["a", "b"])
    monkeypatch.setattr(sd, "pairs_until_fail", lambda *args, **kwargs: launched.append(kwargs["install"]) or 0)
    monkeypatch.setattr(sd, "build_and_deploy", lambda path: deployed.append(path))
    monkeypatch.setattr(sd, "load_simid", lambda log: [sd.PREFIX + "1 n=1 graded=a visual=b strict=c nobj=1 objects=d nabl=1 abl=e rng=1/2/3"])
    pin = tmp_path / "baseline.json"
    pin.write_text('{"frames": 1}')
    monkeypatch.setattr(sd, "baseline_path", lambda mission: str(pin))
    monkeypatch.setattr(sd, "_load_env", lambda path: {})
    monkeypatch.setattr(sd, "_seed", lambda log: "seed")
    monkeypatch.setattr(sd, "data_fingerprint", lambda path: fingerprints.append(path) or {"digest": path})
    monkeypatch.setattr(sd, "check_baseline", lambda a, base, seed, fp: baselines.append(fp) or (True, "match"))
    argv = [command, "--out", str(tmp_path / "out"), "--min-frames", "1"]  # not the cwd: it left unused/result.json in the repo
    if command == "pairs-until-fail":
        argv += ["--mission", "mc2_03", "--max", "1"]
    else:
        argv += ["mc2_03", "--deploy"]
        if command == "run":
            argv += ["--baseline"]
    if install:
        argv += ["--install", install]
    assert sd.main(argv) == 0
    assert launched == [expected]
    assert deployed == ([] if command == "pairs-until-fail" else [expected])
    assert fingerprints == ([] if command == "pairs-until-fail" else [expected])
    assert baselines == ([] if command == "pairs-until-fail" else [{"digest": expected}] * 2)  # both streams are pinned


@pytest.mark.parametrize("install,target", [
    (sd.INSTALL_DIR, ["--deploy", "0.4"]),
    ("lane3", ["--deploy", "lane3"]),
    ("A:/Games/mc2-opengl/mc2-win64-lane3", ["--deploy", "lane3"]),
    ("custom-install", ["--exe", os.path.join(sd.resolve_install("custom-install"), "mc2.exe" if os.name == "nt" else "mc2")]),
])
def test_runner_passes_selected_install_to_both_mocked_launches(monkeypatch, install, target):
    commands = []
    monkeypatch.setattr(sd.subprocess, "run", lambda cmd, **kwargs: commands.append(cmd) or
                        SimpleNamespace(returncode=0, stdout=f"[runner] artifacts: {HERE}"))
    copied = []
    monkeypatch.setattr(sd.shutil, "copytree", lambda source, dest: copied.append(source))
    assert len(sd.run_mission("mc2_03", "20", "unused", install=install)) == 2
    assert len(commands) == 2
    assert copied == [HERE, HERE]
    for cmd in commands:
        assert cmd[-4:-2] == target  # the install selector sits before --keep-logs --sim-determinism
        assert cmd[-2:] == ["--keep-logs", "--sim-determinism"]


def test_selected_install_reaches_pair_loop(monkeypatch):
    launched = []
    monkeypatch.setattr(sd, "run_mission", lambda *args, **kwargs: launched.append(kwargs["install"]) or ["a", "b"])
    monkeypatch.setattr(sd, "load_simid", lambda log: [sd.PREFIX + "1 n=1 graded=a visual=b strict=c nobj=1 objects=d nabl=1 abl=e rng=1/2/3"])
    monkeypatch.setattr(sd, "host_load", lambda: {"cpu": 0, "procs": {}})
    out = Path(tempfile.gettempdir()) / f"simdet-pairs-{uuid.uuid4().hex}"
    out.mkdir()
    try:
        assert sd.pairs_until_fail("mc2_03", "20", str(out), 1, 1, install="lane3") == 0
    finally:
        shutil.rmtree(out)
    assert launched == ["lane3"]


def test_build_deploy_targets_selected_install(monkeypatch):
    commands = []
    monkeypatch.setattr(sd.subprocess, "run", lambda cmd, **kwargs: commands.append(cmd) or SimpleNamespace(returncode=0, stdout=""))
    sd.build_and_deploy("lane3")
    assert commands[1][2] == sd.resolve_install("lane3")


SMOKE_END = "[SMOKE v1] event=summary result=pass duration_actual_ms=20000.0 frames=600\n"   # GameOS/gameos/gos_smoke.cpp: the run ended on its own


def _detail_log(path, movers, frames=(1, 2, 3), tail="", end=SMOKE_END):
    """A DETAIL log: per frame the [SIMID v1] line, then one line per mover of `movers` = {id: anim} (or a callable frame -> that dict);
    then `end`, the line of a run that ended on its own, and `tail` (the stderr lines of a cut frame can come after the stdout summary)."""
    lines = []
    for frame in frames:
        rows = movers(frame) if callable(movers) else movers
        lines.append(f"[SIMID v1] simframe={frame} t={frame / 30:.3f} n={len(rows)} graded=0 visual=0 strict=0\n")
        lines += [f"[SIMID v1 mover] simframe={frame} id={i} vd=0 pos={i}.0000,2.0000,3.0000 rot=0.5000 hp=1.00000 gesture=1 anim={anim} "
                  "status=0 target=0 brain=0 mstate=0 pstep=0/3\n" for i, anim in rows.items()]
    path.write_text("".join(lines) + end + tail, encoding="utf-8")
    return str(path)


def _detail_diff(capsys, a, b):
    return sd.main(["detail-diff", a, b]), capsys.readouterr().out


def test_detail_diff_says_what_it_compared(tmp_path, capsys):
    a = _detail_log(tmp_path / "a.log", {7: 1, 8: 1})
    rc, out = _detail_diff(capsys, a, _detail_log(tmp_path / "b.log", {7: 1, 8: 2}))
    assert rc == 0 and "6 mover lines, 2 movers, simframe 1 to simframe 3" in out and "'count': 3" in out      # animation only
    moved = _detail_log(tmp_path / "c.log", {7: 1, 8: 1})
    text = Path(moved).read_text(encoding="utf-8")
    Path(moved).write_text(text.replace("simframe=2 id=8 vd=0 pos=8.0000", "simframe=2 id=8 vd=0 pos=9.0000"), encoding="utf-8")
    rc, out = _detail_diff(capsys, a, moved)
    assert rc == 1 and "'first': (2, 8)" in out


@pytest.mark.parametrize("other, words", [
    ({}, "no mover lines"), ({17: 1, 18: 1}, "no mover in common"), ({7: 1, 9: 1}, "2 mover(s) in one log only")])
def test_detail_diff_fails_when_it_compared_nothing_or_not_all(tmp_path, capsys, other, words):
    """954: two logs without a mover in common returned 0, which reads "only the animation changed"."""
    a, b = _detail_log(tmp_path / "a.log", {7: 1, 8: 1}), _detail_log(tmp_path / "b.log", other)
    for pair in ((a, b), (b, a)):
        rc, out = _detail_diff(capsys, *pair)
        assert rc == 2 and words in out and len(out.splitlines()) == 1


def test_detail_diff_fails_when_a_mover_leaves_one_log_early(tmp_path, capsys):
    a = _detail_log(tmp_path / "a.log", {7: 1, 8: 1}, range(1, 11))
    b = _detail_log(tmp_path / "b.log", lambda frame: {7: 1, 8: 1} if frame < 5 else {7: 1}, range(1, 11))
    rc, out = _detail_diff(capsys, a, b)
    assert rc == 2 and "1 mover(s) in one log only" in out and "simframe 5" in out
    c = _detail_log(tmp_path / "c.log", lambda frame: {7: 1, 8: 1} if frame < 5 else {}, range(1, 11))     # every mover gone, the run goes on
    assert _detail_diff(capsys, a, c)[0] == 2


def test_detail_diff_allows_a_run_that_ended_earlier_and_says_so(tmp_path, capsys):
    """A run ends on wall-clock time, in the middle of a frame or of a line: the frames that both logs hold in full are compared."""
    a = _detail_log(tmp_path / "a.log", {7: 1, 8: 1}, range(1, 11))
    cut = "[SIMID v1] simframe=6 t=0.200 n=2 graded=0 visual=0 strict=0\n[SIMID v1 mover] simframe=6 id=7 vd=0 pos=7.0"
    b = _detail_log(tmp_path / "b.log", {7: 1, 8: 1}, range(1, 6), tail=cut)
    rc, out = _detail_diff(capsys, a, b)
    assert rc == 0 and "10 mover lines, 2 movers, simframe 1 to simframe 5" in out and "end at simframe 10 and simframe 5" in out
    early = _detail_log(tmp_path / "e.log", {7: 1, 8: 1}, range(1, 5))   # 954 r4: a run that ended far earlier (killed, crashed) passed
    assert _detail_diff(capsys, a, early) == (2, "sim_determinism: detail-diff FAIL: the logs share 4 of 10 whole frames: one run ended or "
                                                  "started far from the other\n")
    only_a_part = _detail_log(tmp_path / "c.log", {}, (), tail=cut.replace("pos=7.0", "pos=7.0,2.0,3.0 rot=0.5 hp=1.0 gesture=1 anim=1 s=0 pstep=0/3\n"))
    assert _detail_diff(capsys, a, only_a_part) == (2, f"sim_determinism: detail-diff FAIL: {only_a_part} holds no whole frame\n")


DEVICE_LOST = "fatal backend exit 3: Vulkan device lost\n[CRASHBUNDLE] device_lost bundle=C:\\x\\crashes\\crash_1\n"


@pytest.mark.parametrize("frames_b, end_b, frames_a, end_a, words", [
    (range(1, 9), DEVICE_LOST, range(1, 11), SMOKE_END, "b.log announces a crash: Vulkan device lost"),   # past half the frames of a
    ((1,), DEVICE_LOST, (1,), DEVICE_LOST, "a.log announces a crash: Vulkan device lost"),   # both crashed after one frame
    (range(1, 9), "", range(1, 11), SMOKE_END, "b.log does not show its run ending on its own"),   # killed, or the log was cut
    (range(1, 9), "Unhandled exception 0xC0000005\n" + SMOKE_END, range(1, 9), SMOKE_END, "b.log announces a crash: Unhandled exception")])
def test_detail_diff_fails_on_a_run_that_crashed_or_did_not_end(tmp_path, capsys, frames_b, end_b, frames_a, end_a, words):
    """954 r4: the crash lines of a log were skipped, so a run that lost its device after 8 of 10 frames, or two runs that crashed after
    frame 1, passed with no difference."""
    a = _detail_log(tmp_path / "a.log", {7: 1, 8: 1}, frames_a, end=end_a)
    b = _detail_log(tmp_path / "b.log", {7: 1, 8: 1}, frames_b, end=end_b)
    rc, out = _detail_diff(capsys, a, b)
    assert rc == 2 and words in out and len(out.splitlines()) == 1


def test_detail_diff_takes_the_crash_record_of_an_earlier_session_for_no_crash(tmp_path, capsys):
    old = "[CRASHBUNDLE] Reason: unclean exit: session pid 3274 ended with no exit record bundle=C:\\x\\crashes\\crash_0\n"   # a harness-killed run before
    a = _detail_log(tmp_path / "a.log", {7: 1, 8: 1}, end=old + SMOKE_END)
    assert _detail_diff(capsys, a, _detail_log(tmp_path / "b.log", {7: 1, 8: 1}))[0] == 0
    ticks = "[SMOKE v1] event=tick_budget ticks=3\n"   # a headless run ends on its tick budget
    assert _detail_diff(capsys, _detail_log(tmp_path / "c.log", {7: 1, 8: 1}, end=ticks), a)[0] == 0


def test_detail_diff_fails_without_a_whole_frame_in_common(tmp_path, capsys):
    """954 r2: the records of a cut last frame were still compared, so two logs with no whole frame in common passed."""
    cut = "[SIMID v1] simframe=2 t=0.067 n=2 graded=0 visual=0 strict=0\n" + \
          "[SIMID v1 mover] simframe=2 id=7 vd=0 pos=7.0000,2.0000,3.0000 rot=0.5000 hp=1.00000 gesture=1 anim=1 status=0 pstep=0/3\n"
    a = _detail_log(tmp_path / "a.log", {7: 1, 8: 1}, (1,), tail=cut)
    b = _detail_log(tmp_path / "b.log", {7: 1, 8: 1}, (2, 3))
    for pair in ((a, b), (b, a)):
        assert _detail_diff(capsys, *pair) == (2, "sim_determinism: detail-diff FAIL: no whole frame in common\n")


def test_detail_diff_fails_when_an_inner_frame_lacks_a_mover_it_declares(tmp_path, capsys):
    """954 r2: only the last frame's count was checked; both logs leaving out the same mover inside the run passed."""
    a = _detail_log(tmp_path / "a.log", {7: 1, 8: 1}, range(1, 6))
    lines = [ln for ln in Path(a).read_text(encoding="utf-8").splitlines(True) if "simframe=3 id=8 " not in ln]
    Path(a).write_text("".join(lines), encoding="utf-8")
    b = tmp_path / "b.log"
    b.write_text("".join(lines), encoding="utf-8")
    rc, out = _detail_diff(capsys, a, str(b))
    assert rc == 2 and "1 frame(s) of" in out and "first at simframe 3" in out and len(out.splitlines()) == 1


@pytest.mark.parametrize("frames, words", [((1, 3), "1 frame(s) before it are missing"), ((1, 1, 2), "the frame comes twice")])
def test_detail_diff_fails_when_a_frame_is_missing_or_comes_twice(tmp_path, capsys, frames, words):
    """954 r3: both logs without frame 2 passed as "simframe 1-3"; a frame written twice kept only its last records, so a difference in
    the first went unseen."""
    a = _detail_log(tmp_path / "a.log", {7: 1, 8: 1}, frames)
    b = _detail_log(tmp_path / "b.log", {7: 1, 8: 1}, frames)
    Path(a).write_text(Path(a).read_text(encoding="utf-8").replace("id=7 vd=0 pos=7.0000", "id=7 vd=0 pos=9.0000", 1), encoding="utf-8")
    rc, out = _detail_diff(capsys, a, b)
    assert rc == 2 and words in out and len(out.splitlines()) == 1


def test_detail_diff_fails_when_a_mover_comes_twice_in_a_frame(tmp_path, capsys):
    a = _detail_log(tmp_path / "a.log", {7: 1, 8: 1})
    lines = Path(a).read_text(encoding="utf-8").splitlines(True)
    twice = next(i for i, ln in enumerate(lines) if "simframe=2 id=7 " in ln)
    Path(a).write_text("".join(lines[:twice] + [lines[twice].replace("pos=7.0000", "pos=9.0000")] + lines[twice:]), encoding="utf-8")
    rc, out = _detail_diff(capsys, a, _detail_log(tmp_path / "b.log", {7: 1, 8: 1}))
    assert rc == 2 and "mover 7 comes twice" in out and "simframe 2" in out


def test_detail_diff_compares_both_missions_of_a_log_that_starts_its_frames_again(tmp_path, capsys):
    first, second = _detail_log(tmp_path / "1.log", {7: 1, 8: 1}), _detail_log(tmp_path / "2.log", {7: 5, 8: 5}, (0, 1, 2))   # a mission starts at 0
    a, b = tmp_path / "a.log", tmp_path / "b.log"
    a.write_text(Path(first).read_text(encoding="utf-8") + Path(second).read_text(encoding="utf-8"), encoding="utf-8")
    b.write_text(a.read_text(encoding="utf-8").replace("pos=8.0000", "pos=9.0000", 1), encoding="utf-8")   # differs in the first mission only
    rc, out = _detail_diff(capsys, str(a), str(b))
    assert rc == 1 and "12 mover lines" in out and "mission 1 simframe 1 to mission 2 simframe 2" in out
    rc, out = _detail_diff(capsys, str(a), first)   # 954 r4: mission 2 of a, in no other log, was left out and the diff passed
    assert (rc, out) == (2, "sim_determinism: detail-diff FAIL: 1 mission(s) in one log only (2 and 1)\n")


@pytest.mark.parametrize("frames, words", [
    ((1, 2, 3, 2), "goes back from 3 without a new mission"), ((1, 2, 3, 4, 3, 4), "goes back from 4 without a new mission"),
    ((1, 2, 3, 0), "1 mission(s) in one log only")])
def test_detail_diff_fails_on_a_frame_written_again_later(tmp_path, capsys, frames, words):
    """954 r4: a step back in the frame count was read as the next mission, so the repeated records, which differ, were not compared."""
    a = _detail_log(tmp_path / "a.log", {7: 1, 8: 1}, frames)
    lines = Path(a).read_text(encoding="utf-8").splitlines(True)
    lines[-3] = lines[-3].replace("pos=7.0000", "pos=9.0000")   # the last repeated frame moves mover 7 (the summary line is last)
    Path(a).write_text("".join(lines), encoding="utf-8")
    rc, out = _detail_diff(capsys, a, _detail_log(tmp_path / "b.log", {7: 1, 8: 1}, sorted(set(frames) - {0})))
    assert rc == 2 and words in out and len(out.splitlines()) == 1


@pytest.mark.parametrize("declared", [1, 0])
def test_detail_diff_fails_on_a_frame_with_more_movers_than_it_declares(tmp_path, capsys, declared):
    """954 r4: a last frame with more movers than n= was dropped like a cut one, so its differing records went unseen."""
    a, b = (_detail_log(tmp_path / f"{x}.log", {7: 1, 8: 1}, (1, 2)) for x in "ab")
    Path(a).write_text(Path(a).read_text(encoding="utf-8").replace("simframe=2 id=7 vd=0 pos=7.0000", "simframe=2 id=7 vd=0 pos=9.0000"), encoding="utf-8")
    for log in (a, b):
        Path(log).write_text(Path(log).read_text(encoding="utf-8").replace("simframe=2 t=0.067 n=2", f"simframe=2 t=0.067 n={declared}"), encoding="utf-8")
    rc, out = _detail_diff(capsys, a, b)
    assert rc == 2 and f"2 movers, n={declared}" in out


def test_detail_diff_fails_on_a_mover_line_it_cannot_read(tmp_path, capsys):
    a = _detail_log(tmp_path / "a.log", {7: 1, 8: 1})
    b = _detail_log(tmp_path / "b.log", {7: 1, 8: 1})
    Path(b).write_text(Path(b).read_text(encoding="utf-8").replace("gesture=", "gest="), encoding="utf-8")
    rc, out = _detail_diff(capsys, a, b)
    assert rc == 2 and "6 mover line(s)" in out and "b.log" in out

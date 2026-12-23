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
BANNER = "[SMOKE v1] event=banner mode=passive mission=mc2_01 profile=stock duration=20 seed=0xc0ffee\n"
DEVICE_LOST = "fatal backend exit 3: Vulkan device lost\n[CRASHBUNDLE] device_lost bundle=C:\\x\\crashes\\crash_1\n"
OLD_SESSION = "[CRASHBUNDLE] Reason: unclean exit: session pid 3274 ended with no exit record bundle=C:\\x\\crashes\\crash_0\n"   # a harness-killed run before
FAILED = "[SMOKE v1] event=summary result=fail reason=early_exit stage=atexit\n"


def _head(frame, n):
    return f"[SIMID v1] simframe={frame} t={frame / 30:.3f} n={n} graded=0 visual=0 strict=0\n"


def _mover(frame, i, x=None, anim=1):
    return (f"[SIMID v1 mover] simframe={frame} id={i} vd=0 pos={i if x is None else x}.0000,2.0000,3.0000 rot=0.5000 hp=1.00000 gesture=1 anim={anim} "
            "status=0 target=0 brain=0 mstate=0 pstep=0/3\n")


def _end(last):
    """What a headless run prints at its end: the tick budget line naming its last sim frame, then the passing summary."""
    return f"[SMOKE v1] event=tick_budget ticks={last}\n" + SMOKE_END


def _run(frames=(0, 1, 2, 3), ids=(7, 8), end=None, banner=BANNER, **mover):
    """One run of a DETAIL log: the banner, per frame the [SIMID v1] line and one line per mover, then `end` (default: the end of a run that
    stopped at its last frame)."""
    return banner + "".join(_head(f, len(ids)) + "".join(_mover(f, i, **mover) for i in ids) for f in frames) + (_end(frames[-1]) if end is None else end)


def _detail_diff(capsys, tmp_path, text_a, text_b):
    a, b = tmp_path / "a.log", tmp_path / "b.log"
    a.write_text(text_a, encoding="utf-8", newline="")
    b.write_text(text_b, encoding="utf-8", newline="")
    return sd.main(["detail-diff", str(a), str(b)]), capsys.readouterr().out


def _swap(text, old, new, count=1):
    assert old in text
    return text.replace(old, new, count)


def _cut(frame):
    """A frame the run was stopped inside: its header and the first mover, with no line end after it."""
    return _head(frame, 2) + _mover(frame, 7).rstrip("\n")


GOOD = _run()
TWO = _run() + _run((0, 1, 2))

# every case of the tip and self reviews of 954, and the forms of the grammar: (id, text of a, text of b, exit code, words of the output)
CASES = [
    ("same", GOOD, GOOD, 0, "compared 8 mover lines, 2 movers, simframe 0 to simframe 3"),
    ("animation only", GOOD, _swap(GOOD, "id=8 vd=0 pos=8.0000,2.0000,3.0000 rot=0.5000 hp=1.00000 gesture=1 anim=1", "id=8 vd=0 pos=8.0000,2.0000,3.0000 rot=0.5000 hp=1.00000 gesture=1 anim=2"), 0, "'count': 1"),
    ("position differs", GOOD, _swap(GOOD, "simframe=2 id=8 vd=0 pos=8.0000", "simframe=2 id=8 vd=0 pos=9.0000"), 1, "'first': (2, 8)"),
    ("both missions", TWO, _swap(TWO, "pos=8.0000", "pos=9.0000"), 1, "mission 1 simframe 0 to mission 2 simframe 2"),
    ("an earlier session's crash record", _run(end=OLD_SESSION + _end(3)), GOOD, 0, ""),
    # 0a8398ae: an incomplete frame, a frame missing in both
    ("a cut frame and no whole frame in common", _run((0, 1), end="") + _cut(2), _run((2, 3)), 2, "no passing summary"),
    ("a frame lacks a mover it declares, in both", *[_swap(GOOD, _mover(2, 8), "")] * 2, 2, "frame 2 holds 1 movers, its n=2"),
    ("a frame is missing in both", *[_run((0, 1, 3))] * 2, 2, "frame 3 follows frame 1"),
    # ecb5805e: a frame or a mover twice
    ("a frame comes twice", _run((0, 1, 1, 2)), _run((0, 1, 2)), 2, "frame 1 follows frame 1"),
    ("a mover comes twice", _swap(GOOD, _mover(2, 7), _mover(2, 7, x=9) + _mover(2, 7)), GOOD, 2, "mover 7 comes twice in frame 2"),
    # f1f046ff: a frame written again later, an overfull last frame
    ("frame goes back", _run((0, 1, 2, 3, 2)), _run((0, 1, 2, 3)), 2, "frame 2 follows frame 3"),
    ("tail repeated", _run((0, 1, 2, 3, 4, 3, 4)), _run((0, 1, 2, 3, 4)), 2, "frame 3 follows frame 4"),
    ("a mission start with no marker before it", _run((0, 1, 2, 3, 0)), _run((0, 1, 2, 3)), 2, "frame 0 follows frame 3"),
    ("overfull last frame in both", *[_swap(_run((0, 1, 2)), "n=2 graded=0 visual=0 strict=0\n" + _mover(2, 7), "n=1 graded=0 visual=0 strict=0\n" + _mover(2, 7))] * 2, 2, "is more than the n=1"),
    ("n=0 with movers", *[_swap(_run((0, 1, 2)), "simframe=2 t=0.067 n=2", "simframe=2 t=0.067 n=0")] * 2, 2, "is more than the n=0"),
    # 783b9ab3: a crash, a run that did not end
    ("device lost after 8 of 10 frames", _run(range(10)), _run(range(8), end=DEVICE_LOST), 2, "announces a crash: fatal backend exit 3: Vulkan device lost"),
    ("both crashed after frame 1", _run((0, 1), end=DEVICE_LOST), _run((0, 1), end=DEVICE_LOST), 2, "announces a crash"),
    ("killed, no summary", _run(range(10)), _run(range(8), end=""), 2, "no passing summary"),
    ("a run that ended far earlier", _run(range(10)), _run(range(4)), 2, "frame(s) in one log only"),
    ("a run that ended earlier, in the middle of a frame", _run(range(10)), _run(range(6)) + _cut(6), 2, "no line end"),
    # 6be89b1b: terminal records, a later unfinished run, crash text filtered out
    ("frame 1 of b holds one mover that differs", _run((0, 1)), _run((0,), end="") + _head(1, 2) + _mover(1, 7, x=9) + _end(1), 2, "holds 1 movers, its n=2"),
    ("a backward header without its line end", GOOD, GOOD + _head(2, 2).rstrip("\n"), 2, "no line end"),
    ("a differing mover twice without its line end", GOOD, GOOD.removesuffix(_end(3)) + _mover(3, 7, x=9).rstrip("\n"), 2, "no line end"),
    ("an excess mover without its line end", GOOD, GOOD.removesuffix(_end(3)) + _mover(3, 9).rstrip("\n"), 2, "no line end"),
    ("the second run lacks its summary", TWO, _run() + _run((0, 1, 2), end="[SMOKE v1] event=tick_budget ticks=2\n"), 2, "run 2 (last frame 2) has no passing summary"),
    # 41b31a47: a run with no frame, a tick budget, the frames at the edges
    ("a failed run after the good one", GOOD, GOOD + BANNER + FAILED, 2, "not a pass"),
    ("a failed run before the good one", GOOD, BANNER + FAILED + GOOD, 2, "not a pass"),
    ("a run announced and silent", GOOD, GOOD + BANNER, 2, "announced by its banner"),
    ("a new run cut inside its first token", GOOD, GOOD + BANNER + "[SIMID v1", 2, "does not end with a line end"),
    ("the first frame block is gone from both", *[_run((1, 2, 3))] * 2, 2, "starts at simframe 1"),
    ("the last frame block is gone from both", *[_run((0, 1, 2), end=_end(3))] * 2, 2, "tick budget is 3 and the last frame of the run is 2"),
    ("both boundary blocks are gone from both", *[_run((1, 2), end=_end(3))] * 2, 2, "starts at simframe 1"),
    ("a summary with no tick budget", _run(end=SMOKE_END), GOOD, 2, "no tick budget line"),
    ("a tick budget that names another frame", _run(end="[SMOKE v1] event=tick_budget ticks=2\n" + SMOKE_END), GOOD, 2, "tick budget is 2 and the last frame of the run is 3"),
    ("a tick budget twice", _run(end="[SMOKE v1] event=tick_budget ticks=3\n" + _end(3)), GOOD, 2, "twice in it"),
    ("a run with no banner", _swap(GOOD, BANNER, ""), GOOD, 2, "no banner"),
    ("a banner twice", _swap(GOOD, BANNER, BANNER + BANNER), GOOD, 2, "a banner while the run before has not ended"),
    ("an autowin exit ends no run it can check", _run(end="[SOAK] autowin t=20\n[EXIT] gos_TerminateApplication called\n"), GOOD, 2, "no passing summary"),
    # the grammar
    ("a mover line it cannot read", GOOD, _swap(GOOD, "gesture=", "gest="), 2, "does not fit the grammar"),
    ("a mover outside any frame", _mover(0, 7) + GOOD, GOOD, 2, "mover 7 outside its frame"),
    ("a mover of another frame", GOOD, _swap(GOOD, _mover(2, 8), _mover(3, 8)), 2, "outside its frame"),
    ("no mover lines", _run(ids=()), _run(ids=()), 2, "no mover lines to compare"),
    ("no frame at all", SMOKE_END, SMOKE_END, 2, "holds no run"),
    ("an empty log", "", GOOD, 2, "holds no run"),
    ("the summary before the frames", SMOKE_END + GOOD, GOOD, 2, "no run before it"),
    ("the summary twice", GOOD + SMOKE_END, GOOD, 2, "no run before it"),
    ("a summary that failed", _run(end=FAILED), GOOD, 2, "not a pass"),
    ("a log that ends with no line end", GOOD.rstrip("\n"), GOOD, 2, "no line end"),
    ("two runs and one", TWO, GOOD, 2, "run(s)"),
    ("one mover in one log only", GOOD, _run(ids=(7, 9)), 2, "mover record(s) in one log only"),
    ("a frame the other log lacks, after its end", _run((0, 1, 2, 3, 4)), GOOD, 2, "frame(s) in one log only"),
]


@pytest.mark.parametrize("text_a, text_b, rc, words", [case[1:] for case in CASES], ids=[case[0] for case in CASES])
def test_detail_diff_table(tmp_path, capsys, text_a, text_b, rc, words):
    """954 r3 to r7: one strict reader; the default answer is "not comparable" (2), 0 or 1 only for two logs read to their end."""
    for pair in ((text_a, text_b), (text_b, text_a)):
        got, out = _detail_diff(capsys, tmp_path, *pair)
        assert got == rc and words in out, out
        if rc == 2:
            assert out.startswith("sim_determinism: detail-diff FAIL")


CRASH_LINES = ["fatal backend exit 3: Vulkan device lost", "[CRASHBUNDLE] device_lost bundle=C:\\x\\crashes\\crash_1", "[CRASH] FAST-EXIT heap corruption",
               "MC2 Remastered Crash Report", "CRASH: x", "Unhandled exception 0xC0000005"]


@pytest.mark.parametrize("crash", CRASH_LINES)
@pytest.mark.parametrize("where", ["own line before the run", "own line after the summary", "after a bits line", "on a mover line", "on a frame line",
                                   "on the banner", "after the record of an earlier session"])
def test_detail_diff_finds_every_crash_signature_wherever_it_stands(tmp_path, capsys, crash, where):
    """954 r7: the crash scan reads the whole text, so a signature after other text, or beside an earlier session's record, is still a crash."""
    bad = {"own line before the run": lambda t: crash + "\n" + t,
           "own line after the summary": lambda t: t + crash + "\n",
           "after a bits line": lambda t: t + "[SIMID bits] simframe=3 id=7 " + crash + "\n",
           "on a mover line": lambda t: _swap(t, _mover(2, 8), _mover(2, 8).rstrip("\n") + " " + crash + "\n"),
           "on a frame line": lambda t: _swap(t, _head(2, 2), _head(2, 2).rstrip("\n") + " " + crash + "\n"),
           "on the banner": lambda t: _swap(t, BANNER, BANNER.rstrip("\n") + " " + crash + "\n"),
           "after the record of an earlier session": lambda t: t + OLD_SESSION.rstrip("\n") + " " + crash + "\n"}[where](GOOD)
    rc, out = _detail_diff(capsys, tmp_path, GOOD, bad)
    assert rc == 2 and "announces a crash" in out, out


def test_detail_diff_prints_a_difference_next_to_a_violation(tmp_path, capsys):
    """954 r6: a difference already seen is never dropped."""
    rc, out = _detail_diff(capsys, tmp_path, GOOD, _swap(GOOD, "simframe=2 id=8 vd=0 pos=8.0000", "simframe=2 id=8 vd=0 pos=9.0000") + _head(4, 2).rstrip("\n"))
    assert rc == 2 and "differences seen" in out and "'count': 1" in out and "no line end" in out


def test_detail_diff_says_where_a_violation_is(tmp_path, capsys):
    rc, out = _detail_diff(capsys, tmp_path, GOOD, _swap(GOOD, _mover(2, 8), _mover(2, 8) + _mover(2, 8)))
    assert rc == 2 and f"b.log:11: mover 8 comes twice in frame 2: {_mover(2, 8).rstrip()}" in out


def _token(removed):
    return any(word in removed for word in ("[SIMID v1]", "[SIMID v1 mover]", "event=summary", "event=tick_budget", "event=banner"))


def test_detail_diff_never_passes_a_log_with_a_line_or_a_frame_block_deleted_or_doubled_or_cut(tmp_path, capsys):
    """954 r6/r7: take a good pair; delete or double each single line and each whole frame block, in one log and in both; cut the text at each
    byte of its last two frames. The result is never 0 unless the text taken out or added held no frame, mover, banner or completion token."""
    good = TWO
    lines = good.splitlines(True)
    blocks, at = [], 0   # (first line, line count): the banner, a header with its movers, the end lines
    while at < len(lines):
        size = 3 if lines[at].startswith("[SIMID v1] ") else 2 if lines[at].startswith("[SMOKE v1] event=tick_budget") else 1
        blocks.append((at, size))
        at += size
    bad, a, b = [], tmp_path / "a.log", tmp_path / "b.log"

    def rc_of(text_a, text_b):
        a.write_text(text_a, encoding="utf-8", newline="")
        b.write_text(text_b, encoding="utf-8", newline="")
        return sd.main(["detail-diff", str(a), str(b)])

    for first, size in [(i, 1) for i in range(len(lines))] + blocks:
        gone, twice = "".join(lines[:first] + lines[first + size:]), "".join(lines[:first + size] + lines[first:])
        for what, mutated in (("delete", gone), ("double", twice)):
            for both in (False, True):
                if rc_of(mutated, mutated if both else good) == 0 and _token("".join(lines[first:first + size])):
                    bad.append((what, both, first, size))
    start = good.rindex(_head(1, 2))   # run 2 holds frames 0 to 2: its last two frames start at frame 1
    for p in range(start, len(good)):
        for both in (False, True):
            if rc_of(good[:p], good[:p] if both else good) == 0:
                bad.append(("cut", both, p, good[p:p + 40]))
    capsys.readouterr()
    assert not bad
    assert rc_of(good, good) == 0   # and the pair itself passes


CRASH_BUNDLE_LINE = "[CRASHBUNDLE] device_lost bundle=C:/x/crashes/crash_1"


@pytest.mark.parametrize("line", [
    CRASH_BUNDLE_LINE + " " + OLD_SESSION,                                                  # a crash record, then the record of an earlier session, on one line
    OLD_SESSION.rstrip("\n") + " " + CRASH_BUNDLE_LINE + "\n",                              # after it
    "[CRASHBUNDLE] Reason: unclean exit: session pid 7 ended with no exit record " + "Unhandled exception: access violation\n",   # an exception right behind it
    "Unhandled exception: x " + OLD_SESSION,                                                # before it
    "[CRASHBUNDLE] a " + OLD_SESSION.rstrip("\n") + " [CRASHBUNDLE] b bundle=C:/y\n",       # inside two records
])
def test_detail_diff_leaves_only_the_exact_old_session_record_out(tmp_path, capsys, line):
    """954 r8: the record of an earlier session is removed alone; a crash signature before, behind or between records still fails the log."""
    rc, out = _detail_diff(capsys, tmp_path, GOOD, GOOD + line)
    assert rc == 2 and "announces a crash" in out, out

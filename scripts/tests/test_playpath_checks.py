"""Play-path gate verdict logic (scripts/smoke_lib/playpath_checks.py): what counts as a hang, a silent death or a blank screen."""
import sys
import pytest

if sys.platform != "win32":
    pytest.skip("Windows play-path window messages and process handles", allow_module_level=True)
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from smoke_lib import playpath_checks as ppc  # noqa: E402
from run_player_path import parse_scenario  # noqa: E402


def ev(tag, pid, **data):
    return {"tag": tag, "pid": pid, "frame": 1, "data": data}


def test_clean_run_passes():
    events = [ev("EXIT_REASON", 7, reason="game_request"), ev("EXIT_REASON", 8, reason="game_request")]
    assert ppc.exit_problems(events, {7, 8}, [12.0, 40.0], []) == []


def test_production_hdr_query_uses_tested_colorspace_mapping():
    source = (Path(__file__).resolve().parents[2] / "Platform/win32/DisplayHdr.cpp").read_text(encoding="utf-8")
    assert "mc2vk::windowsHdrFromColorSpace(static_cast<uint32_t>(desc.ColorSpace), true)" in source


def test_crash_filter_preserves_dump_before_optional_diagnostics():
    source = (Path(__file__).resolve().parents[2] / "Platform/win32/Crash.cpp").read_text(encoding="utf-8")
    body = source.split("static LONG WINAPI crashbundle_filter(EXCEPTION_POINTERS* ep)", 1)[1].split("static LONG WINAPI crashbundle_heap_corruption_handler", 1)[0]
    dump = body.index("write_minidump(ep);")
    assert body.count("write_minidump(ep);") == 1
    for diagnostic in ("format_crash_txt(", "session_close(", "g_content.snapshot(", "write_profile_json("):
        assert dump < body.index(diagnostic)


def test_slow_load_budget_includes_startup_and_watchdog_lateness(monkeypatch):
    monkeypatch.setattr(ppc, "SLOW_LOAD_WARN_ONLY", False)
    monkeypatch.delenv("MC2_GATE_NIGHTLY", raising=False)
    clean = [ev("EXIT_REASON", 7)]
    for field in ("gap_ms", "real_pump_gap_ms", "watchdog_late_ms"):
        for frame in (0, 1):
            for duration in (1999, 2000, 2001, 50000):
                row = dict(ev("SLOW_LOAD", 7, event="begin", **{field: duration}), frame=frame)
                got = ppc.exit_problems(clean + [row], {7}, [], [])
                assert bool(got) == (duration > 2000)
                assert not got or "SLOW_LOAD" in got[0]
                loaded = ppc.exit_problems(clean + [row], {7}, [], [], gate_load=True)   # merge host: 10 s (owner 12-17)
                assert bool(loaded) == (duration > 10000)
    assert ppc.exit_problems(clean + [ev("SLOW_LOAD", 99, gap_ms=50000)], {7}, [], []) == []


def test_main_stall_missing_exit_slow_frame_and_crash_fail(monkeypatch):
    monkeypatch.setenv("MC2_GATE_NIGHTLY", "1")
    events = [ev("MAIN_STALL", 7, event="begin", gap_ms=50800), ev("EXIT_REASON", 7, reason="game_request")]
    got = ppc.exit_problems(events, {7, 8}, [300.0], ["crash_x"])
    assert any("MAIN_STALL" in p for p in got)
    assert any("pid 8" in p and "EXIT_REASON" in p for p in got)
    assert any("300 ms" in p for p in got)
    assert any("crash bundle crash_x" in p for p in got)


def test_other_processes_events_are_ignored():
    assert ppc.exit_problems([ev("MAIN_STALL", 99, event="begin", gap_ms=9000)], set(), [], []) == []


def test_gate_load_warns_for_frames_but_preserves_hang_and_crash_checks(capsys, monkeypatch):
    monkeypatch.setenv('MC2_GATE_NIGHTLY', '1')
    events = [ev('EXIT_REASON', 7, reason='game_request')]
    assert ppc.exit_problems(events, {7}, [267], [], gate_load=True) == []
    assert 'WARN: frame 267 ms' in capsys.readouterr().out
    assert any('frame 267 ms' in p for p in ppc.exit_problems(events, {7}, [267], []))
    events.append(ev('MAIN_STALL', 7, event='begin', gap_ms=50800))
    got = ppc.exit_problems(events, {7, 8}, [267], ['crash_x'], gate_load=True)
    assert len(got) == 3 and any('MAIN_STALL' in p for p in got)
    assert any('EXIT_REASON' in p for p in got) and any('crash bundle' in p for p in got)


def test_frame_zero_stall_warns_per_merge_fails_nightly(monkeypatch, capsys):
    events = [dict(ev("MAIN_STALL", 7, event="begin", gap_ms=4000), frame=0), ev("EXIT_REASON", 7)]
    monkeypatch.delenv("MC2_GATE_NIGHTLY", raising=False)
    assert ppc.exit_problems(events, {7}, [], []) == []
    assert "WARN: MAIN_STALL" in capsys.readouterr().out
    monkeypatch.setenv("MC2_GATE_NIGHTLY", "1")
    assert len(ppc.exit_problems(events, {7}, [4000.0], [])) == 2


def test_hitch_skips_the_load_frame():
    text = "[HITCH v2] frame=1 ms=900.0 x\n[HITCH v2] frame=9 ms=30.5 y\n"
    assert ppc.hitch_ms(text) == [30.5]


def test_capture_overhead_does_not_hide_the_next_gameplay_hitch():
    text = ("[HITCH v2] frame=1 ms=900.0\n[SCREENSHOT v1] wrote after_focus.tga (640x480, vk_present, frame 19)\n"
            "[HITCH v2] frame=20 ms=1940.6\n[HITCH v2] frame=21 ms=1470.0\n")
    assert ppc.hitch_ms(text) == [1470.0]


def test_capture_does_not_hide_a_non_adjacent_hitch():
    text = ("[HITCH v2] frame=1 ms=900.0\n[SCREENSHOT v1] wrote shot.tga (640x480, vk_present, frame 19)\n"
            "[HITCH v2] frame=23 ms=1470.0\n")
    assert ppc.hitch_ms(text) == [1470.0]


def test_blank_detection(tmp_path):
    header = bytes(18)
    drawn = tmp_path / "drawn.tga"
    drawn.write_bytes(header + bytes((i * 7) % 251 for i in range(20000)))
    white = tmp_path / "white.tga"
    white.write_bytes(header + b"\xff" * 20000)
    flat = tmp_path / "flat.tga"
    flat.write_bytes(header + b"\x40" * 20000)
    assert ppc.blank_problem(drawn) == ""
    assert "white" in ppc.blank_problem(white) or "flat" in ppc.blank_problem(white)
    assert "flat" in ppc.blank_problem(flat)
    assert ppc.blank_problem(tmp_path / "none.tga") == "capture missing"


def test_scenario_directives(tmp_path):
    f = tmp_path / "s.pp"
    f.write_text("#! watch\n#! nonblank a\n#! needs mods/x\nfocuscycle 3\nmark done\n", encoding="utf-8")
    sc = parse_scenario(f)
    assert sc["watch"] and sc["nonblank"] == ["a"] and sc["needs"] == ["mods/x"] and sc["steps"][0] == "focuscycle 3"


def test_child_pids_finds_a_spawned_process_by_parent_and_image():
    # the fallback that follows a relaunched game whose pid line never reached the harness (11-28 orphan)
    import os
    import subprocess
    child = subprocess.Popen([sys.executable, "-c", "import sys; sys.stdin.read()"], stdin=subprocess.PIPE)  # background-launch: allow idle python child, no window, killed in the finally
    try:
        assert child.pid in ppc.child_pids(os.getpid(), Path(sys.executable).name.lower())
        assert child.pid not in ppc.child_pids(os.getpid())   # default image is mc2.exe
    finally:
        child.kill()
        child.wait()


def test_post_load_stall_and_hard_ceiling_fail_per_merge(monkeypatch):
    monkeypatch.delenv("MC2_GATE_NIGHTLY", raising=False)
    events = [ev("MAIN_STALL", 7, event="begin", gap_ms=4000), ev("EXIT_REASON", 7)]
    assert ppc.exit_problems(events, {7}, [1470.0], [], gate_load=True) == []      # loaded merge host: <= 10 s warns (owner 12-17)
    got = ppc.exit_problems(events, {7}, [1470.0], [])
    assert any("MAIN_STALL" in p for p in got)
    assert any("1470 ms" in p for p in got)
    long = events + [ev("MAIN_STALL", 7, event="end", gap_ms=12000)]
    got = ppc.exit_problems(long, {7}, [10500.0], [], gate_load=True)
    assert any("MAIN_STALL" in p for p in got) and any("10500 ms" in p for p in got)
    assert any("300 ms" in p for p in ppc.exit_problems([ev("EXIT_REASON", 7)], {7}, [300], []))

"""The three tools that say "that was the last game" (host_lease.game_over, 12-23): said once, after the last game and before the pictures are read. Too early costs
the lane its place in the line, too late keeps the card from the others. Fake games only."""
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))   # test_run_smoke, also under --import-mode=importlib (the merge)
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import run_frame_sequence as rfs  # noqa: E402
import run_visual_capture as rvc  # noqa: E402
from smoke_lib import host_lease  # noqa: E402
from test_run_smoke import smoke  # noqa: E402, F401  (the fixture)


def test_run_smoke_says_it_after_its_last_mission_only(smoke, monkeypatch):  # noqa: F811
    monkeypatch.setattr(smoke.card, "game_over", lambda *a, **k: smoke.log.append("game over"))
    assert smoke.run("mc2_01", "mc2_10", "mc2_02") == 0
    assert [x for x in smoke.log if x.startswith("game")] == ["game mc2_01", "game mc2_10", "game mc2_02", "game over"]


@pytest.mark.parametrize("runs, want", [(1, [True]), (2, [False, True]), (3, [False, False, True])])
def test_a_capture_knows_which_of_its_runs_is_the_last(tmp_path, monkeypatch, runs, want):
    marks, exe, last = tmp_path / "poses.json", tmp_path / "mc2.exe", []
    marks.write_text('{"bookmarks": [{"name": "a"}, {"name": "b"}]}', encoding="utf-8")
    exe.write_bytes(b"x")

    def one(*a, last_game=False, **k):
        last.append(last_game)
        return {"engine_capture_fired": True}
    for name, fake in (("run_one", one), ("guard_exe", lambda p: True), ("write_manifest", lambda r, e: tmp_path), ("fail_reasons", lambda r: []),
                       ("_print_result", lambda *a: None), ("compare_runs", lambda r: (True, {}))):
        monkeypatch.setattr(rvc, name, fake)
    monkeypatch.setattr(rvc.time, "sleep", lambda s: None)
    monkeypatch.setattr(host_lease, "ensure_held", lambda *a, **k: None)
    monkeypatch.setattr(sys, "argv", ["run_visual_capture.py", "--mission", "mc2_01", "--bookmarks", str(marks), "--exe", str(exe), "--out-dir", str(tmp_path / "out"),
                                      "--runs", str(runs), "--allow-asset-drift"])
    rvc.main()
    assert last == want


class _Game:
    """Writes its pictures at once and runs until it is ended."""

    def __init__(self, out, frames):
        self.code = None
        for i in range(frames):
            (out / f"seq_{i:04d}.png").write_bytes(b"....\x00\x00\x00\x00IEND\xaeB`\x82")

    def poll(self):
        return self.code

    def terminate(self):
        self.code = 1

    def wait(self, timeout=None):
        return self.code


@pytest.mark.parametrize("last", [True, False])
def test_a_capture_gives_the_card_back_when_the_game_is_gone_and_before_it_reads_the_pictures(tmp_path, monkeypatch, last):
    """The real run_one: once with last_game, never without it."""
    marks, exe, out, log = tmp_path / "poses.json", tmp_path / "mc2.exe", tmp_path / "out", []
    marks.write_text("{}", encoding="utf-8")
    exe.write_bytes(b"x")
    out.mkdir()

    def spawn(*a, **k):
        for name in ("a", "b"):
            (out / f"mc2_01_{name}.png").write_bytes(b"picture")
            (out / f"mc2_01_{name}.json").write_text("{}", encoding="utf-8")
        return _Game(out, 0)
    monkeypatch.setattr(rvc, "_load_bookmarks", lambda path: ("mc2_01", [{"name": "a"}, {"name": "b"}]))
    for name, fake in (("guard_exe", lambda path: True), ("payload_identity", lambda path: {}), ("build_capture_env", lambda *a, **k: ({}, {})), ("_ACTIVE", []),
                       ("_kill_existing_mc2", lambda: None), ("_mission_started", lambda path: True), ("_engine_capture_done", lambda path, count: True),
                       ("park_cursor_center", lambda: None)):
        monkeypatch.setattr(rvc, name, fake)
    monkeypatch.setattr(rvc.time, "sleep", lambda s: None)
    monkeypatch.setattr(rvc.nofocus, "spawn", spawn)
    monkeypatch.setattr(host_lease, "game_over", lambda proc=None, **k: log.append(("game over", proc.poll())))
    monkeypatch.setattr(rvc.ms, "file_sha256", lambda path: log.append(("read", Path(path).name)) or "0")
    rvc.run_one(exe, "mc2_01", marks, out, 1, 1, None, True, last_game=last)
    reads = [("read", "mc2_01_a.png"), ("read", "mc2_01_b.png")]
    assert [x for x in log if x[0] == "game over" or x in reads] == ([("game over", 1)] if last else []) + reads


def test_a_picture_series_says_it_when_the_game_is_gone_and_before_it_compares(tmp_path, monkeypatch):
    marks, exe, out, log = tmp_path / "poses.json", tmp_path / "mc2.exe", tmp_path / "out", []
    marks.write_text("{}", encoding="utf-8")
    exe.write_bytes(b"x")
    monkeypatch.setattr(rvc, "_load_bookmarks", lambda p: ("mc2_01", [{"name": "a"}]))
    for name, fake in (("guard_exe", lambda p: True), ("build_capture_env", lambda *a, **k: ({}, {})), ("_kill_existing_mc2", lambda: None), ("_ACTIVE", []),
                       ("_mission_started", lambda p: True)):
        monkeypatch.setattr(rvc, name, fake)
    monkeypatch.setattr(rfs, "pan_spec", lambda *a: "park")
    monkeypatch.setattr(rfs.nofocus, "spawn", lambda *a, **k: _Game(out, 3))
    monkeypatch.setattr(host_lease, "game_over", lambda proc=None, **k: log.append(("game over", proc.poll())))
    monkeypatch.setattr(rfs, "frame_diffs", lambda pngs: log.append(("compare", len(pngs))) or [])
    monkeypatch.setattr(rfs, "compact_sequence", lambda pngs: 0)
    monkeypatch.setattr(sys, "argv", ["run_frame_sequence.py", "--mission", "mc2_01", "--bookmarks", str(marks), "--frames", "2", "--exe", str(exe), "--out-dir", str(out)])
    assert rfs.main() == 0
    assert log == [("game over", 1), ("compare", 3)]

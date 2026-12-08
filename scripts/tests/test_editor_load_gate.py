"""run_smoke --editor and run_editor_capture must judge the in-game editor by its own load verdict, not by the game running."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.smoke_lib.gates import GateConfig, evaluate
from scripts.smoke_lib.logparse import parse_log
import run_editor_capture as rec

OK = "[EDITOR_LOAD v1] mission=mc2_01 ok=1 objects=1029 catalog=500 markers=3\n"
FAIL = "[EDITOR_LOAD v1] mission=mc2_01 ok=0 reason=marker_count_mismatch catalog=0 markers=0\n"


def buckets(text, editor):
    return evaluate(parse_log(text), GateConfig(editor=editor), exit_code=0, walltime_s=1).buckets


def test_editor_run_without_load_line_is_red():
    assert "editor_load_missing" in buckets("plain game log\n", True)


def test_editor_run_with_failed_load_is_red_even_if_the_game_kept_running():
    assert "editor_load_failed" in buckets(FAIL, True)
    assert "editor_load_missing" not in buckets(FAIL, True)


def test_editor_run_with_ok_load_has_no_editor_bucket():
    got = buckets(OK, True)
    assert "editor_load_missing" not in got and "editor_load_failed" not in got


def test_plain_game_run_ignores_the_editor_gate():
    assert not [b for b in buckets("plain game log\n", False) if b.startswith("editor_load")]


def test_capture_verdict_reads_the_last_line_for_this_mission():
    assert rec.editor_load_verdict(FAIL + OK, "mc2_01")[0]
    assert not rec.editor_load_verdict(OK + FAIL, "mc2_01")[0]
    assert not rec.editor_load_verdict(OK, "mc2_02")[0]
    assert rec.editor_load_verdict("", "mc2_01") == (False, "none")


def test_launcher_is_told_from_the_legacy_editor(tmp_path):
    launcher, legacy = tmp_path / "a.exe", tmp_path / "b.exe"
    launcher.write_bytes(b"MZ..MC2EDITORLAUNCHER1..")
    legacy.write_bytes(b"MZ..EditRel..")
    assert rec.is_launcher(launcher) and not rec.is_launcher(legacy) and not rec.is_launcher(tmp_path / "none.exe")


def test_pick_shot_prefers_the_low_oblique_pulled_back_pose(tmp_path):
    for name in ("cliff_side_on", "oblique_fog", "oblique_horizon"):
        (tmp_path / f"mc2_01_{name}.png").write_bytes(b"x")
    assert rec.pick_shot(tmp_path, "mc2_01").name == "mc2_01_oblique_horizon.png"
    assert rec.pick_shot(tmp_path, "mc2_02") is None

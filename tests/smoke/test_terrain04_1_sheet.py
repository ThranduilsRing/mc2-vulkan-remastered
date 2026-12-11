"""TERRAIN-04.1 sheet driver: rows, pose-tagged VK_GPU_PASSES ingestion (fixture log), tagging, no default change."""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import terrain04_1_sheet as sheet  # noqa: E402


def win(frame, n, span, terrain, pose, dropped=6):
    return (f"[VK_GPU_PASSES v1] frame={frame} n={n} span_ms={span:.3f} sum_ms={span - 1:.3f} unattributed_ms=1.000 scopes=47 "
            f"dropped={dropped} overflow=0 pose={pose} max_frame_ms=9.0 max_scope=x:1.0 | VKIsl.SceneClear=0.100(x1.0) "
            f"VKIsl.Terrain={terrain:.3f}(x1.0) VKIsl.Terrain.Patches={terrain - 0.2:.3f}(x1.0)")


def fixture_log():
    lines = ["[VK_GPU_PASSES v1] frame=122 n=120 span_ms=7.0 sum_ms=6.9 unattributed_ms=0.1 scopes=7 dropped=6 overflow=0 pose=- | VKIsl.SceneClear=0.7(x1.0)"]
    # the engine tags only the flush at a pose change; the full windows of the pose before it carry pose=-
    lines += [win(500, 120, 90.0, 30.0, "-"), win(620, 120, 40.0, 19.0, "-"), win(740, 120, 42.0, 20.0, "-"), win(760, 27, 80.0, 25.0, "p12")]
    lines += [win(880, 120, 50.0, 15.0, "-"), win(900, 20, 50.0, 15.0, "p25")]   # one full window only
    return "\n".join(lines).encode()


def test_rows_one_launch_per_mission_variant_same_exe_declared_env():
    rows = sheet.build_rows(["mc2_13"])
    assert len(rows) == 3 and len(sheet.build_rows()) == 9
    assert "MC2_OPTIONS_OVERRIDE" not in rows[0]   # A = shipped defaults
    assert rows[1].startswith("gpu:MC2_OPTIONS_OVERRIDE=BaseQuality=1,TerrainLowKeep=67 ")
    assert "--env-declare MC2_OPTIONS_OVERRIDE=BaseQuality=1,TerrainLowKeep=323" in rows[2]
    assert all("--exe $I/mc2" in r and "4096" in r and "mc2_13_ab_lowoblique.json" in r for r in rows)


def test_poses_are_low_oblique_never_top_down():
    for m, (_, poses) in sheet.MISSIONS.items():
        assert {p[4] for p in poses} == {12.0, 25.0}   # pitch 12 and 25 deg, plus a pulled-back 12
        assert all(p[4] < 60 for p in poses)


def test_bookmark_files_match_driver_poses():
    for m, (stem, poses) in sheet.MISSIONS.items():
        bm = json.loads((ROOT / "tests" / "visual" / "bookmarks" / f"{stem}.json").read_text())
        assert bm["mission"] == m
        got = {b["name"]: (b["pos"][0], b["pos"][1], b["rot"], b["proj"], b["alt"]) for b in bm["bookmarks"]}
        for lab, x, y, rot, proj, alt in poses:
            assert got[lab] == (x, y, rot, proj, alt)


def test_fixture_log_median_drops_camera_jump_window():
    wins = sheet.parse_pose_windows(fixture_log())
    assert set(wins) == {"p12", "p25"}   # the pre-bookmark pose=- window (frame 122) is owned by no pose
    out = sheet.pose_ms(wins["p12"])
    assert out["windows"] == 2 and out["span"] == 41.0 and out["terrain"] == 19.5   # 90 ms hitch window dropped; the n=27 tail is not full
    assert sheet.tag(out["terrain"], "abc1234", "cap.log") == "19.50 ms [abc1234, cap.log, MEASURED]"


def test_too_few_windows_is_not_measured_not_a_number():
    out = sheet.pose_ms(sheet.parse_pose_windows(fixture_log())["p25"])
    assert out["span"] is None and out["terrain"] is None
    assert "NOT MEASURED" in sheet.tag(out["span"], "abc1234", "cap.log")


def test_variant_a_is_the_engine_default():
    assert sheet.VARIANTS["A"][0] == ""   # the driver never edits a default

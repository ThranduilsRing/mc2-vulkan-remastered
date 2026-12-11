"""TERRAIN-04.1 sheet driver: rows, VK_GPU_PASSES ingestion (fixture log), tagging, no default change."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))

import box_gpu_passes as bgp  # noqa: E402
import terrain04_1_sheet as sheet  # noqa: E402


def fixture_log(span=8.0, terrain=2.0, windows=9):
    lines = []
    for i in range(windows):
        lines.append(f"[VK_GPU_PASSES v1] frame={240 + 120 * i} n=120 span_ms={span + i * 0.01:.3f} sum_ms={span - 0.5:.3f} "
                     f"unattributed_ms=0.5 dropped=0 overflow=0 | VKIsl.Terrain={terrain:.3f}(x1.0) VKIsl.Water=0.300(x1.0)")
    return "\n".join(lines)


def test_rows_interleave_variants_with_same_bookmark_and_declared_env():
    rows = sheet.build_rows(["mc2_13"], kinds=("capture",))
    assert rows[0] == "capture:mc2_13:mc2_13_ab_lowoblique@4096x2160"   # A = shipped defaults, no override
    assert "MC2_OPTIONS_OVERRIDE=BaseQuality=1,TerrainLowKeep=67@4096x2160" in rows[1]
    assert "MC2_OPTIONS_OVERRIDE=BaseQuality=1,TerrainLowKeep=323@4096x2160" in rows[2]
    assert len(sheet.build_rows()) == 3 * 2 * 3


def test_gpu_rows_pose_per_bookmark_pitch_and_never_top_down():
    for m, (_, poses) in sheet.MISSIONS.items():
        assert {p[4] for p in poses} == {12.0, 25.0}   # pitch 12 and 25 deg, plus a pulled-back 12
        assert all(p[4] < 60 for p in poses)
        assert sheet.gpu_row(m, "B").count("--pose") == len(poses)


def test_bookmark_files_match_driver_poses():
    import json
    for m, (stem, poses) in sheet.MISSIONS.items():
        bm = json.loads((ROOT / "tests" / "visual" / "bookmarks" / f"{stem}.json").read_text())
        assert bm["mission"] == m
        got = {b["name"]: (b["pos"][0], b["pos"][1], b["rot"], b["proj"], b["alt"]) for b in bm["bookmarks"]}
        for lab, x, y, rot, proj, alt in poses:
            assert got[lab] == (x, y, rot, proj, alt)


def test_vk_gpu_passes_fixture_ingest_and_tag():
    scopes = bgp.parse_log(fixture_log(), skip_windows=1)
    stats = {k: bgp.stats(v) for k, v in scopes.items()}
    gp = {"poses": [{"label": "ab_oblique12", "rc": 0, "scopes": stats}]}
    out = sheet.gpu_stats(gp)["ab_oblique12"]
    assert abs(out["terrain_p50"] - 2.0) < 1e-6 and 8.0 < out["span_p50"] < 8.2
    assert sheet.tag(out["terrain_p50"], "abc1234", "gp.json") == "2.00 ms [abc1234, gp.json, MEASURED]"


def test_too_few_windows_is_not_measured_not_a_number():
    scopes = bgp.parse_log(fixture_log(windows=3), skip_windows=1)
    gp = {"poses": [{"label": "p", "rc": 0, "scopes": {k: bgp.stats(v) for k, v in scopes.items()}}]}
    out = sheet.gpu_stats(gp)["p"]
    assert out["span_p50"] is None and out["terrain_p50"] is None
    assert "NOT MEASURED" in sheet.tag(None, "abc1234", "gp.json")


def test_defaults_untouched_by_this_slice():
    text = (ROOT / "Gates" / "render_options.h").read_text(encoding="utf-8", errors="replace")
    assert sheet.VARIANTS["A"][0] == ""   # A is the engine default: the driver never edits it
    assert "TerrainLowKeep" in text

"""box_run row grammar for owner bookmark FILES, resolution and sequences (no box, no ssh)."""
import base64
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))
import box_run  # noqa: E402
import run_frame_sequence as rfs  # noqa: E402


def test_bookmark_file_is_shipped_and_named_by_stem(tmp_path):
    f = tmp_path / "mc2_05_saved_1.json"
    f.write_text('{"mission":"mc2_05"}')
    rows = box_run.expand_bookmark_rows([f"capture:mc2_05:{f}@4096x2160", f"seq:mc2_05:{f.as_posix()}:12:30,5,5", "smoke-lite"])
    bm = [r for r in rows if r.startswith("bm:")]
    assert len(bm) == 1 and base64.b64decode(bm[0].split("=", 1)[1]) == b'{"mission":"mc2_05"}'
    assert rows[1:] == ["capture:mc2_05:owner_mc2_05_saved_1@4096x2160", "seq:mc2_05:owner_mc2_05_saved_1:12:30,5,5", "smoke-lite"]


def test_stems_and_ab_pass_through_and_ab_files_are_shipped(tmp_path):
    f = tmp_path / "n.json"
    f.write_text("{}")
    assert box_run.expand_bookmark_rows(["capture:mc2_01:mc2_01_saved_205644", "ab:abc123"]) == ["capture:mc2_01:mc2_01_saved_205644", "ab:abc123"]
    rows = box_run.expand_bookmark_rows([f"ab:abc123={f},mc2_01_saved_205644@1920x1080"])
    assert rows[-1] == "ab:abc123=owner_n,mc2_01_saved_205644@1920x1080" and rows[0].startswith("bm:owner_n=")


def test_pan_spec_round_trips_the_park_grammar():
    spec = rfs.pan_spec({"pos": [1, 2, 3], "rot": 10, "proj": 50, "alt": 900}, 30, 40, (5, -5), 300)
    head, tail = spec.split("@300>")
    assert head == "1.0000,2.0000,10.0000,50.0000,900.0000" and tail == "6.0000,-3.0000,50.0000,50.0000,900.0000+30"


def test_pan_spec_continuous_span_suffix():
    """--span S asks the engine to move the camera every render frame over S frames (gos_visual_capture.cpp parses `+N~S`)."""
    pose = {"pos": [1, 2, 3], "rot": 10, "proj": 50, "alt": 900}
    assert rfs.pan_spec(pose, 30, 0, (120, 0), 400, 120).endswith("+30~120")
    assert "~" not in rfs.pan_spec(pose, 30, 0, (120, 0), 400)


def test_pan_spec_tilt_and_zoom():
    """--dproj/--dalt move the end pose's projection angle and altitude (the owner's zoom/tilt motion, 870 r12)."""
    pose = {"pos": [1, 2, 3], "rot": 10, "proj": 50, "alt": 900}
    tail = rfs.pan_spec(pose, 30, 20, (0, 0), 400, 120, -10, 400).split("@400>")[1]
    assert tail == "1.0000,2.0000,30.0000,40.0000,1300.0000+30~120"


def test_default_ab_set_includes_low_oblique_pulled_back_poses():
    """The owner camera is 360 azimuth, 10-90 deg elevation, low-angle/cinematic: the default A/B must not be overhead-only."""
    import re
    import visual_verify.capture_ab as cab
    row_default = re.search(r"marks=(\S+?);", box_run.REMOTE).group(1)
    assert row_default == cab.DEFAULT_BOOKMARKS
    for stem, mission in (("mc2_01_ab_lowoblique", "mc2_01"), ("mc2_10_ab_night_lowoblique", "mc2_10")):
        assert stem in row_default.split(",")
        doc = json.loads((ROOT / "tests" / "visual" / "bookmarks" / f"{stem}.json").read_text(encoding="utf-8"))
        marks = doc["bookmarks"]
        assert doc["mission"] == mission and len(marks) >= 2      # single-pose files silently fail
        assert all(m["proj"] <= 20 and m["alt"] >= 1000 for m in marks)   # low-oblique and pulled back

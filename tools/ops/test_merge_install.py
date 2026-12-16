import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import merge_install as mi  # noqa: E402

DAY = 86400


def test_fresh_reuse_age_rebuild_and_marker(tmp_path):
    assert mi.prepare(tmp_path, now=1000.0) == ("FRESH", tmp_path / "merge-standing")
    p = tmp_path / "merge-standing"
    p.mkdir()
    (p / "mc2.exe").write_text("x")
    assert mi.prepare(tmp_path, now=1000.0)[0] == "REUSE" and (p / ".merge-standing.json").exists()   # marker written on first sight
    assert mi.prepare(tmp_path, now=1000.0 + 6 * DAY)[0] == "REUSE"
    assert mi.prepare(tmp_path, now=1000.0 + 8 * DAY)[0] == "REBUILD" and not p.exists()


def test_rebuild_on_missing_exe_or_request_and_siblings_untouched(tmp_path):
    sib = tmp_path / "lane2"
    sib.mkdir()
    (sib / "keep").write_text("x")
    p = tmp_path / "merge-standing"
    p.mkdir()
    assert mi.prepare(tmp_path)[0] == "REBUILD" and not p.exists()      # no mc2.exe
    p.mkdir()
    (p / "mc2.exe").write_text("x")
    (p / ".rebuild").write_text("")
    assert mi.prepare(tmp_path)[0] == "REBUILD" and not p.exists()
    assert (sib / "keep").exists()

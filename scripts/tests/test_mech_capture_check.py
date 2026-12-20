import json
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).parent.parent))
pytest.importorskip("PIL.Image")
from PIL import Image, ImageDraw  # noqa: E402
import mech_capture_check as m  # noqa: E402


def _ground():
    return Image.new("RGB", (320, 240), (90, 110, 70))


def _with_mech():
    im = _ground()
    d = ImageDraw.Draw(im)
    for i in range(0, 60, 6):
        for j in range(0, 60, 6):
            d.rectangle((130 + i, 90 + j, 135 + i, 95 + j), fill=(40 + 180 * ((i + j) // 6 % 2), 60, 200 - 150 * ((i // 6) % 2)))
    return im


def test_mech_passes_empty_ground_fails():
    ref = _ground()
    assert m.pixel_check(_with_mech(), ref)["passed"]
    assert not m.pixel_check(_ground(), ref)["passed"]      # hidden-mech stand-in must fail


def test_reference_ratio_rejects_busy_ground():
    assert not m.pixel_check(_with_mech(), _with_mech())["passed"]


def test_gen_bookmarks():
    d = m.gen_bookmarks("mc2_01", 3, True)
    assert [b["name"] for b in d["bookmarks"]] == ["walk_00", "walk_01", "walk_02", "empty_ground"]


def test_collect_and_sheet(tmp_path):
    for k, (im, mid) in enumerate([(_with_mech(), 11), (_ground(), 12)]):
        im.save(tmp_path / f"walk_{k:02d}.png")
        (tmp_path / f"walk_{k:02d}.json").write_text(json.dumps(
            {"focus": {"found": True},
             "focus_walk": {"mode": "all", "index": k, "total": 2, "id": mid, "team": 1, "name": f"M{k}"}}))
    (tmp_path / "walk_02.json").write_text(json.dumps(
        {"focus": {"found": False},
         "focus_walk": {"mode": "all", "index": 2, "total": 2, "id": -1, "team": -1, "name": ""}}))
    (tmp_path / "other.json").write_text("{}")
    _ground().save(tmp_path / "ref.png")
    rows = m.collect(tmp_path, tmp_path / "ref.png")
    assert [r["passed"] for r in rows] == [True, False]   # surplus index is skipped
    assert m.contact_sheet(rows, tmp_path / "sheet.png") and (tmp_path / "sheet.png").exists()


# ---- capture mode (single mech, 2 azimuths x 2 zooms) ----
FAKE_RUNNER = '''
import json, sys
from pathlib import Path
from PIL import Image
a = sys.argv
out = Path(a[a.index("--out-dir") + 1]); zoom = float(a[a.index("--focus-zoom") + 1]); bm = json.load(open(a[a.index("--bookmarks") + 1]))
mode = Path(__file__).with_name("mode.txt").read_text().strip()
out.mkdir(parents=True)
for b in bm["bookmarks"]:
    if mode == "missing_image" and b["name"] == "az45" and zoom == 200: continue
    Image.new("RGB", (320, 240), (90, 110, 70)).save(out / (b["name"] + ".png"))
    if mode == "missing_focus" and b["name"] == "az45": doc = {"cap_alt": zoom}
    else:
        sha = "bbb" if (mode == "mixed" and zoom == 500) else "aaa"
        doc = {"focus": {"target": "mech:0", "found": True}, "build": {"sha": sha, "dirty": False}, "mission": "wrong" if mode == "wrong_mission" else "mc2_01",
               "backend": "vulkan", "deterministic": True, "cap_rot": b["rot"], "cap_proj": b["proj"], "cap_alt": zoom}
        if mode == "no_identity": del doc["build"], doc["mission"]
    (out / (b["name"] + ".json")).write_text(json.dumps(doc))
'''


def _run_capture(tmp_path, monkeypatch, mode):
    monkeypatch.setattr(m, "FRAME_SIZE", (320, 240))
    runner = tmp_path / "fake_runner.py"
    runner.write_text(FAKE_RUNNER)
    (tmp_path / "mode.txt").write_text(mode)
    return m.capture("x/mc2.exe", "mc2_01", 0, tmp_path / "out", runner=str(runner))


def test_capture_ok_writes_sheet_and_receipt(tmp_path, monkeypatch):
    rc, rec = _run_capture(tmp_path, monkeypatch, "ok")
    assert rc == 0 and rec["ok"] and len(rec["panels"]) == 4
    assert (tmp_path / "out" / "sheet.png").exists() and (tmp_path / "out" / "receipt.json").exists()


@pytest.mark.parametrize("mode,why", [("missing_image", "sidecar missing"), ("missing_focus", "sidecar missing"),
                                      ("mixed", "mixed identities"),
                                      ("no_identity", "build sha missing"), ("no_identity", "mission None"),
                                      ("wrong_mission", "mission 'wrong'")])
def test_capture_failures_exit_nonzero(tmp_path, monkeypatch, mode, why):
    rc, rec = _run_capture(tmp_path, monkeypatch, mode)
    assert rc == 1 and not rec["ok"] and any(why in p for p in rec["problems"])


def test_corrupt_png_and_png_missing(tmp_path):
    (tmp_path / "x_az45.png").write_bytes(b"not a png")
    doc = {"focus": {"target": "mech:0", "found": True}}
    (tmp_path / "x_az45.json").write_text(json.dumps(doc))
    (tmp_path / "x_az135.json").write_text(json.dumps(doc))
    _, problems = m.validate_panels(m.collect_focus(tmp_path), 0, 200, "mc2_01")
    assert any("corrupt" in p for p in problems) and any("png missing" in p for p in problems)


def test_check_still_ignores_single_mech_sidecars(tmp_path):
    _ground().save(tmp_path / "a.png")
    (tmp_path / "a.json").write_text(json.dumps({"focus": {"found": True}}))
    assert m.collect(tmp_path) == []

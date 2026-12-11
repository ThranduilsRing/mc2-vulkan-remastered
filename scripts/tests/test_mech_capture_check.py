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


# ---- capture subcommand (one mech, several poses) -------------------------------------------------------------------------------------

SIZE = (320, 240)


def _side(name, az, zoom, **kw):
    d = {"backend": "vulkan", "deterministic": True, "mission": "mc2_01", "build": {"sha": "abc123456"},
         "focus": {"target": "mech:0", "found": True}, "cap_proj": 15.0, "cap_rot": az, "cap_alt": zoom}
    d.update(kw)
    return d


def _fake_runner(tmp, mutate=None, rc=0):
    """Stands in for run_visual_capture: writes a PNG + sidecar per bookmark of the bookmarks file named on the command line."""
    def run(cmd):
        bm = json.loads(Path(cmd[cmd.index("--bookmarks") + 1]).read_text())
        out = Path(cmd[cmd.index("--out-dir") + 1])
        zoom = float(cmd[cmd.index("--focus-zoom") + 1])
        for b in bm["bookmarks"]:
            im = _with_mech()
            png = out / f"mc2_01_{b['name']}.png"
            side = _side(b["name"], b["rot"], zoom)
            if mutate:
                im, side = mutate(b, im, side)
            if im is not None:
                im.save(png)
            if side is not None:
                png.with_suffix(".json").write_text(json.dumps(side))
        return rc
    return run


def _cap(tmp, **kw):
    return m.capture("mc2.exe", "mc2_01", 0, tmp / "out", SIZE, [200.0, 500.0], [45.0, 135.0], 15.0, runner=kw.pop("runner", None) or _fake_runner(tmp), **kw)


def test_capture_bookmarks_have_two_poses_and_declared_angles():
    d = m.capture_bookmarks("mc2_01", 500, [45, 135], 15)
    assert [(b["rot"], b["proj"], b["alt"]) for b in d["bookmarks"]] == [(45.0, 15.0, 500.0), (135.0, 15.0, 500.0)]


def test_capture_pass_writes_sheet_and_receipt(tmp_path):
    rc, rec = _cap(tmp_path)
    assert rc == 0 and rec["ok"] and rec["passed"] == rec["total"] == 4
    assert (tmp_path / "out" / "mc2_01_mech0_capture_sheet.png").exists()
    assert json.loads((tmp_path / "out" / "capture_receipt.json").read_text())["ok"] is True
    sheet = Image.open(tmp_path / "out" / "mc2_01_mech0_capture_sheet.png")
    assert sheet.width == 1920 and sheet.height > 2 * 720   # whole frames at their own aspect (4:3 here), two columns


def test_capture_missing_image_fails(tmp_path):
    rc, rec = _cap(tmp_path, runner=_fake_runner(tmp_path, lambda b, im, s: (None, s) if b["rot"] == 45.0 else (im, s)))
    assert rc == 1 and any("png missing" in p["failures"] for p in rec["panels"])


def test_capture_missing_sidecar_and_focus_fail(tmp_path):
    rc, rec = _cap(tmp_path, runner=_fake_runner(tmp_path, lambda b, im, s: (im, None)))
    assert rc == 1 and all("sidecar missing or unreadable" in p["failures"] for p in rec["panels"])
    rc, rec = _cap(tmp_path, runner=_fake_runner(tmp_path, lambda b, im, s: (im, {**s, "focus": {"target": "mech:0", "found": False}})))
    assert rc == 1 and any("focus mech not found" in p["failures"] for p in rec["panels"])


def test_capture_mixed_identities_fail(tmp_path):
    rc, rec = _cap(tmp_path, runner=_fake_runner(tmp_path, lambda b, im, s: (im, {**s, "build": {"sha": "other0000" if b["rot"] == 135.0 else "abc123456"}})))
    assert rc == 1 and any("mixed executable identities" in f for f in rec["run_failures"])


def test_capture_wrong_pose_size_backend_fail(tmp_path):
    rc, rec = _cap(tmp_path, runner=_fake_runner(tmp_path, lambda b, im, s: (im, {**s, "cap_proj": 25.0})))
    assert rc == 1 and any("pitch" in f for p in rec["panels"] for f in p["failures"])
    rc, rec = _cap(tmp_path, runner=_fake_runner(tmp_path, lambda b, im, s: (im.resize((160, 120)), s)))
    assert rc == 1 and any("size 160x120" in f for p in rec["panels"] for f in p["failures"])
    rc, rec = _cap(tmp_path, runner=_fake_runner(tmp_path, lambda b, im, s: (im, {**s, "backend": "opengl"})))
    assert rc == 1


def test_capture_empty_frame_and_engine_exit_fail(tmp_path):
    rc, rec = _cap(tmp_path, runner=_fake_runner(tmp_path, lambda b, im, s: (_ground(), s)))
    assert rc == 1 and any("no mech pixels" in f for p in rec["panels"] for f in p["failures"])
    rc, rec = _cap(tmp_path, runner=_fake_runner(tmp_path, rc=3))
    assert rc == 1 and any("exited 3" in f for f in rec["run_failures"])


def test_capture_azimuth_wraps(tmp_path):
    side = _side("x", 359.95, 200.0)
    assert m.validate_panel(_png(tmp_path), side, {"mission": "mc2_01", "index": 0, "size": SIZE, "pitch": 15.0, "azimuth": 0.0, "zoom": 200.0}) == []


def _png(tmp_path):
    p = tmp_path / "w.png"
    _with_mech().save(p)
    return p


def test_capture_cli_rejects_missing_exe_and_single_azimuth():
    assert m.main(["capture"]) == 2
    assert m.main(["capture", "--exe", "x", "--azimuths", "45"]) == 2

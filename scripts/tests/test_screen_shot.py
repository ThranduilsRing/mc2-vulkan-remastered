"""SCREEN-SETTLE-SHOT-1: scripts/screen_shot.py env, verdict parsing, black-frame check, and the box_run wiring."""
import struct
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import screen_shot as ss  # noqa: E402


def test_parse_screen():
    assert ss.parse_screen("mechbay") == ("mechbay", 30)
    assert ss.parse_screen("Campaign_Missions@12") == ("campaign_missions", 12)
    for bad in ("nowhere", "mechbay@", "mechbay@0", "mechbay@x"):
        with pytest.raises(ValueError):
            ss.parse_screen(bad)


def test_build_env_pins_and_drops_ambient(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_SOME_AMBIENT_GATE", "1")
    env, _ = ss.build_env("logistics@10", tmp_path / "a.tga")
    assert env["MC2_SHOT_SCREEN"] == "logistics@10"
    assert env["MC2_BOOT_TO_BAY"] == "campaign" and env["MC2_BOOT_TO_MISSION"] == "mc2_03"
    assert env["MC2_SCREENSHOT_PATH"].endswith("a.tga")
    assert env["MC2_WIDTH"] == "1920" and env["MC2_NO_CURSOR_GRAB"] == "1"
    assert "MC2_SOME_AMBIENT_GATE" not in env


def test_verdict_parsing():
    assert ss.parse_verdict("noise\n") == (None, "")
    v, rest = ss.parse_verdict('x\n[SCREEN_SHOT v1] FAIL screen=mechbay reason="ImGui not ready" imgui_vk_ready=0\n')
    assert v == "FAIL" and "imgui_vk_ready=0" in rest
    assert ss.parse_verdict("[SCREEN_SHOT v1] OK screen=a w=1 h=1")[0] == "OK"


def test_preview_routes(tmp_path):
    for screen in ("purchase", "mechbay"):
        normal, _ = ss.build_env(screen, tmp_path / "normal.tga", mission="mc2_02")
        assert normal["MC2_BOOT_TO_MISSION"] == "mc2_02"
        assert normal["MC2_LAUNCHER_ENV_JSON"] == "1"
        assert not any(k in normal for k in ("MC2_SOAK_AUTOWIN", "MC2_SOAK_AUTO_PURCHASE",
                                             "MC2_PURCHASE_ALL", "MC2_BOOT_TO_MECHLAB"))
    lab, _ = ss.build_env("loadout@120", tmp_path / "lab.tga")
    assert lab["MC2_BOOT_TO_SCREEN"] == "bay"
    assert all(lab[k] == "1" for k in ("MC2_SOAK_AUTOWIN", "MC2_SOAK_AUTO_PURCHASE", "MC2_BOOT_TO_MECHLAB"))
    enc, _ = ss.build_env("encyclopedia@120", tmp_path / "enc.tga")
    assert enc["MC2_BOOT_TO_SCREEN"] == "encyclopedia"
    assert "MC2_BOOT_TO_BAY" not in enc and "MC2_SOAK_AUTOWIN" not in enc


def _tga(path, pixels):
    hdr = bytes([0, 0, 2]) + bytes(9) + struct.pack("<HH", 1, max(len(pixels) // 3, 1)) + bytes([24, 0])
    path.write_bytes(hdr + bytes(pixels))


def test_black_frame_detection(tmp_path):
    _tga(tmp_path / "b.tga", [0] * 300)
    _tga(tmp_path / "c.tga", [0] * 150 + [200] * 150)
    assert ss.tga_is_black(tmp_path / "b.tga")
    assert not ss.tga_is_black(tmp_path / "c.tga")
    assert ss.tga_is_black(tmp_path / "missing.tga")


def test_box_run_wiring():
    src = (ROOT / "tools" / "box_run.py").read_text(encoding="utf-8")
    assert "-DMC2_IMGUI=ON" in src   # front-end screens render black on the box without ImGui
    assert "screen:*)" in src and "scripts/screen_shot.py" in src


@pytest.mark.parametrize("complete,code,pixels,expected", [
    (True, 0, [200] * 300, 0), (False, 0, [200] * 300, 2),
    (True, 1, [200] * 300, 2), (True, 0, [0] * 300, 3),
])
def test_scripted_exit_requires_complete_clean_exit_and_image(tmp_path, monkeypatch, complete, code, pixels, expected):
    from smoke_lib import nofocus
    exe = tmp_path / "mc2.exe"
    exe.touch()
    class Process:
        returncode = code
        def poll(self): return self.returncode
    def spawn(*args, **kwargs):
        kwargs["stdout"].write(("[UI_SCRIPT] complete steps=4\n" if complete else "")
                               + "[EXIT] gos_TerminateApplication called\n")
        _tga(Path(kwargs["env"]["MC2_SCREENSHOT_PATH"]), pixels)
        return Process()
    monkeypatch.setattr(nofocus, "spawn", spawn)
    assert ss.run(exe, "mainmenu", tmp_path / "out",
                  declared={"MC2_UI_SCRIPT": "exercise.script"}, show_window=False) == expected


def _tga32(path, pixels, itype=2, w=None, rle=None):
    """32-bit TGA; pixels = list of (b, g, r, a); rle = raw packet bytes replacing the pixel data."""
    n = w or len(pixels)
    hdr = bytes([0, 0, itype]) + bytes(9) + struct.pack("<HH", n, 1) + bytes([32, 8])
    body = rle if rle is not None else b"".join(bytes(p) for p in pixels)
    path.write_bytes(hdr + body)


def test_black_tga_with_opaque_alpha_is_black(tmp_path):
    # 806 #60: the old stride-7 byte sample landed on the alpha byte (offset 7 = pixel 1 channel 3) of (0,0,0,255) pixels.
    _tga32(tmp_path / "a.tga", [(0, 0, 0, 255)] * 64)
    assert ss.tga_is_black(tmp_path / "a.tga")
    _tga32(tmp_path / "b.tga", [(0, 0, 0, 255)] * 63 + [(0, 0, 9, 255)])
    assert not ss.tga_is_black(tmp_path / "b.tga")


def test_black_rle_tga_ignores_packet_headers(tmp_path):
    # one RLE packet header 0x80|63 (non-zero) repeating a black opaque pixel
    _tga32(tmp_path / "r.tga", [], itype=10, w=64, rle=bytes([0x80 | 63, 0, 0, 0, 255]))
    assert ss.tga_is_black(tmp_path / "r.tga")
    _tga32(tmp_path / "s.tga", [], itype=10, w=64, rle=bytes([0x80 | 62, 0, 0, 0, 255, 0x00, 0, 0, 5, 255]))
    assert not ss.tga_is_black(tmp_path / "s.tga")


def test_truncated_or_unsupported_tga_is_rejected(tmp_path):
    _tga32(tmp_path / "t.tga", [(9, 9, 9, 255)] * 4, w=64)   # header says 64 pixels, 4 present
    assert ss.tga_is_black(tmp_path / "t.tga")
    (tmp_path / "u.tga").write_bytes(bytes([0, 0, 3]) + bytes(9) + struct.pack("<HH", 2, 1) + bytes([8, 0]) + bytes([200, 200]))
    assert ss.tga_is_black(tmp_path / "u.tga")

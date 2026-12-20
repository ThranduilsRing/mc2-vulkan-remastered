"""run_smoke --menu-shot: argument handling, the engine env it builds, and the summary it derives (no engine launched)."""
import subprocess
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import console_child  # noqa: E402
from smoke_lib import menu_shot  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]


def _tga(path: Path, w: int, h: int, pixels: bool = True) -> None:
    head = bytes([0, 0, 2]) + bytes(9) + w.to_bytes(2, "little") + h.to_bytes(2, "little") + bytes([24, 0])
    path.write_bytes(head + (bytes(w * h * 3) if pixels else b""))


def test_env_sets_the_hook_and_never_leaves_the_menu():
    env = {"MC2_BOOT_TO_BAY": "campaign", "MC2_SMOKE_MODE": "1", "MC2_BOOT_TO_MISSION": "mc2_01", "MC2_USER_DIR": "X:/u",
           "MC2_ACTIVE_MOD": "m"}
    out = menu_shot.menu_shot_env(env, Path("D:/o/menu"), 2560, 1440)
    assert out["MC2_SCREENSHOT_AT_FRAME"] == "-6" and out["MC2_SCREENSHOT_PATH"].replace("\\", "/") == "D:/o/menu"
    assert (out["MC2_WIDTH"], out["MC2_HEIGHT"]) == ("2560", "1440")
    for k in menu_shot.STRIP_ENV:
        assert k not in out
    assert out["MC2_USER_DIR"] == "X:/u" and out["MC2_ACTIVE_MOD"] == "m"
    assert out["MC2_MENU_CANARY_SKIP_INTRO"] == "1"
    assert "MC2_MENU_CANARY_SKIP_INTRO" not in menu_shot.menu_shot_env({}, Path("o"), 1, 1, skip_intro=False)


def test_parse_log():
    assert menu_shot.parse_log("[MENU_SHOT] frame=8 ok=True x\n[MENU_SHOT] frame=45 ok=True x\n[MENU_SHOT] done ok=True 1920x1080") == {
        "shots_requested": 2, "done": True, "done_ok": True}
    assert not menu_shot.parse_log("[MENU_SHOT] done ok=False 0x0")["done_ok"]
    assert not menu_shot.parse_log("")["done"]


class _Res:
    def __init__(self, rc, out):
        self.returncode, self.stdout = rc, out


def _run_with(tmp_path, result, shots, size=(32, 18)):
    def fake_run(argv, **kw):
        assert argv[0].endswith("mc2.exe") and kw["timeout"] == 7 and kw["env"]["MC2_SCREENSHOT_AT_FRAME"] == "-6"
        for n in shots:
            _tga(tmp_path / f"menu.{n}.tga", *size)
        if isinstance(result, Exception):
            raise result
        return result
    return menu_shot.run_menu_shot(tmp_path / "mc2.exe", tmp_path, 32, 18, timeout_s=7, run=fake_run)


DONE = "[MENU_SHOT] done ok=True 32x18"


def test_pass(tmp_path):
    s = _run_with(tmp_path, _Res(0, DONE), menu_shot.SHOT_NAMES)
    assert s["result"] == "pass" and sorted(s["shots"]) == ["menu1", "menu2", "menu3"]


@pytest.mark.parametrize("result,shots,size,reason", [
    (subprocess.TimeoutExpired("x", 7), menu_shot.SHOT_NAMES, (32, 18), "timeout"),
    (_Res(1, DONE), menu_shot.SHOT_NAMES, (32, 18), "exit_code"),
    (_Res(0, "nothing"), menu_shot.SHOT_NAMES, (32, 18), "no_done"),
    (_Res(0, DONE), menu_shot.SHOT_NAMES[:2], (32, 18), "shots_missing"),
    (_Res(0, DONE), menu_shot.SHOT_NAMES, (16, 9), "wrong_size"),
])
def test_failures(tmp_path, result, shots, size, reason):
    s = _run_with(tmp_path, result, shots, size)
    assert s["result"] == "fail" and s["reason"] == reason


def test_header_only_or_empty_tga_is_not_an_image(tmp_path):
    p = tmp_path / "a.tga"
    _tga(p, 32, 18, pixels=False)
    assert menu_shot.tga_size(p) is None            # header with no pixel data
    p.write_bytes(bytes(18))                        # all-zero header: no image type, 0x0
    assert menu_shot.tga_size(p) is None
    _tga(p, 32, 18)
    assert menu_shot.tga_size(p) == (32, 18)
    s = _run_with(tmp_path, _Res(0, DONE), menu_shot.SHOT_NAMES)
    assert s["result"] == "pass"
    for n in menu_shot.SHOT_NAMES:
        _tga(tmp_path / f"menu.{n}.tga", 32, 18, pixels=False)
    s = menu_shot.run_menu_shot(tmp_path / "mc2.exe", tmp_path, 32, 18, timeout_s=7, run=lambda *a, **k: _Res(0, DONE))
    assert s["result"] == "fail" and s["reason"] == "shots_missing"


@pytest.mark.parametrize("extra,rc,msg", [
    (["--menu-shot"], 2, "requires --exe"),
    (["--menu-shot", "--exe", "x", "--mission", "mc2_01"], 2, "cannot be combined"),
    (["--menu-shot", "--exe", "x", "--resolution", "wide"], 2, "malformed resolution"),
    (["--resolution", "1920x1080"], 2, "apply to --menu-shot only"),
    (["--menu-shot", "--exe", "x", "--duration", "301"], 2, "cap of 300s"),
])
def test_argument_handling(extra, rc, msg):
    r = subprocess.run(
        [sys.executable, str(ROOT / "scripts/run_smoke.py"), "--no-lease", *extra],
        capture_output=True, text=True, timeout=60, **console_child.child_kwargs(redirected=True),
    )
    assert r.returncode == rc and msg in r.stderr

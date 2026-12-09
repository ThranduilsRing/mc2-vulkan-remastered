"""host_lease.foreign_engines: an engine running from a lane's own folders is a lane's process, never the owner's game.

2026-12-08: two hung lane editors (G:/mc2-tmp/slot03/rc1-install/mc2.exe --editor) were counted as the owner's games and blocked every
lane game for an hour."""
import os
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from scripts.smoke_lib import host_lease, host_os  # noqa: E402


@pytest.mark.parametrize("path", [
    "G:/mc2-tmp/slot03/rc1-install/mc2.exe",
    "g:\\MC2-TMP\\slot03\\rc1-install\\Mission Editor.exe",
    "E:/mc2-tmp/rows/FRESH/mc2.exe",
    "A:/Games/mc2-slot07/build64-ninja/mc2.exe",
    "G:/mc2-installs/play-012b/mc2.exe",
    "G:/mc2-installs/pc-lane-03/mc2.exe",
])
def test_lane_roots_are_lane_processes(path):
    assert host_os.is_lane_image(path)


@pytest.mark.parametrize("path", [
    None,
    "",
    "A:/Games/mc2-opengl/mc2-win64-v0.4/mc2.exe",
    "A:/Games/mc2-opengl/mc2-win64-v0.4c/mc2.exe",
    "G:/mc2-installs/owner-test-pilot/mc2.exe",
    "g:\\mc2-installs\\Owner-Test-Pilot-Hud\\mc2.exe",
    "C:/Users/someone/Games/MC2/mc2.exe",
    "G:/mc2-tmpfoo/mc2.exe",
    "A:/Games/mc2-main/build64/mc2.exe",
])
def test_owner_and_unknown_images_stay_foreign(path):
    assert not host_os.is_lane_image(path)


def test_foreign_engines_skips_lane_images_and_keeps_the_owners(monkeypatch):
    monkeypatch.setattr(host_lease, "redirected", lambda: False)
    engines = [(10, "mc2.exe"), (11, "mission editor.exe"), (12, "mc2.exe"), (13, "mc2.exe"), (14, "mc2.exe")]
    monkeypatch.setattr(host_lease.child_registry, "engine_processes", lambda *a, **k: engines)
    images = {10: "g:/mc2-tmp/slot03/rc1-install/mc2.exe", 11: "g:/mc2-tmp/slot03/rc1-install/mission editor.exe",
              12: "a:/games/mc2-opengl/mc2-win64-v0.4/mc2.exe", 13: "g:/mc2-installs/owner-test-pilot/mc2.exe", 14: None}
    monkeypatch.setattr(host_lease.child_registry, "image_path", images.get)
    assert host_lease.foreign_engines() == [(12, "mc2.exe"), (13, "mc2.exe"), (14, "mc2.exe")]

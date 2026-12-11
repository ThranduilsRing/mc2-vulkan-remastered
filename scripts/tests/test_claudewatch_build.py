"""claudewatch build.py: the rebuilt claudewatch.json keeps the git safe.directory env and any hand-added setting."""
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "claudewatch"))
import build  # noqa: E402


def test_fresh_config_pins_git_safe_directory_and_main_root():
    cfg = build.make_config("py.exe")
    assert cfg["python"] == "py.exe"
    assert cfg["env"]["MC2_WD_MAIN"] == "A:/Games/mc2-maintools" and "MC2_BOX_KEY" not in cfg["env"]
    assert (cfg["env"]["GIT_CONFIG_COUNT"], cfg["env"]["GIT_CONFIG_KEY_0"], cfg["env"]["GIT_CONFIG_VALUE_0"]) == ("1", "safe.directory", "*")


def test_rebuild_keeps_hand_added_env_and_box_key():
    old = {"python": "old.exe", "extra": 1, "env": {"MC2_WD_MAIN": "wrong", "MY_VAR": "kept", "GIT_CONFIG_VALUE_0": "stale"}}
    cfg = build.make_config("new.exe", old, key_exists=True)
    assert cfg["python"] == "new.exe" and cfg["extra"] == 1
    assert cfg["env"]["MY_VAR"] == "kept" and cfg["env"]["MC2_WD_MAIN"] == "A:/Games/mc2-maintools"
    assert cfg["env"]["MC2_BOX_KEY"] == build.SVC_KEY and cfg["env"]["GIT_CONFIG_VALUE_0"] == "*"
    assert old["env"]["MC2_WD_MAIN"] == "wrong"   # the input is not mutated

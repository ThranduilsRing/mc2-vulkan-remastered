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


def test_every_lazily_imported_ops_module_is_a_pyinstaller_hidden_import():
    """watchdog imports dispatch / farm_feeder / usage_watch inside functions; PyInstaller cannot see that, so a frozen exe without the --hidden-import
    silently loses the feature (12-13: no USAGE line from the deployed ClaudeWatch because usage_watch was not bundled)."""
    import re
    from pathlib import Path
    root = Path(__file__).resolve().parents[2]
    build = (root / "tools" / "claudewatch" / "build.py").read_text(encoding="utf-8")
    lazy = set(re.findall(r"^\s+import (dispatch|farm_feeder|usage_watch|merge_latency)\b", (root / "tools" / "ops" / "watchdog.py").read_text(encoding="utf-8"), re.M))
    assert lazy >= {"dispatch", "farm_feeder", "usage_watch", "merge_latency"}
    for m in lazy:
        assert f'"--hidden-import", "{m}"' in build, m

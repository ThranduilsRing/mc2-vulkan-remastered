"""Repo-root cleanup pin: launchers and notices live under scripts/launch and release/notices, install names stay flat."""
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import deploy_payload as dp  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]

LAUNCHERS = {"game": ("run-mc2.bat", "run-mc2.py", "run-with-log.bat", "run-with-log.py", "import-campaign.bat", "import-campaign.py"),
             "editor": ("run-editor.bat", "run-editor.py", "run-mc2.py", "run-with-log.bat", "run-with-log.py", "import-campaign.bat",
                        "import-campaign.py")}
NOTICES = ("CREDITS.txt", "THIRD_PARTY_NOTICES.txt")


@pytest.mark.parametrize("exe,key", [("mc2.exe", "game"), ("Mission Editor.exe", "editor")])
def test_launchers_and_notices_sourced_from_new_dirs_installed_flat(exe, key):
    items = dp.enumerate_payload(str(ROOT), str(ROOT / "no-build"), exe, exe.replace(".exe", ".pdb"), require_build=False, cook=False)
    by_dest = {}
    for src, dest, _kind in items:
        by_dest.setdefault(dest, []).append(Path(src))
    for name in LAUNCHERS[key]:
        assert by_dest[name], name
        assert all(p == ROOT / "scripts" / "launch" / name and p.is_file() for p in by_dest[name]), (name, by_dest[name])
    for name in NOTICES:
        assert by_dest[name] and all(p == ROOT / "release" / "notices" / name and p.is_file() for p in by_dest[name]), name
    assert not [d for d in by_dest if d.startswith(("scripts/launch/", "release/"))]

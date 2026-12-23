"""A test game's per-user caches are in a scratch folder of its mission, never in the player's own (nofocus.ensure_user_dir)."""
import os
import sys
import time
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from smoke_lib import nofocus  # noqa: E402


@pytest.mark.parametrize("argv,env,name", [
    (["mc2.exe", "--mission", "mc2_10"], {}, "mc2_10"),
    (["mc2.exe", "-mission", "MC2_10"], {}, "mc2_10"),
    (["mc2.exe", "--mission=mc2_24"], {}, "mc2_24"),
    (["mc2.exe"], {"MC2_BOOT_TO_MISSION": "mc2_01"}, "mc2_01"),
    (["mc2.exe"], {}, "menu"),
    (["mc2.exe", "--mission", ".."], {}, "__"),
    (["mc2.exe", "--mission"], {}, "menu"),
])
def test_one_folder_per_mission(tmp_path, argv, env, name):
    child = dict(env)
    got = nofocus.ensure_user_dir(child, argv, str(tmp_path))
    assert Path(got) == tmp_path / name and child["MC2_USER_DIR"] == got and os.path.isdir(got)


def test_the_callers_folder_wins(tmp_path):
    child = {"MC2_USER_DIR": "X:/mine"}
    assert nofocus.ensure_user_dir(child, ["mc2.exe"], str(tmp_path)) == "X:/mine" and not any(tmp_path.iterdir())


def test_without_a_scratch_root_the_default_stays(monkeypatch, tmp_path):
    from smoke_lib import paths
    monkeypatch.setattr(paths, "SCRATCH_ROOT", str(tmp_path / "no"))
    child = {}
    assert nofocus.ensure_user_dir(child, ["mc2.exe"]) == "" and not child


def test_a_folder_that_cannot_be_made_keeps_the_default(tmp_path, capsys):
    (tmp_path / "file").write_text("x")
    child = {}
    assert nofocus.ensure_user_dir(child, ["mc2.exe"], str(tmp_path / "file")) == "" and not child
    assert "default user folder" in capsys.readouterr().err


def test_over_the_cap_the_longest_unused_goes(tmp_path):
    now = time.time()
    for name, age in (("old", 9000), ("older", 9999), ("fresh", 60), ("mine", 99999)):
        (tmp_path / name).mkdir()
        (tmp_path / name / "x").write_bytes(b"0" * 100)
        (tmp_path / name / ".used").write_text("")
        os.utime(tmp_path / name / ".used", (now - age, now - age))
    (tmp_path / "not-ours").mkdir()
    (tmp_path / "not-ours" / "x").write_bytes(b"0" * 1000)
    nofocus._prune_user_caches(str(tmp_path), "mine", 300)
    assert sorted(p.name for p in tmp_path.iterdir()) == ["fresh", "mine", "not-ours", "old"]
    nofocus._prune_user_caches(str(tmp_path), "mine", 0)
    assert sorted(p.name for p in tmp_path.iterdir()) == ["fresh", "mine", "not-ours"]

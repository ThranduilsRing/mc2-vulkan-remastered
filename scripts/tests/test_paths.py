"""scripts/paths.py: the project roots come from the environment, with today's PC values as the defaults."""
import os
from pathlib import Path

import paths

TODAY = {"TMP": ("MC2_TMP", os.environ.get("MC2_SCRATCH_ROOT") or "D:/mc2-tmp"), "PROOFS": ("MC2_PROOFS", "E:/mc2-live/proofs"),
         "ARCHIVE": ("MC2_ARCHIVE", "E:/mc2-archive-2026-10"), "INSTALLS": ("MC2_INSTALLS", "D:/mc2-installs"),
         "OWNER_INSTALL": ("MC2_OWNER_INSTALL", "A:/Games/mc2-opengl/mc2-win64-v0.4")}


def test_every_root_reads_its_own_variable(monkeypatch):
    for name, (env, default) in TODAY.items():
        monkeypatch.setenv(env, "/scratch/lane")
        assert paths.root(env, default) == Path("/scratch/lane"), name
        monkeypatch.delenv(env)
        assert paths.root(env, default) == Path(default), name
        monkeypatch.setenv(env, "")
        assert paths.root(env, default) == Path(default), f"{env}: an empty value means unset"


def test_the_roots_are_todays_pc_values_by_default():
    assert [getattr(paths, n).as_posix() for n in TODAY] == [d for _, d in TODAY.values()]

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import merge_install as mi  # noqa: E402

DAY = 86400


def test_fresh_reuse_age_rebuild_and_marker(tmp_path):
    assert mi.prepare(tmp_path, now=1000.0) == ("FRESH", tmp_path / "merge-standing")
    p = tmp_path / "merge-standing"
    p.mkdir()
    (p / "mc2.exe").write_text("x")
    assert mi.prepare(tmp_path, now=1000.0)[0] == "REUSE" and (p / ".merge-standing.json").exists()   # marker written on first sight
    assert mi.prepare(tmp_path, now=1000.0 + 6 * DAY)[0] == "REUSE"
    assert mi.prepare(tmp_path, now=1000.0 + 8 * DAY)[0] == "REBUILD" and not p.exists()


def test_rebuild_on_missing_exe_or_request_and_siblings_untouched(tmp_path):
    sib = tmp_path / "lane2"
    sib.mkdir()
    (sib / "keep").write_text("x")
    p = tmp_path / "merge-standing"
    p.mkdir()
    assert mi.prepare(tmp_path)[0] == "REBUILD" and not p.exists()      # no mc2.exe
    p.mkdir()
    (p / "mc2.exe").write_text("x")
    (p / ".rebuild").write_text("")
    assert mi.prepare(tmp_path)[0] == "REBUILD" and not p.exists()
    assert (sib / "keep").exists()


def test_gate_mods_are_staged_once_from_the_durable_source_never_per_merge(tmp_path):
    """merge-1217-021403: F:/mc2-installs/merge-gate/mods was gone, merge-standing had no gate mods, and playpath could not run (the agent
    copied 6 mods by hand). The standing install takes the missing ones from the durable source once; present ones are never copied again."""
    src, inst = tmp_path / "gate-mods", tmp_path / "merge-standing"
    for n in ("a", "b"):
        (src / n).mkdir(parents=True)
        (src / n / "mod.json").write_text(n, encoding="utf-8")
    (inst / "mods" / "a").mkdir(parents=True)
    (inst / "mods" / "a" / "mod.json").write_text("kept", encoding="utf-8")
    assert mi.ensure_gate_mods(inst, src, ("a", "b")) == ["b"]
    assert (inst / "mods" / "b" / "mod.json").read_text(encoding="utf-8") == "b"
    assert (inst / "mods" / "a" / "mod.json").read_text(encoding="utf-8") == "kept"
    assert mi.ensure_gate_mods(inst, src, ("a", "b")) == []
    assert mi.ensure_gate_mods(inst, tmp_path / "gone", ("a", "c")) == []   # no source: nothing to stage, never an exception


def test_standing_install_lives_on_the_seed_volume(tmp_path, monkeypatch):
    """F-FLOOR-1217: F:/mc2-installs/_lean-seed is a junction to A:/mc2-seed/_lean-seed; a standing install on F: could not hardlink the seed
    (cross-volume), its first deploy wrote 17 GB of copies and F: fell to 12 GB free. The standing install goes next to the seed's real home."""
    from pathlib import PureWindowsPath as W
    monkeypatch.delenv("MC2_MERGE_INSTALL_ROOT", raising=False)
    assert mi.default_root(W("F:/mc2-installs"), real_seed=W("A:/mc2-seed/_lean-seed")) == W("A:/mc2-seed")
    assert mi.default_root(W("F:/mc2-installs"), real_seed=W("F:/mc2-installs/_lean-seed")) == W("F:/mc2-installs")   # same volume: unchanged
    assert mi.default_root(tmp_path) == tmp_path                                                                        # no seed at all: the install root
    monkeypatch.setenv("MC2_MERGE_INSTALL_ROOT", str(tmp_path / "x"))
    assert mi.default_root(W("F:/mc2-installs"), real_seed=W("A:/mc2-seed/_lean-seed")) == tmp_path / "x"


def test_legacy_f_standing_install_is_retired_only_when_free(tmp_path, monkeypatch):
    """F-FLOOR-1217: the old F: merge-standing (+ -sim) goes once nothing holds it; siblings and a same-root call are never touched."""
    new_root, legacy = tmp_path / "A", tmp_path / "F"
    for n in ("merge-standing", "merge-standing-sim", "lane-x"):
        (legacy / n).mkdir(parents=True)
        (legacy / n / "f").write_text("x")
    assert mi.retire_legacy(legacy, legacy) == [] and (legacy / "merge-standing").exists()   # same root: nothing
    real_rename = mi.os.rename
    monkeypatch.setattr(mi.os, "rename", lambda a, b: (_ for _ in ()).throw(PermissionError("in use")) if Path(a).name == "merge-standing" else real_rename(a, b))
    assert mi.retire_legacy(new_root, legacy) == ["merge-standing-sim"]          # held one stays
    assert (legacy / "merge-standing").exists() and not (legacy / "merge-standing-sim").exists()
    monkeypatch.setattr(mi.os, "rename", real_rename)
    assert mi.retire_legacy(new_root, legacy) == ["merge-standing"]
    assert sorted(p.name for p in legacy.iterdir()) == ["lane-x"]

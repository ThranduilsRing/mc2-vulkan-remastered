"""box_run --seed --dry-run: the golden prune keeps every path in intentional-asset-changes.json."""
import hashlib
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))
import box_run

KEPT = "data/objects/declared_intentional.fit"
STRAY = "data/objects/stray_old_source.fit"


def digest(text):
    return hashlib.sha256(text.encode()).hexdigest()


def fake_seed_world(tmp_path, monkeypatch, declared):
    gold = tmp_path / "golden"
    (gold / "data").mkdir(parents=True)
    (gold / "assets").mkdir()
    monkeypatch.setattr(box_run, "GOLDEN_WIN", str(gold))
    monkeypatch.setattr(box_run, "golden_files", lambda root: {})
    monkeypatch.setattr(box_run, "fingerprint_ref_files", lambda ref: {})
    monkeypatch.setattr(box_run, "box_golden_hashes", lambda: {KEPT: digest("k"), STRAY: digest("s")})
    monkeypatch.setattr(box_run, "intentional_asset_paths", lambda: declared)
    import sim_determinism
    monkeypatch.setattr(sim_determinism, "load_overlay_manifest", lambda: {"overlay": {}})


def test_dry_run_seed_does_not_flag_declared_intentional_assets(tmp_path, monkeypatch, capsys):
    fake_seed_world(tmp_path, monkeypatch, {KEPT})
    assert box_run.fingerprint_counted(KEPT)
    assert box_run.seed(True) == 1   # the stray file is still an extra
    out = capsys.readouterr().out
    assert STRAY in out and KEPT not in out


def test_dry_run_seed_flags_the_same_file_when_it_is_not_declared(tmp_path, monkeypatch, capsys):
    fake_seed_world(tmp_path, monkeypatch, set())
    assert box_run.seed(True) == 1
    out = capsys.readouterr().out
    assert STRAY in out and KEPT in out


def test_intentional_asset_paths_reads_the_committed_declaration():
    paths = box_run.intentional_asset_paths()
    assert paths and all(isinstance(path, str) and path.startswith(("data/", "assets/")) for path in paths)

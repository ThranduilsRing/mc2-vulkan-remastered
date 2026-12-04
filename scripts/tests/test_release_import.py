"""tools/release_import.py: the parallel campaign import keeps release order, isolates each worker and fails closed."""
import os
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import release_import as ri  # noqa: E402


def _stage(tmp_path):
    stage = tmp_path / "stage"
    for name, payload in {"mc2.exe": b"exe", "data/art/a.tga": b"art",
                          "mods/mco-compat/data/x.csv": b"table", "mods/mc2x-compat/data/big.pak": b"p" * (ri.COPIED + 1),
                          "mods/earlier-campaign/data/c.fit": b"serial phase mod"}.items():
        (stage / name).parent.mkdir(parents=True, exist_ok=True)
        (stage / name).write_bytes(payload)
    return stage


def _fake_importer(monkeypatch, tmp_path, misbehave=None):
    """Stands in for the importer subprocess: writes the campaign's mod into the worker install it was given."""
    seen = []

    def run_worker(source, worker, log):
        assert sorted(os.listdir(worker / "mods")) == ["mc2x-compat", "mco-compat"]   # only the compat layers, every job
        seen.append(source.name)
        mod = worker / "mods" / f"{source.name}-mod" / "data"
        mod.mkdir(parents=True)
        (mod / "campaign.fit").write_bytes(source.name.encode())
        if misbehave:
            misbehave(source, worker)
        return {"status": "installed", "mod": f"{source.name}-mod"}

    monkeypatch.setattr(ri, "run_worker", run_worker)
    monkeypatch.setattr(ri, "release_sources", lambda inventory: ["c", "a", "b"])
    return seen


def test_parallel_import_moves_each_isolated_mod_into_the_stage_in_release_order(tmp_path, monkeypatch, capsys):
    stage = _stage(tmp_path)
    seen = _fake_importer(monkeypatch, tmp_path)
    before = ri.tree(stage)

    results = ri.parallel_import(tmp_path / "sources", stage, 2, tmp_path / "logs")

    assert sorted(seen) == ["a", "b", "c"]
    assert [source.name for source in results] == ["c", "a", "b"]
    for name in "abc":
        assert (stage / "mods" / f"{name}-mod/data/campaign.fit").read_bytes() == name.encode()
    after = ri.tree(stage)
    assert {rel: stamp for rel, stamp in after.items() if "-mod/" not in rel} == before
    assert [line.split(":")[0] for line in capsys.readouterr().out.splitlines()] == ["[campaigns] c", "[campaigns] a", "[campaigns] b"]
    assert not list(tmp_path.glob(".import-workers-*"))


@pytest.mark.parametrize("misbehave", [
    lambda source, worker: (worker / "mods/mco-compat/data/x.csv").write_bytes(b"repaired"),      # copied compat file
    lambda source, worker: (worker / "mods/mc2x-compat/data/big.pak").write_bytes(b"rewritten"),  # hardlinked file, in place
    lambda source, worker: (worker / "data/art/new.tga").write_bytes(b"side effect"),
    lambda source, worker: (worker / "data/art/a.tga").unlink(),
])
def test_parallel_import_fails_when_a_worker_changes_shared_state(tmp_path, monkeypatch, misbehave):
    stage = _stage(tmp_path)
    _fake_importer(monkeypatch, tmp_path, misbehave)
    with pytest.raises(RuntimeError, match="rerun with --jobs 1"):
        ri.parallel_import(tmp_path / "sources", stage, 2, tmp_path / "logs")


def test_serial_prefix_builds_the_compat_layers_in_the_stage(tmp_path, monkeypatch):
    stage = tmp_path / "stage"
    (stage / "mods").mkdir(parents=True)
    (stage / "mc2.exe").write_bytes(b"exe")
    seen = _fake_importer(monkeypatch, tmp_path)
    layers = iter(ri.COMPAT)

    def serial(source, deploy):
        (Path(deploy) / "mods" / next(layers) / "data").mkdir(parents=True)
        return {"status": "installed", "mod": f"{Path(source).name}-mod"}

    monkeypatch.setattr(ri.ic, "import_campaign", serial)
    results = ri.parallel_import(tmp_path / "sources", stage, 2, tmp_path / "logs")
    assert seen == ["b"] and [source.name for source in results] == ["c", "a", "b"]

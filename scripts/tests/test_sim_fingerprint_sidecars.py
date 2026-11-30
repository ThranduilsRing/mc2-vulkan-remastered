"""sim_determinism.data_fingerprint counts a deploy-cooked render-only tree sidecar at its stock cook size (W138h)."""
from __future__ import annotations

import hashlib
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import sim_determinism as sim  # noqa: E402

STOCK = b"s" * 22
UPSCALED = b"u" * 140


def _install(tmp_path, ktx2=None):
    inst = tmp_path / "inst"
    (inst / "data" / "tgl" / "128").mkdir(parents=True)
    (inst / "data" / "tgl" / "128" / "a_palm.tga").write_bytes(b"stock")
    if ktx2 is not None:
        (inst / "data" / "tgl" / "128" / "a_palm.ktx2").write_bytes(ktx2)
    return inst


def _pins(tmp_path, monkeypatch, **row):
    pins = tmp_path / "tree-upscale.json"
    pins.write_text(json.dumps({"a_palm": dict({"ktx2_sha256": hashlib.sha256(UPSCALED).hexdigest()}, **row)}))
    monkeypatch.setattr(sim, "TREE_UPSCALE_PINS", str(pins))


def _digest(inst):
    return sim.data_fingerprint(str(inst), {"overlay": {}, "stock_digest": ""})["stock_digest"]


def test_packed_render_only_art_is_outside_the_stock_digest(tmp_path):
    # tga/ktx2/png/glb under data/tgl live in the packs on a deployed install: loose or packed, the digest agrees.
    loose = _install(tmp_path / "a", STOCK)
    (loose / "data" / "tgl" / "128" / "a_oak.png").write_bytes(b"png")
    (loose / "data" / "tgl" / "a_oak.glb").write_bytes(b"glb")
    packed = tmp_path / "b" / "inst"
    (packed / "data" / "tgl" / "128").mkdir(parents=True)
    assert _digest(loose) == _digest(packed)
    # Everything else loose still moves it.
    (loose / "data" / "tgl" / "a_oak.ini").write_bytes(b"ini")
    assert _digest(loose) != _digest(packed)


def test_case_variant_path_still_matches_the_pin(tmp_path, monkeypatch):
    _pins(tmp_path, monkeypatch, bytes=len(UPSCALED), stock_bytes=len(STOCK))

    def variant(name, payload):
        inst = _install(tmp_path / name)
        (inst / "data" / "tgl" / "128" / "A_Palm.ktx2").write_bytes(payload)
        return _digest(inst)

    assert variant("a", UPSCALED) == variant("b", STOCK)


def test_missing_pin_file_exempts_nothing_silently(tmp_path, capsys):
    assert sim.render_only_sidecar_sizes(str(tmp_path / "absent.json")) == {}
    assert capsys.readouterr().err == ""


def test_malformed_pin_file_warns(tmp_path, capsys):
    bad = tmp_path / "bad.json"
    bad.write_text("{nope")
    assert sim.render_only_sidecar_sizes(str(bad)) == {}
    assert "WARNING" in capsys.readouterr().err


def test_repo_pins_cover_the_shipped_sidecars():
    sizes = sim.render_only_sidecar_sizes()
    assert "data/tgl/128/a_palm.ktx2" in sizes
    assert all(up and sha and stock for up, sha, stock in sizes.values()), "every shipped pin names its upscaled and stock cook sizes"

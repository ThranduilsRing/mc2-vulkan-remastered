#!/usr/bin/env python3
"""deploy_payload.pack_installed_mods: imported mods ship packed (owner 12-16: v0.4 carried 37 GB of loose mods/).

Run:
  py -3 -m pytest scripts/tests/test_deploy_pack_mods.py -v
"""
from __future__ import annotations

import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from scripts import deploy_payload as dp  # noqa: E402
sys.path.insert(0, str(ROOT / "tools"))


def mod(root, name, files, manifest=True):
    base = root / "mods" / name
    for rel, data in files.items():
        (base / rel).parent.mkdir(parents=True, exist_ok=True)
        (base / rel).write_bytes(data)
    if manifest:
        (base / "mod.json").write_text('{"id": "%s"}' % name)
    return base


def test_imported_mod_is_packed_and_loose_copies_go(tmp_path):
    m = mod(tmp_path, "camp", {"data/textures/a.tga": b"A" * 4096, "data/tgl/b.tga": b"A" * 4096,
                               "data/missions/m1.fit": b"fit", "data/missions/m1.abl": b"abl",
                               "data/tgl/thing_old.tga": b"kept"})
    status = dp.pack_installed_mods(ROOT, tmp_path, {})
    assert status.startswith("OK packed 1 mod(s)"), status
    with zipfile.ZipFile(m / "mod.mc2pak") as z:
        names = set(z.namelist())
        aliases = z.read("mc2pak.aliases").decode() if "mc2pak.aliases" in names else ""
    assert "data/textures/a.tga" in names
    assert "data/tgl/b.tga" in names or "data/tgl/b.tga" in aliases  # identical bytes stored once
    assert not (m / "data/textures/a.tga").exists() and not (m / "data/tgl/b.tga").exists()
    # lossless: nothing pruned or substituted (the release packer's backup/license rules are not for an owner's install)
    with zipfile.ZipFile(m / "mod.mc2pak") as z:
        assert z.read("data/tgl/thing_old.tga") == b"kept"
    # native-path readers keep their loose files
    assert (m / "data/missions/m1.fit").is_file() and (m / "data/missions/m1.abl").is_file()
    assert dp.pack_installed_mods(ROOT, tmp_path, {}) == "OK no loose mods to pack"  # idempotent


def test_owned_released_and_raw_mods_are_left_alone(tmp_path):
    owned = mod(tmp_path, "magic-brain-1.45", {"data/textures/x.tga": b"x"})
    released = mod(tmp_path, "rel", {"data/textures/y.tga": b"y", ".release-packs": b"mod.mc2pak\n"})
    raw = mod(tmp_path, "mcosetup628(1)", {"data/textures/z.tga": b"z"}, manifest=False)
    hashes = {"mods/magic-brain-1.45/data/textures/x.tga": ("d", 1, None, None)}
    assert dp.pack_installed_mods(ROOT, tmp_path, hashes) == "OK no loose mods to pack"
    for base, rel in ((owned, "x"), (released, "y"), (raw, "z")):
        assert (base / f"data/textures/{rel}.tga").is_file()
        assert not (base / "mod.mc2pak").exists()


def test_large_mod_splits_into_parts_under_the_limit(tmp_path, monkeypatch):
    """PakZip rejects 2-4 GiB packs, so a big mod ships as mod.mc2pak + mod-2.mc2pak ... (vfs_index mountParts)."""
    import assets.pack_assets as pa
    monkeypatch.setattr(pa, "RELEASE_PAK_LIMIT", 10_000)
    m = mod(tmp_path, "big", {f"data/textures/t{i}.tga": bytes([i]) * 6000 for i in range(3)})
    assert dp.pack_mod_lossless(m) == 3
    assert sorted(p.name for p in m.glob("*.mc2pak")) == ["mod-2.mc2pak", "mod-3.mc2pak", "mod.mc2pak"]
    for i, pak in enumerate(["mod.mc2pak", "mod-2.mc2pak", "mod-3.mc2pak"]):
        with zipfile.ZipFile(m / pak) as z:
            assert z.read(f"data/textures/t{i}.tga") == bytes([i]) * 6000
    assert not list(m.rglob("*.tga")) and not list(m.glob("*.partial"))

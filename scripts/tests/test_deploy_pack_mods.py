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


def resolved(mod_dir, paks_dir):
    """What the engine would read for a packed mod: shared units (.release-shared) then mod.mc2pak parts, plus loose files."""
    out = {}
    packs = []
    listed = mod_dir / ".release-shared"
    if listed.is_file():
        packs += [paks_dir / f"{u}.mc2pak" for u in listed.read_text().split()]
    packs += sorted(mod_dir.glob("mod*.mc2pak"))
    for pak in packs:
        with zipfile.ZipFile(pak) as z:
            names = z.namelist()
            alias = {}
            if "mc2pak.aliases" in names:
                alias = dict(line.split("\t")[:2] for line in z.read("mc2pak.aliases").decode().splitlines())
            for n in names:
                if n not in ("mc2pak.json", "mc2pak.aliases"):
                    assert n.lower() not in out, f"{mod_dir.name}: {n} resolves from two packs"
                    out[n.lower()] = z.read(n)
            for a, t in alias.items():
                out[a.lower()] = z.read(next(n for n in names if n.lower() == t.lower()))
    return out


def test_identical_files_are_shared_across_mods_and_resolved_set_is_unchanged(tmp_path, monkeypatch):
    monkeypatch.setattr(dp, "SHARE_MIN_BYTES", 1)
    common = bytes(range(256)) * 40
    spec = {
        "a": {"data/textures/common.tga": common, "data/textures/only_a.tga": b"a" * 3000,
              "data/textures/clash.tga": b"A1" * 2000, "data/textures/abc.tga": b"abc" * 1000},
        "b": {"data/textures/common.tga": common, "data/textures/only_b.tga": b"b" * 3000,
              "data/textures/clash.tga": b"B2" * 2000, "data/textures/abc.tga": b"abc" * 1000},
        "c": {"data/textures/clash.tga": b"C3" * 2000, "data/textures/abc.tga": b"abc" * 1000,
              "data/textures/renamed.tga": common},
    }
    for name, files in spec.items():
        mod(tmp_path, name, files)
    status = dp.pack_installed_mods(ROOT, tmp_path, {})
    assert "shared" in status and status.startswith("OK packed 3 mod(s)"), status
    paks = tmp_path / "paks"
    for name, files in spec.items():
        got = resolved(tmp_path / "mods" / name, paks)
        assert got == {k.lower(): v for k, v in files.items()}, name
    # common.tga (a,b) and abc.tga (a,b,c) are each stored once; clash.tga differs per mod and stays in each mod's own pack
    shared_members = {}
    for unit in sorted(paks.glob("shared-*.mc2pak")):
        with zipfile.ZipFile(unit) as z:
            shared_members[unit.name] = set(z.namelist()) - {"mc2pak.json", "mc2pak.aliases"}
    flat = [m for ms in shared_members.values() for m in ms]
    assert sorted(flat) == ["data/textures/abc.tga", "data/textures/common.tga"]
    for name in spec:
        with zipfile.ZipFile(tmp_path / "mods" / name / "mod.mc2pak") as z:
            assert "data/textures/clash.tga" in z.namelist()
            assert "data/textures/abc.tga" not in z.namelist()
    # c only mounts the unit holding abc.tga (it never held common.tga under that name)
    c_units = (tmp_path / "mods/c/.release-shared").read_text().split()
    c_members = set().union(*(shared_members[f"{u}.mc2pak"] for u in c_units))
    assert c_members == {"data/textures/abc.tga"}
    assert not list((tmp_path / "mods").rglob("*.tga"))
    assert dp.pack_installed_mods(ROOT, tmp_path, {}) == "OK no loose mods to pack"


def test_small_shared_sets_stay_duplicated_and_switch_off(tmp_path, monkeypatch):
    for name in ("a", "b"):
        mod(tmp_path, name, {"data/textures/t.tga": b"t" * 500})
    status = dp.pack_installed_mods(ROOT, tmp_path, {})  # 500 B < SHARE_MIN_BYTES
    assert "shared" not in status and not (tmp_path / "paks").exists()
    monkeypatch.setattr(dp, "SHARE_MIN_BYTES", 1)
    monkeypatch.setenv("MC2_DEPLOY_NO_SHARE", "1")
    for name in ("c", "d"):
        mod(tmp_path, name, {"data/textures/t.tga": b"t" * 500})
    status = dp.pack_installed_mods(ROOT, tmp_path, {})
    assert "shared" not in status and not (tmp_path / "paks").exists()


def test_shared_unit_numbers_continue_after_existing_units_and_split_by_limit(tmp_path, monkeypatch):
    import assets.pack_assets as pa
    monkeypatch.setattr(dp, "SHARE_MIN_BYTES", 1)
    monkeypatch.setattr(pa, "RELEASE_PAK_LIMIT", 10_000)
    (tmp_path / "paks").mkdir()
    (tmp_path / "paks/shared-4.mc2pak").write_bytes(b"x")
    files = {f"data/textures/t{i}.tga": bytes([i + 1]) * 6000 for i in range(2)}
    for name in ("a", "b"):
        mod(tmp_path, name, files)
    dp.pack_installed_mods(ROOT, tmp_path, {})
    assert sorted(p.name for p in (tmp_path / "paks").glob("shared-*")) == ["shared-4.mc2pak", "shared-5.mc2pak", "shared-6.mc2pak"]
    assert (tmp_path / "mods/a/.release-shared").read_text().split() == ["shared-5", "shared-6"]
    assert not (tmp_path / "mods/a/mod.mc2pak").exists()  # everything it held is shared
    assert resolved(tmp_path / "mods/a", tmp_path / "paks") == {k: v for k, v in files.items()}

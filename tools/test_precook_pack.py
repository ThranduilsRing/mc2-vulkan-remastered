"""Offline tests for tools/precook_pack.py: pack layout, version propagation, emit-directory grouping."""
from __future__ import annotations

import struct
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))

import precook_pack as pp  # noqa: E402


def blob(cooker=5, vsize=28, tsize=56, payload=b"payload!"):
    return struct.pack("<QIII", 0, cooker, vsize, tsize) + payload


def item(key, **kw):
    return {"key": key, "blob": kw.get("blob", blob()), "source_size": kw.get("size", 10), "source_digest": kw.get("digest", 7),
            "source_mtime": kw.get("mtime", 99)}


def test_roundtrip_sorts_by_key_and_keeps_fields():
    data = pp.build_pack([item(9, size=1), item(3, size=2, blob=blob(payload=b"other---"))])
    parsed = pp.read_pack(data)
    assert [e["key"] for e in parsed["entries"]] == [3, 9]
    assert parsed["entries"][0]["blob"].endswith(b"other---")
    assert (parsed["entries"][0]["source_size"], parsed["entries"][1]["source_size"]) == (2, 1)
    assert data[:8] == b"MC2PCK01"
    assert (parsed["version"], parsed["cooker"], parsed["vertex_size"], parsed["triangle_size"]) == (2, 5, 28, 56)
    assert parsed["entries"][0]["source_mtime"] == 99 and parsed["entries"][0]["source_digest"] == 7


def test_blobs_are_stored_compressed_and_come_back_exact():
    big = blob(payload=bytes(range(16)) * 4096)
    data = pp.build_pack([item(1, blob=big), item(2, blob=big)])
    parsed = pp.read_pack(data)
    assert parsed["entries"][0]["blob"] == big
    assert len(data) < len(big) // 2
    assert parsed["stored_bytes"] < 2 * len(big) // 2


def test_header_versions_come_from_the_blobs_and_must_agree():
    assert pp.read_pack(pp.build_pack([item(1, blob=blob(cooker=6))]))["cooker"] == 6
    with pytest.raises(ValueError):
        pp.build_pack([item(1), item(2, blob=blob(cooker=6))])


def test_duplicate_keys_collapse_and_empty_is_refused():
    assert len(pp.read_pack(pp.build_pack([item(4), item(4)]))["entries"]) == 1
    with pytest.raises(ValueError):
        pp.build_pack([])


def test_reader_rejects_a_v1_pack():
    data = bytearray(pp.build_pack([item(1)]))
    struct.pack_into("<I", data, 8, 1)
    with pytest.raises(ValueError):
        pp.read_pack(bytes(data))


@pytest.mark.parametrize("damage", ["magic", "truncate", "unsorted"])
def test_reader_rejects_damaged_packs(damage):
    data = bytearray(pp.build_pack([item(1), item(2)]))
    if damage == "magic":
        data[0] ^= 1
    elif damage == "truncate":
        data = data[:-3]
    else:
        e = pp.ENTRY.size
        data[pp.HEADER.size:pp.HEADER.size + 8], data[pp.HEADER.size + e:pp.HEADER.size + e + 8] = (
            data[pp.HEADER.size + e:pp.HEADER.size + e + 8], data[pp.HEADER.size:pp.HEADER.size + 8])
    with pytest.raises(ValueError):
        pp.read_pack(bytes(data))


def test_emit_directory_is_grouped_into_one_pack_per_mod(tmp_path):
    emit, out = tmp_path / "emit", tmp_path / "root"
    emit.mkdir()
    rows = []
    for pack, rel, key in [("mods/a/precooked.mc2pc", "data/x.glb", 0xAA), ("mods/a/precooked.mc2pc", "data/y.glb", 0xBB),
                           ("precooked.mc2pc", "data/tgl/z.tgl", 0xCC)]:
        (emit / f"{key:016x}.bin").write_bytes(blob(payload=bytes([key]) * 8))
        rows.append(f"{pack}\t{rel}\t{key:016x}\t123\t456\t789")
    (emit / "index.tsv").write_text("\n".join(rows) + "\n", encoding="utf-8")
    stats = pp.write_packs(emit, out)
    assert set(stats) == {"mods/a/precooked.mc2pc", "precooked.mc2pc"}
    assert stats["mods/a/precooked.mc2pc"]["entries"] == 2
    mod = pp.read_pack((out / "mods/a/precooked.mc2pc").read_bytes())
    assert [e["key"] for e in mod["entries"]] == [0xAA, 0xBB]
    assert mod["entries"][0]["source_size"] == 123 and mod["entries"][0]["source_digest"] == 456
    assert mod["entries"][0]["source_mtime"] == 789
    assert not list(out.rglob("*.tmp"))


def test_mod_package_carries_the_precooked_pack(tmp_path):
    import json
    import zipfile
    sys.path.insert(0, str(Path(__file__).resolve().parent / "mc2mod"))
    import mc2mod  # noqa: E402
    mod = tmp_path / "m1"
    mod.mkdir()
    (mod / "mod.json").write_text(json.dumps({"id": "m1", "name": "M1", "version": "1.0.0"}), encoding="utf-8")
    (mod / "precooked.mc2pc").write_bytes(pp.build_pack([item(5)]))
    package = mc2mod.pack_mod(str(mod), tmp_path / "out")
    with zipfile.ZipFile(package) as zf:
        assert "precooked.mc2pc" in zf.namelist()
        listed = {f["path"] for f in json.loads(zf.read("package.json"))["files"]}
    assert "precooked.mc2pc" in listed


def test_exclude_prefix_drops_unshipped_sources(tmp_path):
    emit, out = tmp_path / "emit", tmp_path / "root"
    emit.mkdir()
    rows = []
    for rel, key in [("data/model_overrides/a.glb", 0xA1), ("data/tgl/b.tgl", 0xB2)]:
        (emit / f"{key:016x}.bin").write_bytes(blob(payload=bytes([key]) * 8))
        rows.append(f"precooked.mc2pc\t{rel}\t{key:016x}\t1\t2\t3")
    (emit / "index.tsv").write_text("\n".join(rows) + "\n", encoding="utf-8")
    stats = pp.write_packs(emit, out, "base", exclude=("data/model_overrides/",))
    assert stats["precooked.mc2pc"]["entries"] == 1
    assert [e["key"] for e in pp.read_pack((out / "precooked.mc2pc").read_bytes())["entries"]] == [0xB2]


def test_names_trailer_roundtrips_and_a_pack_without_one_still_reads():
    data = pp.build_pack([item(1, ), {**item(2), "rel": "data/b.glb"}, {**item(3), "rel": "data/a.glb"}])
    parsed = pp.read_pack(data)
    assert parsed["names"] == ["data/a.glb", "data/b.glb"] and [e["key"] for e in parsed["entries"]] == [1, 2, 3]
    assert data[-8:] == b"MC2PNAM1"
    assert pp.read_pack(pp.build_pack([item(1)]))["names"] == []


def test_prune_removes_only_listed_static_sources(tmp_path):
    root = tmp_path / "stage"
    for rel in ("data/tgl/a.glb", "data/tgl/b.obj", "data/tgl/skinned_mech.glb", "data/tgl/keep.txt"):
        (root / rel).parent.mkdir(parents=True, exist_ok=True)
        (root / rel).write_bytes(b"raw")
    pack = tmp_path / "precooked.mc2pc"
    pack.write_bytes(pp.build_pack([{**item(1), "rel": "data/tgl/a.glb"}, {**item(2), "rel": "data/tgl/b.obj"}]))
    removed, left = pp.prune_sources(pack, root)
    assert removed == ["data/tgl/a.glb", "data/tgl/b.obj"]
    assert left == ["data/tgl/skinned_mech.glb"]
    assert (root / "data/tgl/keep.txt").exists()
    assert pp.main(["prune", "--pack", str(pack), "--root", str(root), "--strict"]) == 1

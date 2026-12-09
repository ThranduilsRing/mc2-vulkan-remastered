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
    return {"key": key, "blob": kw.get("blob", blob()), "source_size": kw.get("size", 10), "source_digest": kw.get("digest", 7)}


def test_roundtrip_sorts_by_key_and_keeps_fields():
    data = pp.build_pack([item(9, size=1), item(3, size=2, blob=blob(payload=b"other---"))])
    parsed = pp.read_pack(data)
    assert [e["key"] for e in parsed["entries"]] == [3, 9]
    assert parsed["entries"][0]["blob"].endswith(b"other---")
    assert (parsed["entries"][0]["source_size"], parsed["entries"][1]["source_size"]) == (2, 1)
    assert data[:8] == b"MC2PCK01"
    assert (parsed["version"], parsed["cooker"], parsed["vertex_size"], parsed["triangle_size"]) == (1, 5, 28, 56)


def test_header_versions_come_from_the_blobs_and_must_agree():
    assert pp.read_pack(pp.build_pack([item(1, blob=blob(cooker=6))]))["cooker"] == 6
    with pytest.raises(ValueError):
        pp.build_pack([item(1), item(2, blob=blob(cooker=6))])


def test_duplicate_keys_collapse_and_empty_is_refused():
    assert len(pp.read_pack(pp.build_pack([item(4), item(4)]))["entries"]) == 1
    with pytest.raises(ValueError):
        pp.build_pack([])


@pytest.mark.parametrize("damage", ["magic", "truncate", "unsorted"])
def test_reader_rejects_damaged_packs(damage):
    data = bytearray(pp.build_pack([item(1), item(2)]))
    if damage == "magic":
        data[0] ^= 1
    elif damage == "truncate":
        data = data[:-3]
    else:
        data[pp.HEADER.size:pp.HEADER.size + 8], data[pp.HEADER.size + 40:pp.HEADER.size + 48] = (
            data[pp.HEADER.size + 40:pp.HEADER.size + 48], data[pp.HEADER.size:pp.HEADER.size + 8])
    with pytest.raises(ValueError):
        pp.read_pack(bytes(data))


def test_emit_directory_is_grouped_into_one_pack_per_mod(tmp_path):
    emit, out = tmp_path / "emit", tmp_path / "root"
    emit.mkdir()
    rows = []
    for pack, rel, key in [("mods/a/precooked.mc2pc", "data/x.glb", 0xAA), ("mods/a/precooked.mc2pc", "data/y.glb", 0xBB),
                           ("precooked.mc2pc", "data/tgl/z.tgl", 0xCC)]:
        (emit / f"{key:016x}.bin").write_bytes(blob(payload=bytes([key]) * 8))
        rows.append(f"{pack}\t{rel}\t{key:016x}\t123\t456")
    (emit / "index.tsv").write_text("\n".join(rows) + "\n", encoding="utf-8")
    stats = pp.write_packs(emit, out)
    assert set(stats) == {"mods/a/precooked.mc2pc", "precooked.mc2pc"}
    assert stats["mods/a/precooked.mc2pc"]["entries"] == 2
    mod = pp.read_pack((out / "mods/a/precooked.mc2pc").read_bytes())
    assert [e["key"] for e in mod["entries"]] == [0xAA, 0xBB]
    assert mod["entries"][0]["source_size"] == 123 and mod["entries"][0]["source_digest"] == 456
    assert not list(out.rglob("*.tmp"))
